// The File Manager of Carbon: files named by a reference (FSRef) instead of a path, read and written through numbered forks,
// folders listed with an iterator. macOS still has all of it. Part of darwin_compat_shims.cpp, over the runtime's own file
// calls, so that a game's paths, the letter case of its files and its logs are treated as with open() and stat().
//
// Borderlands: The Pre-Sequel opens every one of its files this way, its settings first (0.6.90, 2027-01-01): without the forks
// it found no DefaultEngine.ini and ended itself.

namespace files {

using darwin::DarwinStat;

// MacErrors.h
enum : int32_t {
    kDiskFull = -34,
    kNoVolume = -35,
    kIoError = -36,
    kBadName = -37,
    kEndOfFile = -39,
    kBeforeStart = -40,
    kTooManyOpen = -42,
    kNotFound = -43,
    kReadOnlyDisk = -44,
    kBusy = -47,
    kExists = -48,
    kParam = -50,
    kBadFork = -51,
    kNotAllowed = -54,
    kNoFolder = -120,
    kNotAFile = -1302,
    kOtherVolume = -1303,
    kNotAFolder = -1407,
    kNoSuchFork = -1409,
    kNoMoreItems = -1417,
    kBadIterator = -1422,
    kDenied = -5000,
    kPathTooLong = -2110,
};

// What the last of the darwin_ calls failed with.
int32_t last_error() {
    switch (*darwin___error()) {
        case 1: return kNotAllowed;     // EPERM
        case 2: return kNotFound;       // ENOENT
        case 13: return kDenied;        // EACCES
        case 16: return kBusy;          // EBUSY
        case 17: return kExists;        // EEXIST
        case 18: return kOtherVolume;   // EXDEV
        case 20: return kNoFolder;      // ENOTDIR
        case 21: return kNotAFile;      // EISDIR
        case 22: return kParam;         // EINVAL
        case 23:                        // ENFILE
        case 24: return kTooManyOpen;   // EMFILE
        case 28: return kDiskFull;      // ENOSPC
        case 30: return kReadOnlyDisk;  // EROFS
        case 66: return kBusy;          // ENOTEMPTY
        default: return kIoError;
    }
}
int32_t result(int r) { return r == 0 ? 0 : last_error(); }

// ---- references: 80 bytes, of which a tag and the number of a path are used. The path is the one the program knows.
constexpr uint32_t kRefTag = 0x4d4c5270;  // 'MLRp'
constexpr size_t kRefSize = 80;
std::mutex g_ref_mtx;
std::vector<std::string> g_ref_paths;
std::unordered_map<std::string, uint32_t> g_ref_numbers;

std::string tidy(std::string path) {
    if (!path.empty() && path[0] != '/') {
        char here[4096];
        path = std::string(darwin::working_folder(here, sizeof(here)) ? here : "") + '/' + path;
    }
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
}
void write_ref(const std::string& path, uint8_t* ref) {
    if (!ref) return;
    uint32_t at = 0;
    {
        std::lock_guard lock(g_ref_mtx);
        const auto [it, fresh] = g_ref_numbers.try_emplace(path, static_cast<uint32_t>(g_ref_paths.size()));
        if (fresh) g_ref_paths.push_back(path);
        at = it->second;
    }
    std::memset(ref, 0, kRefSize);
    std::memcpy(ref, &kRefTag, 4);
    std::memcpy(ref + 4, &at, 4);
}
// Empty: not a reference of ours.
std::string path_of(const uint8_t* ref) {
    uint32_t tag = 0, at = 0;
    if (ref) {
        std::memcpy(&tag, ref, 4);
        std::memcpy(&at, ref + 4, 4);
    }
    std::lock_guard lock(g_ref_mtx);
    return tag == kRefTag && at < g_ref_paths.size() ? g_ref_paths[at] : std::string();
}
// A reference stays with its file when that gets another name or folder.
void moved(const std::string& from, const std::string& to) {
    std::lock_guard lock(g_ref_mtx);
    const auto it = g_ref_numbers.find(from);
    if (it == g_ref_numbers.end()) return;
    const uint32_t at = it->second;
    g_ref_numbers.erase(it);
    g_ref_paths[at] = to;
    g_ref_numbers.try_emplace(to, at);
}

std::string folder_of(const std::string& path) {
    const size_t at = path.rfind('/');
    return at == std::string::npos || at == 0 ? "/" : path.substr(0, at);
}
std::string leaf_of(const std::string& path) { return path.size() < 2 ? path : path.substr(path.rfind('/') + 1); }
bool is_folder(const DarwinStat& st) { return (st.st_mode & 0170000) == 0040000; }

// The File Manager's names have a '/' where the name in a path has a ':'. A ':' is not allowed in them.
void write_name(std::string leaf, void* name) {  // HFSUniStr255
    std::replace(leaf.begin(), leaf.end(), ':', '/');
    const std::u16string u = utf8_to_utf16(leaf);
    const auto n = static_cast<uint16_t>(std::min<size_t>(u.size(), 255));
    std::memcpy(name, &n, 2);
    std::memcpy(static_cast<uint8_t*>(name) + 2, u.data(), n * size_t{2});
}
// `name` in `folder`; 0, or what is wrong with the two.
int32_t inside(const std::string& folder, std::string name, std::string& out) {
    if (folder.empty()) return kParam;
    if (name.empty() || name == "." || name == ".." || name.find(':') != std::string::npos) return kBadName;
    std::replace(name.begin(), name.end(), '/', ':');
    out = (folder == "/" ? "" : folder) + '/' + name;
    return 0;
}
int32_t inside(const uint8_t* parent, uint64_t length, const char16_t* name, std::string& out) {
    return !name || length > 255 ? static_cast<int32_t>(kParam) : inside(path_of(parent), utf16_to_utf8(name, length), out);
}
// Where a copy of `from` goes: into the folder, under another name (a string of the program's) or its own.
int32_t destination(const std::string& from, const uint8_t* folder, const void* name, std::string& out) {
    const std::string in = path_of(folder);
    if (from.empty() || in.empty()) return kParam;
    if (name) return inside(in, cf_string_utf8(name), out);
    out = (in == "/" ? "" : in) + '/' + leaf_of(from);
    return 0;
}

constexpr const char* kFrameworks = "/System/Library/Frameworks";
int32_t make_ref(const char* text, uint8_t* ref, uint8_t* folder) {
    if (!text || !*text || !ref) return kParam;
    const std::string path = tidy(text);
    DarwinStat st{};
    // The system's frameworks are in the runtime, not on the disk.
    if (folder_of(path) == kFrameworks && path.ends_with(".framework")) {
        if (folder) *folder = 1;
        write_ref(path, ref);
        return 0;
    }
    if (darwin_stat(path.c_str(), &st) != 0) {
        const int32_t why = last_error();
        DarwinStat above{};
        return why == kNotFound && darwin_stat(folder_of(path).c_str(), &above) != 0 ? kNoFolder : why;
    }
    if (folder) *folder = is_folder(st);
    write_ref(path, ref);
    return 0;
}

// ---- what is told about a file. FSCatalogInfo of a 64-bit program: 148 bytes, packed to two.
constexpr size_t kInfoSize = 148;
enum : uint32_t {
    kInfoEncoding = 0x1,
    kInfoFlags = 0x2,
    kInfoVolume = 0x4,
    kInfoParent = 0x8,
    kInfoNode = 0x10,
    kInfoCreated = 0x20,
    kInfoChanged = 0x40,
    kInfoAttributes = 0x80,
    kInfoRead = 0x100,
    kInfoBackup = 0x200,
    kInfoPermissions = 0x400,
    kInfoFinder = 0x800,
    kInfoFinderMore = 0x1000,
    kInfoValence = 0x2000,
    kInfoSizes = 0x4000,
    kInfoResource = 0x8000,
    kInfoSharing = 0x10000,
    kInfoPrivileges = 0x20000,
};
constexpr int16_t kVolume = -100;                    // a Mac's first one
constexpr int64_t kMacEpoch = 2082844800;            // from 1904 to 1970, in seconds
template <typename T>
void put(uint8_t* to, size_t at, T v) {
    std::memcpy(to + at, &v, sizeof(v));
}
void put_time(uint8_t* to, size_t at, const darwin::DarwinTimespec& t) {  // UTCDateTime
    const auto seconds = static_cast<uint64_t>(t.tv_sec + kMacEpoch);
    put(to, at, static_cast<uint16_t>(seconds >> 32));
    put(to, at + 2, static_cast<uint32_t>(seconds));
    put(to, at + 6, static_cast<uint16_t>(static_cast<uint64_t>(t.tv_nsec) * 65536 / 1000000000));
}
uint32_t node_number(uint64_t inode) { return static_cast<uint32_t>(inode ^ (inode >> 32)); }

std::vector<std::string> names_in(const std::string& folder, bool& read) {
    std::vector<std::string> names;
    void* const dir = darwin_opendir(folder.c_str());
    read = dir != nullptr;
    if (!dir) return names;
    while (const darwin::DarwinDirent* e = darwin_readdir(dir)) {
        const std::string name = e->d_name;
        if (name != "." && name != "..") names.push_back(name);
    }
    darwin_closedir(dir);
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {  // a Mac's disk keeps them in order
        const int c = strcasecmp(a.c_str(), b.c_str());
        return c ? c < 0 : a < b;
    });
    return names;
}

int32_t tell(const std::string& path, uint32_t which, uint8_t* info) {
    DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) != 0) return last_error();
    if (!info) return 0;
    const bool folder = is_folder(st);
    if (which & kInfoFlags) put<uint16_t>(info, 0, folder ? 0x10 : 0);
    if (which & kInfoVolume) put(info, 2, kVolume);
    if (which & kInfoParent) {
        DarwinStat above{};
        put(info, 4, darwin_stat(folder_of(path).c_str(), &above) == 0 ? node_number(above.st_ino) : 1u);
    }
    if (which & kInfoNode) put(info, 8, node_number(st.st_ino));
    if (which & kInfoSharing) info[12] = 0;
    if (which & kInfoPrivileges) info[13] = 0;
    if (which & kInfoCreated) put_time(info, 16, st.st_birthtimespec);
    if (which & kInfoChanged) put_time(info, 24, st.st_mtimespec);
    if (which & kInfoAttributes) put_time(info, 32, st.st_ctimespec);
    if (which & kInfoRead) put_time(info, 40, st.st_atimespec);
    if (which & kInfoBackup) std::memset(info + 48, 0, 8);
    if (which & kInfoPermissions) {  // user, group, a byte, what this user may do, the mode, the security record
        std::memset(info + 56, 0, 20);
        put(info, 56, st.st_uid);
        put(info, 60, st.st_gid);
        info[65] = 7;
        put(info, 66, st.st_mode);
    }
    if (which & kInfoFinder) std::memset(info + 76, 0, 16);
    if (which & kInfoFinderMore) std::memset(info + 92, 0, 16);
    if (which & kInfoSizes) {
        put<uint64_t>(info, 108, folder ? 0 : static_cast<uint64_t>(st.st_size));
        put<uint64_t>(info, 116, folder ? 0 : (static_cast<uint64_t>(st.st_size) + 4095) & ~uint64_t{4095});
    }
    if (which & kInfoResource) std::memset(info + 124, 0, 16);
    if (which & kInfoValence) {
        bool read = false;
        put(info, 140, folder ? static_cast<uint32_t>(names_in(path, read).size()) : 0u);
    }
    if (which & kInfoEncoding) put<uint32_t>(info, 144, 0);
    return 0;
}

// ---- open forks
struct Fork {
    ~Fork() {
        if (fd >= 0) darwin_close(fd);
    }
    int fd = -1;
    std::atomic<int64_t> mark{0};
};
std::mutex g_fork_mtx;
std::vector<std::shared_ptr<Fork>> g_forks;  // number n is at n - 1
std::shared_ptr<Fork> fork_of(int32_t number) {
    std::lock_guard lock(g_fork_mtx);
    const auto at = static_cast<size_t>(number) - 1;
    return number > 0 && at < g_forks.size() ? g_forks[at] : nullptr;
}
int32_t size_of(const Fork& f, int64_t& size) {
    DarwinStat st{};
    if (darwin_fstat(f.fd, &st) != 0) return last_error();
    size = st.st_size;
    return 0;
}
// Where a mode and an offset lead: the mark, the start, the end, the mark and the offset. The rest of the mode is about caches.
int32_t place(const Fork& f, uint16_t mode, int64_t offset, int64_t& at) {
    at = offset;
    switch (mode & 3) {
        case 0: at = f.mark.load(std::memory_order_relaxed); break;
        case 1: break;
        case 2: {
            int64_t size = 0;
            if (const int32_t why = size_of(f, size)) return why;
            at += size;
            break;
        }
        default: at += f.mark.load(std::memory_order_relaxed);
    }
    return at < 0 ? kBeforeStart : 0;
}

int32_t open_fork(const uint8_t* ref, uint64_t name_length, const char16_t*, int8_t permissions, void* number) {
    const std::string path = path_of(ref);
    if (path.empty() || !number) return kParam;
    if (name_length != 0) return kNoSuchFork;  // the file itself has no name; the other one is the resource fork
    DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) != 0) return last_error();
    if (is_folder(st)) return kNotAFile;
    auto fork = std::make_shared<Fork>();
    const int asked = permissions & 7;  // whatever is allowed, read, write, both, both and shared
    if (asked != 1) fork->fd = darwin_open_mode(path.c_str(), asked == 2 ? 1 : 2, 0);
    if (asked == 1 || (asked == 0 && fork->fd < 0)) fork->fd = darwin_open_mode(path.c_str(), 0, 0);
    if (fork->fd < 0) return last_error();
    size_t at = 0;
    {
        std::lock_guard lock(g_fork_mtx);
        while (at < g_forks.size() && g_forks[at]) ++at;
        if (at >= 32767) return kTooManyOpen;
        if (at == g_forks.size()) g_forks.emplace_back();
        g_forks[at] = std::move(fork);
    }
    const auto n = static_cast<int32_t>(at + 1);
    std::memcpy(number, &n, x86::intel() && !x86::active() ? 2 : 4);  // FSIORefNum: two bytes in a 32-bit program
    return 0;
}
int32_t close_fork(int32_t number) {
    std::shared_ptr<Fork> last;  // closed outside the lock, and only when nobody reads any more
    std::lock_guard lock(g_fork_mtx);
    const auto at = static_cast<size_t>(number) - 1;
    if (number <= 0 || at >= g_forks.size() || !g_forks[at]) return kBadFork;
    last.swap(g_forks[at]);
    return 0;
}
template <typename Step>
int32_t transfer(int32_t number, uint16_t mode, int64_t offset, uint64_t length, const void* memory, uint64_t* done, Step step) {
    if (done) *done = 0;
    const auto f = fork_of(number);
    if (!f) return kBadFork;
    if (length && !memory) return kParam;
    int64_t at = 0;
    if (const int32_t why = place(*f, mode, offset, at)) return why;
    uint64_t n = 0;
    int32_t why = 0;
    while (n < length) {
        const ssize_t r = step(f->fd, n, length - n, static_cast<off_t>(at + static_cast<int64_t>(n)));
        if (r <= 0) {
            why = r == 0 ? kEndOfFile : last_error();
            break;
        }
        n += static_cast<uint64_t>(r);
    }
    f->mark.store(at + static_cast<int64_t>(n), std::memory_order_relaxed);
    if (done) *done = n;
    return why;
}
int32_t read_fork(int32_t number, uint16_t mode, int64_t offset, uint64_t length, void* to, uint64_t* done) {
    return transfer(number, mode, offset, length, to, done,
                    [to](int fd, uint64_t n, uint64_t left, off_t at) { return darwin_pread(fd, static_cast<uint8_t*>(to) + n, left, at); });
}
int32_t write_fork(int32_t number, uint16_t mode, int64_t offset, uint64_t length, const void* from, uint64_t* done) {
    return transfer(number, mode, offset, length, from, done, [from](int fd, uint64_t n, uint64_t left, off_t at) {
        return darwin_pwrite(fd, static_cast<const uint8_t*>(from) + n, left, at);
    });
}

// ---- listing
struct Iterator {
    std::string folder;
    std::vector<std::string> names;  // below the folder
    size_t at = 0;
};
std::mutex g_iterator_mtx;
std::unordered_map<void*, std::shared_ptr<Iterator>> g_iterators;
void collect(const std::string& folder, const std::string& below, std::vector<std::string>& out, int depth) {
    bool read = false;
    for (const std::string& name : names_in(folder + '/' + below, read)) {
        const std::string at = below + name;
        out.push_back(at);
        DarwinStat st{};
        if (depth < 64 && darwin_stat((folder + '/' + at).c_str(), &st) == 0 && is_folder(st)) collect(folder, at + '/', out, depth + 1);
    }
}
int32_t open_iterator(const uint8_t* ref, uint32_t flags, void** out) {
    if (!out) return kParam;
    *out = nullptr;
    auto it = std::make_shared<Iterator>();
    it->folder = path_of(ref);
    if (it->folder.empty()) return kParam;
    DarwinStat st{};
    if (darwin_stat(it->folder.c_str(), &st) != 0) return last_error();
    if (!is_folder(st)) return kNotAFolder;
    if (flags & 1) {  // everything below as well
        collect(it->folder, "", it->names, 0);
    } else {
        bool read = false;
        it->names = names_in(it->folder, read);
        if (!read) return last_error();
    }
    *out = it.get();
    std::lock_guard lock(g_iterator_mtx);
    g_iterators[*out] = std::move(it);
    return 0;
}
int32_t close_iterator(void* iterator) {
    std::lock_guard lock(g_iterator_mtx);
    return g_iterators.erase(iterator) ? 0 : kBadIterator;
}
int32_t next_items(void* iterator, uint64_t most, uint64_t* count, uint8_t* changed, uint32_t which, uint8_t* infos, uint8_t* refs,
                   void*, uint8_t* names) {
    if (count) *count = 0;
    if (changed) *changed = 0;
    std::shared_ptr<Iterator> it;
    {
        std::lock_guard lock(g_iterator_mtx);
        if (const auto found = g_iterators.find(iterator); found != g_iterators.end()) it = found->second;
    }
    if (!it) return kBadIterator;
    if (!count || most == 0) return kParam;
    uint64_t n = 0;
    while (n < most && it->at < it->names.size()) {
        const std::string path = (it->folder == "/" ? "" : it->folder) + '/' + it->names[it->at++];
        if (infos && tell(path, which, infos + n * kInfoSize) != 0) continue;  // gone since the folder was read
        if (refs) write_ref(path, refs + n * kRefSize);
        if (names) write_name(leaf_of(path), names + n * 512);
        ++n;
    }
    *count = n;
    return n ? 0 : kNoMoreItems;
}

// ---- making, moving, taking away
int32_t create_file(const uint8_t* parent, uint64_t length, const char16_t* name, uint32_t, const void*, uint8_t* ref, void*) {
    std::string path;
    if (const int32_t why = inside(parent, length, name, path)) return why;
    const int fd = darwin_open_mode(path.c_str(), 0x0001 | 0x0200 | 0x0800, 0644);  // O_WRONLY, O_CREAT, O_EXCL
    if (fd < 0) return last_error();
    darwin_close(fd);
    write_ref(path, ref);
    return 0;
}
int32_t create_folder(const uint8_t* parent, uint64_t length, const char16_t* name, uint32_t, const void*, uint8_t* ref, void*,
                      uint32_t* number) {
    std::string path;
    if (const int32_t why = inside(parent, length, name, path)) return why;
    if (darwin_mkdir(path.c_str(), 0755) != 0) return last_error();
    write_ref(path, ref);
    DarwinStat st{};
    if (number) *number = darwin_stat(path.c_str(), &st) == 0 ? node_number(st.st_ino) : 0;
    return 0;
}
int32_t remove(const uint8_t* ref) {
    const std::string path = path_of(ref);
    if (path.empty()) return kParam;
    DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) != 0) return last_error();
    return result(is_folder(st) ? darwin_rmdir(path.c_str()) : darwin_unlink(path.c_str()));
}
int32_t rename_to(const std::string& from, const std::string& to, uint8_t* ref) {
    DarwinStat a{}, b{};
    if (darwin_stat(from.c_str(), &a) != 0) return last_error();
    if (darwin_stat(to.c_str(), &b) == 0 && b.st_ino != a.st_ino) return kExists;  // the same file: only the letter case changes
    if (darwin_rename(from.c_str(), to.c_str()) != 0) return last_error();
    moved(from, to);
    write_ref(to, ref);
    return 0;
}
int32_t rename_in_place(const uint8_t* ref, uint64_t length, const char16_t* name, uint32_t, uint8_t* now) {
    const std::string from = path_of(ref);
    if (from.empty() || !name || length > 255) return kParam;
    std::string to;
    if (const int32_t why = inside(folder_of(from), utf16_to_utf8(name, length), to)) return why;
    return rename_to(from, to, now);
}
int32_t move_into(const uint8_t* ref, const uint8_t* folder, uint8_t* now) {
    const std::string from = path_of(ref);
    std::string to;
    if (const int32_t why = destination(from, folder, nullptr, to)) return why;
    return rename_to(from, to, now);
}
constexpr uint32_t kOverwrite = 1;
int32_t copy_into(const uint8_t* ref, const uint8_t* folder, const void* name, uint8_t* made, uint32_t options) {
    const std::string from = path_of(ref);
    std::string to;
    if (const int32_t why = destination(from, folder, name, to)) return why;
    DarwinStat st{}, there{};
    if (darwin_stat(from.c_str(), &st) != 0) return last_error();
    if (darwin_stat(to.c_str(), &there) == 0) {
        if (!(options & kOverwrite)) return kExists;
        if (there.st_ino == st.st_ino && there.st_dev == st.st_dev) return kParam;
    }
    const std::string host = darwin::remap_darwin_path(to.c_str());
    std::error_code ec;
    std::filesystem::copy(darwin::remap_darwin_path(from.c_str()), host,
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
    darwin::note_host_path_changed(host, true);
    if (ec) return ec.value() == ENOSPC ? kDiskFull : ec.value() == EACCES ? kDenied : kIoError;
    write_ref(to, made);
    return 0;
}
int32_t change(const uint8_t* ref, uint32_t which, const uint8_t* info) {
    const std::string path = path_of(ref);
    if (path.empty() || !info) return kParam;
    DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) != 0) return last_error();
    if (which & (kInfoChanged | kInfoRead)) {
        const auto time_at = [&](size_t at, uint32_t bit) {
            darwin::DarwinTimespec t{0, -2};  // UTIME_OMIT
            if (!(which & bit)) return t;
            uint16_t high = 0, part = 0;
            uint32_t low = 0;
            std::memcpy(&high, info + at, 2);
            std::memcpy(&low, info + at + 2, 4);
            std::memcpy(&part, info + at + 6, 2);
            t.tv_sec = static_cast<int64_t>(uint64_t{high} << 32 | low) - kMacEpoch;
            t.tv_nsec = static_cast<int64_t>(part) * 1000000000 / 65536;
            return t;
        };
        const darwin::DarwinTimespec times[2] = {time_at(40, kInfoRead), time_at(24, kInfoChanged)};
        darwin_utimensat(-2, path.c_str(), times, 0);  // a phone's shared storage may keep its own dates
    }
    if (which & kInfoPermissions) {
        uint16_t mode = 0;
        std::memcpy(&mode, info + 66, 2);
        if (mode & 0777) darwin_chmod(path.c_str(), mode & 0777);
    }
    return 0;
}

// The disk: a Mac has the one it was started from.
int32_t volume(int16_t number, uint64_t index, int16_t* actual, uint32_t, uint8_t* info, void* name, uint8_t* root) {
    if (index > 1 || (index == 0 && number != kVolume && number != 0)) return kNoVolume;
    if (actual) *actual = kVolume;
    if (info) {
        struct ::statvfs v{};
        if (darwin::host_volume_stat(home_dir(), &v) != 0) return kIoError;
        const uint64_t unit = v.f_frsize ? v.f_frsize : v.f_bsize, total = v.f_blocks * unit, room = v.f_bavail * unit;
        uint64_t block = 4096;
        while (total / block > 0xffffffff) block *= 2;
        std::memset(info, 0, 124);
        put(info, 40, total);
        put(info, 48, room);
        put(info, 56, static_cast<uint32_t>(block));
        put(info, 60, static_cast<uint32_t>(total / block));
        put(info, 64, static_cast<uint32_t>(room / block));
        put<uint32_t>(info, 72, 4096);
        put<uint32_t>(info, 76, 4096);
        put<uint16_t>(info, 120, 0x482b);  // 'H+'
    }
    if (name) write_name("Macintosh HD", name);
    if (root) write_ref("/", root);
    return 0;
}

int32_t same_file(const uint8_t* a, const uint8_t* b) {
    const std::string one = path_of(a), two = path_of(b);
    if (one.empty() || two.empty()) return kParam;
    if (one == two) return 0;
    DarwinStat x{}, y{};
    if (darwin_stat(one.c_str(), &x) != 0 || darwin_stat(two.c_str(), &y) != 0) return last_error();
    return x.st_dev == y.st_dev && x.st_ino == y.st_ino ? 0 : -1420;  // errFSRefsDifferent
}
int32_t whether_alias(const uint8_t* ref, uint8_t* alias, uint8_t* folder) {
    const std::string path = path_of(ref);
    if (path.empty()) return kParam;
    if (alias) *alias = 0;
    DarwinStat st{};
    if (folder) *folder = darwin_stat(path.c_str(), &st) == 0 && is_folder(st);
    return 0;
}

// The user's folders under HOME for every domain, made if missing; the system's frameworks are where a Mac has them.
int32_t find_folder(int16_t domain, uint32_t type, uint8_t, uint8_t* ref) {
    if (!ref) return kParam;
    if (type == 0x6672616d && domain != -32763) {  // 'fram', and not the user's own
        write_ref(kFrameworks, ref);
        return 0;
    }
    const std::string path = folder_type_path(type);
    if (path.empty()) {
        const char t[5] = {static_cast<char>(type >> 24), static_cast<char>(type >> 16), static_cast<char>(type >> 8),
                           static_cast<char>(type), 0};
        log_once((std::string("FSFindFolder '") + t + "'").c_str(), __builtin_return_address(0), "folder type not known here: fnfErr");
        return kNotFound;
    }
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    write_ref(tidy(path), ref);
    return 0;
}

// Before there were references a folder was a disk and a number, and a file that and a name. The number is that of the folder's
// path. Unity 4 and everything else with the code of Apple's examples finds OpenGL.framework so, to look OpenGL's functions up
// in it (Caveman World, 2027-01-01): FindFolder for the frameworks, PBMakeFSRefSync for the one in there.
constexpr int32_t kTopFolder = 2, kFirstFolder = 0x100;
int32_t find_numbered_folder(int16_t domain, uint32_t type, uint8_t create, int16_t* disk, int32_t* number) {
    uint8_t ref[kRefSize];
    if (const int32_t why = find_folder(domain, type, create, ref)) return why;
    uint32_t at = 0;
    std::memcpy(&at, ref + 4, 4);
    if (disk) *disk = kVolume;
    if (number) *number = kFirstFolder + static_cast<int32_t>(at);
    return 0;
}
// `name`, its length first: one in the folder, ":folder:name" from there on, or "disk:folder:name".
int32_t make_ref_in(int32_t number, const uint8_t* name, uint8_t* ref) {
    std::string path, rest = name ? std::string(reinterpret_cast<const char*>(name + 1), name[0]) : std::string();
    const size_t colon = rest.find(':');
    if (number == kTopFolder || number == 0 || (colon != std::string::npos && colon > 0)) {
        path = "/";
        if (colon != std::string::npos && colon > 0) rest.erase(0, colon);
    } else {
        std::lock_guard lock(g_ref_mtx);
        if (number >= kFirstFolder && static_cast<size_t>(number - kFirstFolder) < g_ref_paths.size()) path = g_ref_paths[number - kFirstFolder];
    }
    if (path.empty()) return kNoFolder;
    for (size_t at = 0; at < rest.size();) {
        const size_t end = std::min(rest.find(':', at), rest.size());
        if (end > at) {
            if (const int32_t why = inside(path, rest.substr(at, end - at), path)) return why;
        }
        at = end + 1;
    }
    return make_ref(path.c_str(), ref, nullptr);
}

void register_all(loader::SymbolResolver& resolver) {
    const auto reg = [&](const char* name, auto fn) {
        resolver.register_host_library_symbol("CoreServices", name, ::machlator::x86::host_fn(+fn));
    };
    reg("_FSPathMakeRef", &make_ref);
    reg("_FSRefMakePath", [](const uint8_t* ref, char* to, uint32_t room) -> int32_t {
        const std::string path = path_of(ref);
        if (!to || path.empty()) return kParam;
        if (path.size() >= room) return kPathTooLong;
        std::memcpy(to, path.c_str(), path.size() + 1);
        return 0;
    });
    reg("_FSMakeFSRefUnicode", [](const uint8_t* parent, uint64_t length, const char16_t* name, uint32_t, uint8_t* ref) -> int32_t {
        std::string path;
        if (const int32_t why = inside(parent, length, name, path)) return why;
        return make_ref(path.c_str(), ref, nullptr);
    });
    reg("_FSFindFolder", &find_folder);
    reg("_FindFolder", &find_numbered_folder);
    reg("_MLRMakeFSRef", &make_ref_in);  // PBMakeFSRefSync, which 32-bit programs alone have (m32_cf.c)
    reg("_FSCompareFSRefs", &same_file);
    reg("_FSIsAliasFile", &whether_alias);
    reg("_FSResolveAliasFile", [](uint8_t* ref, uint8_t, uint8_t* folder, uint8_t* alias) -> int32_t { return whether_alias(ref, alias, folder); });
    reg("_FSGetCatalogInfo", [](const uint8_t* ref, uint32_t which, uint8_t* info, void* name, void*, uint8_t* parent) -> int32_t {
        const std::string path = path_of(ref);
        if (path.empty()) return kParam;
        if (const int32_t why = tell(path, which, info)) return why;
        if (name) write_name(leaf_of(path), name);
        write_ref(folder_of(path), parent);
        return 0;
    });
    reg("_FSSetCatalogInfo", &change);
    reg("_FSOpenIterator", &open_iterator);
    reg("_FSCloseIterator", &close_iterator);
    reg("_FSGetCatalogInfoBulk", &next_items);
    reg("_FSCreateFileUnicode", &create_file);
    reg("_FSCreateDirectoryUnicode", &create_folder);
    reg("_FSDeleteObject", &remove);
    reg("_FSRenameUnicode", &rename_in_place);
    reg("_FSMoveObject", &move_into);
    reg("_FSCopyObjectSync", &copy_into);
    reg("_FSMoveObjectSync", [](const uint8_t* ref, const uint8_t* folder, const void* name, uint8_t* now, uint32_t options) -> int32_t {
        const std::string from = path_of(ref);
        std::string to;
        if (const int32_t why = destination(from, folder, name, to)) return why;
        DarwinStat st{};
        if ((options & kOverwrite) && darwin_stat(to.c_str(), &st) == 0 && !is_folder(st)) darwin_unlink(to.c_str());
        return rename_to(from, to, now);
    });
    reg("_FSGetVolumeInfo", &volume);
    reg("_FSGetDataForkName", [](uint16_t* name) -> int32_t {
        if (!name) return kParam;
        *name = 0;
        return 0;
    });
    reg("_FSGetResourceForkName", [](void* name) -> int32_t {
        if (!name) return kParam;
        write_name("RESOURCE_FORK", name);
        return 0;
    });
    reg("_FSOpenFork", &open_fork);
    reg("_FSCloseFork", &close_fork);
    reg("_FSReadFork", &read_fork);
    reg("_FSWriteFork", &write_fork);
    reg("_FSFlushFork", [](int32_t number) -> int32_t {
        const auto f = fork_of(number);
        return f ? result(darwin_fsync(f->fd)) : static_cast<int32_t>(kBadFork);
    });
    reg("_FSGetForkSize", [](int32_t number, int64_t* size) -> int32_t {
        const auto f = fork_of(number);
        if (!f) return kBadFork;
        return size ? size_of(*f, *size) : static_cast<int32_t>(kParam);
    });
    reg("_FSSetForkSize", [](int32_t number, uint16_t mode, int64_t offset) -> int32_t {
        const auto f = fork_of(number);
        if (!f) return kBadFork;
        int64_t at = 0;
        if (const int32_t why = place(*f, mode, offset, at)) return why;
        return result(darwin_ftruncate(f->fd, at));
    });
    reg("_FSGetForkPosition", [](int32_t number, int64_t* at) -> int32_t {
        const auto f = fork_of(number);
        if (!f) return kBadFork;
        if (!at) return kParam;
        *at = f->mark.load(std::memory_order_relaxed);
        return 0;
    });
    reg("_FSSetForkPosition", [](int32_t number, uint16_t mode, int64_t offset) -> int32_t {
        const auto f = fork_of(number);
        if (!f) return kBadFork;
        int64_t at = 0, size = 0;
        if (const int32_t why = place(*f, mode, offset, at)) return why;
        if (const int32_t why = size_of(*f, size)) return why;
        f->mark.store(std::min(at, size), std::memory_order_relaxed);
        return at > size ? kEndOfFile : 0;
    });
    reg("_FSAllocateFork", [](int32_t number, uint16_t, uint16_t, int64_t, uint64_t asked, uint64_t* got) -> int32_t {
        if (got) *got = asked;
        return fork_of(number) ? 0 : static_cast<int32_t>(kBadFork);
    });

    // The Resource and Memory Managers beside it: no resource of the system's is here, and memory behind a handle stays.
    reg("_GetIntlResource", [](int16_t) -> void* { return nullptr; });
    reg("_ReleaseResource", [](void*) {});
    reg("_HLock", [](void*) {});
    reg("_HUnlock", [](void*) {});
    reg("_GetDateTime", [](uint32_t* seconds) {
        if (!seconds) return;
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
        localtime_r(&now, &tm);
        *seconds = static_cast<uint32_t>(now + tm.tm_gmtoff + kMacEpoch);
    });
    reg("_DurationToNanoseconds", [](int32_t d) -> uint64_t {  // milliseconds, microseconds when negative
        return d < 0 ? static_cast<uint64_t>(-int64_t{d}) * 1000 : static_cast<uint64_t>(d) * 1000000;
    });
}

}  // namespace files
