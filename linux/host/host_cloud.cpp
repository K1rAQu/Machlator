#include "host_cloud.hpp"

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace machlator::linux_host {
namespace {

namespace fs = std::filesystem;

constexpr const char* kCloudFile = "machlator-home.mlrcloud";
constexpr char kMagic[8] = {'M', 'L', 'R', 'C', 'L', 'D', '0', '1'};
constexpr size_t kMaxBytes = 64u << 20;

std::mutex g_mu;
std::string g_data_dir, g_bundle_id;
bool g_pushed = false;

void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "machlator cloud: ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
}

// Rebuilt by the game: not kept in the cloud.
bool skipped(const std::string& rel) {
    for (const char* prefix : {"Library/Caches/", "Library/Logs/", "Library/Saved Application State/", ".Trash/"}) {
        if (rel.rfind(prefix, 0) == 0) return true;
    }
    return false;
}

uint64_t fnv1a(const std::vector<uint8_t>& b) {
    uint64_t h = 1469598103934665603ull;
    for (uint8_t c : b) h = (h ^ c) * 1099511628211ull;
    return h;
}

template <typename T>
void put(std::vector<uint8_t>& out, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(v));
}
template <typename T>
bool get(const std::vector<uint8_t>& in, size_t& at, T& v) {
    if (in.size() - at < sizeof(v)) return false;
    std::memcpy(&v, in.data() + at, sizeof(v));
    at += sizeof(v);
    return true;
}

// The home as one file: magic, then per file (sorted by path) u32 path length, path, i64 mtime, u64 size, bytes.
// False when a file of the home could not be read: an archive without it would delete it on the other devices.
bool pack(const fs::path& home, std::vector<uint8_t>& out, size_t* files) {
    out.assign(kMagic, kMagic + sizeof(kMagic));
    *files = 0;
    std::error_code ec;
    if (!fs::is_directory(home, ec)) return true;
    std::vector<std::string> rels;
    for (auto it = fs::recursive_directory_iterator(home, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->is_symlink(ec)) continue;
        const std::string rel = fs::relative(it->path(), home, ec).generic_string();
        if (!ec && !rel.empty() && !skipped(rel)) rels.push_back(rel);
    }
    if (ec) {
        say("the home could not be listed (%s)", ec.message().c_str());
        return false;
    }
    std::sort(rels.begin(), rels.end());
    for (const std::string& rel : rels) {
        const fs::path p = home / rel;
        std::ifstream f(p, std::ios::binary);
        std::vector<uint8_t> data;
        if (f) data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        if (!f && !f.eof()) {
            say("%s could not be read", rel.c_str());
            return false;
        }
        struct stat st {};
        const int64_t mtime = ::stat(p.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_mtime) : 0;
        put(out, static_cast<uint32_t>(rel.size()));
        out.insert(out.end(), rel.begin(), rel.end());
        put(out, mtime);
        put(out, static_cast<uint64_t>(data.size()));
        out.insert(out.end(), data.begin(), data.end());
        ++*files;
    }
    return true;
}

// Written beside the target and moved in, so a failed write leaves no half file.
bool write_file(const std::string& path, const std::vector<uint8_t>& data) {
    const std::string tmp = path + ".part";
    {
        std::error_code dir_ec;
        fs::create_directories(fs::path(path).parent_path(), dir_ec);
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        f.close();
        if (!f) {
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

// The home as this device had it, kept in the data folder. False when it could not be written.
bool keep_conflict(const std::string& data_dir, const std::vector<uint8_t>& local, std::string& path) {
    path = data_dir + "/cloud-conflict-" + std::to_string(std::time(nullptr)) + ".mlrcloud";
    return write_file(path, local);
}

bool safe_rel(const std::string& rel) {
    if (rel.empty() || rel[0] == '/') return false;
    for (const auto& part : fs::path(rel)) {
        if (part == ".." || part == ".") return false;
    }
    return true;
}

struct Entry {
    std::string rel;
    int64_t mtime;
    size_t at, size;
};

// The whole archive is read before anything is written: a damaged copy leaves the home untouched.
bool parse(const std::vector<uint8_t>& in, std::vector<Entry>& out) {
    if (in.size() < sizeof(kMagic) || std::memcmp(in.data(), kMagic, sizeof(kMagic)) != 0) return false;
    size_t at = sizeof(kMagic);
    while (at < in.size()) {
        uint32_t len = 0;
        int64_t mtime = 0;
        uint64_t size = 0;
        if (!get(in, at, len) || in.size() - at < len) return false;
        std::string rel(reinterpret_cast<const char*>(in.data() + at), len);
        at += len;
        if (!get(in, at, mtime) || !get(in, at, size) || in.size() - at < size || !safe_rel(rel)) return false;
        if (!skipped(rel)) out.push_back({std::move(rel), mtime, at, static_cast<size_t>(size)});
        at += size;
    }
    return true;
}

// The home becomes the archive: every file is staged beside its place first, then all are moved in, then files the
// archive does not have (deleted on the device that uploaded it) are removed. Null when done, else what went wrong.
const char* unpack(const std::vector<uint8_t>& in, const std::vector<Entry>& entries, const fs::path& home) {
    std::vector<fs::path> staged;
    auto drop_staged = [&] {
        std::error_code ec;
        for (const fs::path& t : staged) fs::remove(t, ec);
    };
    for (const Entry& e : entries) {
        const fs::path p = home / e.rel;
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        const fs::path tmp = p.string() + ".mlrcloud-part";
        staged.push_back(tmp);
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(in.data() + e.at), static_cast<std::streamsize>(e.size));
        f.close();
        if (!f) {
            drop_staged();
            return "a file could not be written: the home was left as it is";
        }
    }
    std::vector<std::string> keep;
    for (size_t i = 0; i < entries.size(); ++i) {
        const fs::path p = home / entries[i].rel;
        std::error_code ec;
        fs::rename(staged[i], p, ec);
        if (ec) {
            drop_staged();
            return "a file could not be moved into place: the home is partly the cloud's";
        }
        const struct timespec times[2] = {{entries[i].mtime, 0}, {entries[i].mtime, 0}};
        ::utimensat(AT_FDCWD, p.c_str(), times, 0);
        keep.push_back(entries[i].rel);
    }
    std::sort(keep.begin(), keep.end());
    std::vector<fs::path> gone;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(home, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->is_symlink(ec)) continue;
        const std::string rel = fs::relative(it->path(), home, ec).generic_string();
        if (!ec && !rel.empty() && !skipped(rel) && !std::binary_search(keep.begin(), keep.end(), rel)) {
            gone.push_back(it->path());
        }
    }
    for (const fs::path& p : gone) fs::remove(p, ec);
    return nullptr;
}

// Saves of the game's Windows build, which Steam keeps for an Auto-Cloud root it cannot resolve here
// (<client>/userdata/<user>/<app>/ac/WinAppDataLocalLow/<Company>/<Product>/...), go into the Mac home where a Unity game
// keeps the same files: Application Support/<bundle id>/ or Application Support/<Company>/<Product>/, whichever the game
// made. Only files the home does not have; only until the home was first kept in the cloud (afterwards the home is the
// game's own and a save deleted there stays deleted). DREDGE loads its Windows save this way.
void import_windows_saves(const fs::path& home) {
    const char* client = std::getenv("STEAM_COMPAT_CLIENT_INSTALL_PATH");
    const char* app = std::getenv("SteamAppId");
    if (!client || !*client || !app || !*app) return;
    std::error_code ec;
    fs::path newest;
    fs::file_time_type newest_time{};
    for (const auto& user : fs::directory_iterator(fs::path(client) / "userdata", ec)) {
        const fs::path ac = user.path() / app / "ac" / "WinAppDataLocalLow";
        std::error_code e2;
        if (!fs::is_directory(ac, e2)) continue;
        const auto t = fs::last_write_time(ac, e2);
        if (newest.empty() || t > newest_time) {
            newest = ac;
            newest_time = t;
        }
    }
    if (newest.empty()) return;
    const fs::path support = home / "Library" / "Application Support";
    for (const auto& company : fs::directory_iterator(newest, ec)) {
        std::error_code e2;
        for (const auto& product : fs::directory_iterator(company.path(), e2)) {
            fs::path dest;
            for (const fs::path& c : {support / g_bundle_id, support / company.path().filename() / product.path().filename()}) {
                std::error_code e3;
                if (!g_bundle_id.empty() && fs::is_directory(c, e3)) {
                    dest = c;
                    break;
                }
            }
            if (dest.empty()) continue;
            size_t copied = 0;
            std::error_code e4;
            for (auto it = fs::recursive_directory_iterator(product.path(), e4); !e4 && it != fs::recursive_directory_iterator();
                 it.increment(e4)) {
                if (!it->is_regular_file(e4)) continue;
                const fs::path target = dest / fs::relative(it->path(), product.path(), e4);
                if (e4 || fs::exists(target, e4)) continue;
                fs::create_directories(target.parent_path(), e4);
                if (fs::copy_file(it->path(), target, e4)) ++copied;
            }
            if (copied) {
                say("%zu save file(s) of the Windows build taken from Steam's Auto-Cloud copy (%s) into %s", copied,
                    product.path().c_str(), dest.c_str());
            }
        }
    }
}

std::string state_path() { return g_data_dir + "/cloud.state"; }
uint64_t read_state() {
    std::ifstream f(state_path());
    unsigned long long h = 0;
    return (f >> std::hex >> h) ? h : 0;
}
void write_state(uint64_t h) {
    std::ofstream f(state_path(), std::ios::trunc);
    f << std::hex << h << "\n";
}

// The game's Steam client, asked through public, stable interfaces. ISteamClient: 0 CreateSteamPipe,
// 1 BReleaseSteamPipe, 2 ConnectToGlobalUser, 4 ReleaseUser, 17 GetISteamRemoteStorage. ISteamRemoteStorage016:
// 0 FileWrite, 1 FileRead, 13 FileExists, 15 GetFileSize, 20 GetQuota, 21 IsCloudEnabledForAccount,
// 22 IsCloudEnabledForApp.
class Steam {
public:
    ~Steam() {
        if (!client_) return;
        void** vt = *static_cast<void***>(client_);
        if (user_) reinterpret_cast<void (*)(void*, int32_t, int32_t)>(vt[4])(client_, pipe_, user_);
        if (pipe_) reinterpret_cast<bool (*)(void*, int32_t)>(vt[1])(client_, pipe_);
    }
    bool connect() {
        const char* lib = std::getenv("MACHLATOR_STEAM_LIBDIR");
        const char* app = std::getenv("SteamAppId");
        if (!lib || !*lib || !app || !*app) return false;
        void* h = dlopen((std::string(lib) + "/steamclient.so").c_str(), RTLD_NOW | RTLD_GLOBAL);
        auto create = h ? reinterpret_cast<void* (*)(const char*, int*)>(dlsym(h, "CreateInterface")) : nullptr;
        int rc = 0;
        client_ = create ? create("SteamClient017", &rc) : nullptr;
        if (!client_) {
            say("no Steam client: nothing synced");
            return false;
        }
        void** vt = *static_cast<void***>(client_);
        pipe_ = reinterpret_cast<int32_t (*)(void*)>(vt[0])(client_);
        user_ = pipe_ ? reinterpret_cast<int32_t (*)(void*, int32_t)>(vt[2])(client_, pipe_) : 0;
        rs_ = user_ ? reinterpret_cast<void* (*)(void*, int32_t, int32_t, const char*)>(vt[17])(
                          client_, user_, pipe_, "STEAMREMOTESTORAGE_INTERFACE_VERSION016")
                    : nullptr;
        if (!rs_) {
            say("the Steam client has no signed-in user: nothing synced");
            return false;
        }
        uint64_t total = 0;
        if (!call<bool, uint64_t*, uint64_t*>(20, &total, &avail_) || total == 0 || avail_ > total) {
            say("Steam Cloud answered no usable quota (total %llu, free %llu): nothing synced",
                static_cast<unsigned long long>(total), static_cast<unsigned long long>(avail_));
            return false;
        }
        if (!call<bool>(21) || !call<bool>(22)) {
            say("Steam Cloud is off for this account or game: nothing synced");
            return false;
        }
        return true;
    }
    bool exists() { return call<bool, const char*>(13, kCloudFile); }
    bool read(std::vector<uint8_t>& out) {
        const int32_t n = call<int32_t, const char*>(15, kCloudFile);
        if (n <= 0 || static_cast<size_t>(n) > kMaxBytes) return false;
        out.resize(static_cast<size_t>(n));
        return call<int32_t, const char*, void*, int32_t>(1, kCloudFile, out.data(), n) == n;
    }
    bool write(const std::vector<uint8_t>& data) {
        const uint64_t room = avail_ + (exists() ? static_cast<uint64_t>(call<int32_t, const char*>(15, kCloudFile)) : 0);
        if (data.size() > room || data.size() > kMaxBytes) {
            say("the home (%zu bytes) does not fit the game's Steam Cloud (%llu bytes free): not uploaded", data.size(),
                static_cast<unsigned long long>(room));
            return false;
        }
        return call<bool, const char*, const void*, int32_t>(0, kCloudFile, data.data(), static_cast<int32_t>(data.size()));
    }

private:
    template <typename R, typename... A>
    R call(int slot, A... a) {
        void** vt = *static_cast<void***>(rs_);
        return reinterpret_cast<R (*)(void*, A...)>(vt[slot])(rs_, a...);
    }
    void* client_ = nullptr;
    void* rs_ = nullptr;
    int32_t pipe_ = 0, user_ = 0;
    uint64_t avail_ = 0;
};

}  // namespace

void cloud_pull(const std::string& data_dir, const std::string& bundle_id) {
    {
        std::lock_guard lk(g_mu);
        g_data_dir = data_dir;
        g_bundle_id = bundle_id;
    }
    Steam steam;
    if (!steam.connect()) return;
    if (!steam.exists()) {
        say("no home in the cloud yet");
        if (read_state() == 0) import_windows_saves(fs::path(data_dir) / "home");
        return;
    }
    std::vector<uint8_t> cloud;
    std::vector<Entry> entries;
    if (!steam.read(cloud)) {
        say("the cloud's home could not be read: left as it is");
        return;
    }
    if (!parse(cloud, entries)) {
        say("the cloud's home is damaged: left as it is");
        return;
    }
    const uint64_t synced = read_state(), cloud_hash = fnv1a(cloud);
    if (cloud_hash == synced) {
        say("home in step with the cloud");
        return;
    }
    const fs::path home = fs::path(data_dir) / "home";
    size_t local_files = 0;
    std::vector<uint8_t> local;
    if (!pack(home, local, &local_files)) {
        say("the cloud's home was not taken: the home here could not be backed up first");
        return;
    }
    if (fnv1a(local) == cloud_hash) {
        write_state(cloud_hash);
        return;
    }
    if (local_files > 0 && fnv1a(local) != synced) {
        // Changed here as well (or never synced): kept beside the home before the cloud's copy replaces it.
        std::string keep;
        if (!keep_conflict(data_dir, local, keep)) {
            say("the cloud's home was not taken: the home changed here too and could not be kept as %s", keep.c_str());
            return;
        }
        say("the home changed here too: kept as %s", keep.c_str());
    }
    // Taking the cloud's copy replaces and removes files: the home as it was stays in one backup, whatever happened here.
    if (!write_file(data_dir + "/cloud-backup.mlrcloud", local)) {
        say("the cloud's home was not taken: %s/cloud-backup.mlrcloud could not be written", data_dir.c_str());
        return;
    }
    if (const char* err = unpack(cloud, entries, home)) {
        say("the cloud's home was not taken: %s", err);
        return;
    }
    write_state(cloud_hash);
    say("home taken from the cloud: %zu file(s), %zu bytes", entries.size(), cloud.size());
}

void cloud_push() {
    std::lock_guard lk(g_mu);
    if (g_pushed || g_data_dir.empty()) return;
    g_pushed = true;
    const uint64_t synced = read_state();
    if (synced == 0) import_windows_saves(fs::path(g_data_dir) / "home");
    size_t files = 0;
    std::vector<uint8_t> local;
    if (!pack(fs::path(g_data_dir) / "home", local, &files)) {
        say("not uploaded: the cloud would lose the files that could not be read");
        return;
    }
    const uint64_t h = fnv1a(local);
    if (files == 0 || h == synced) return;
    Steam steam;
    if (!steam.connect()) return;
    // The cloud's copy is only replaced when it is the one this device last took or uploaded. Otherwise (this device never
    // took it, or another device uploaded since) the upload would delete the other device's saves.
    if (steam.exists()) {
        std::vector<uint8_t> cloud;
        const bool read = steam.read(cloud);
        if (read && fnv1a(cloud) == h) {
            write_state(h);
            return;
        }
        if (!read || fnv1a(cloud) != synced) {
            std::string keep;
            const bool kept = keep_conflict(g_data_dir, local, keep);
            say("not uploaded: %s; this home %s %s", read ? "the cloud's home is not the one this device last took" :
                "the cloud's home could not be read", kept ? "is kept as" : "could not be kept as", keep.c_str());
            return;
        }
    }
    if (steam.write(local)) {
        write_state(h);
        say("home kept in the cloud: %zu file(s), %zu bytes", files, local.size());
    } else {
        say("the home could not be written to the cloud");
    }
}

}  // namespace machlator::linux_host
