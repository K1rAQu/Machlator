// Paths a game has rebuilt from its home folder (darwin_errno_fs.cpp, rebuilt_home_at): in upper case, or without the first
// '/' and so inside its data folder. They have to reach the home folder, whatever letter case the files there have.
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/logger.hpp"
#include "darwin/darwin_abi.hpp"

namespace machlator {
void log_msg(LogLevel, const char*, const char*, ...) {}
bool log_first_time(const char*) { return false; }
LogLevel min_log_level() { return LogLevel::Info; }
void flush_log() {}
namespace vfs {  // no network game
bool active() { return false; }
std::string map_path(const std::string& p) { return p; }
void forget_fd(int) {}
}  // namespace vfs
namespace objc {
uintptr_t game_vm_address(const void*) { return 0; }
}  // namespace objc
namespace darwin {
void sd_reads_opened(FILE*, const char*) {}
void kqueue_note_close(int) {}
void kqueue_note_dup(int, int) {}
}  // namespace darwin
}  // namespace machlator
extern "C" void darwin_note_opened_file(FILE*, const char*, const char*) {}
extern "C" void darwin_note_opened_fd(int, const char*, bool) {}
extern "C" void darwin_note_fd_written(int, const void*, size_t) {}
extern "C" void darwin_note_fd_closed(int) {}

extern "C" int darwin_open(const char* path, int oflag, ...);
extern "C" FILE* darwin_fopen(const char* path, const char* mode);

namespace fs = std::filesystem;
using machlator::darwin::remap_darwin_path;

namespace {
int g_failed = 0, g_checks = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
}
void check_path(const std::string& asked, const std::string& want, const char* what) {
    const std::string got = remap_darwin_path(asked.c_str());
    check(got == want, what);
    if (got != want) std::printf("     asked %s\n     got   %s\n     want  %s\n", asked.c_str(), got.c_str(), want.c_str());
}
std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; });
    return s;
}
void put(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
}
std::string text_of(const std::string& path) {
    std::string out;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char b[256];
        out.assign(b, std::fread(b, 1, sizeof(b), f));
        std::fclose(f);
    }
    return out;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string root = argv[1];  // this run's own folder, empty
    const std::string app = root + "/Game.app", data = app + "/Contents/Resources/GAMEDATA";
    const std::string user = root + "/data/com.Test.App/data", home = user + "/home";
    const std::string nms = home + "/Library/Application Support/HelloGames/NMS";
    fs::create_directories(nms);
    fs::create_directories(data + "/PCBANKS");
    put(data + "/PCBANKS/a.pak", "pak");
    machlator::darwin::set_path_mappings(app, user);

    // A file is opened by the name the game gives before its folder has been listed (unlisted_bundle_file). `listed`: does a
    // name in another letter case reach the disk's name, which only the folder's table knows here.
    {
        const std::string dir = data + "/Folders/Data/5E";
        // Before the first lookup: a file made behind the runtime's back is not in a folder it has listed.
        put(dir + "/Balance.bin", "balance");
        put(dir + "/b/c.bin", "deep");
        put(data + "/Folders/other.bin", "other");
        put(data + "/New/x.txt", "one");
        put(data + "/New/y.txt", "two");
        fs::create_directories(root + "/outside");
        put(root + "/outside/f.txt", "outside");
        fs::create_directories(data + "/Links");
        fs::create_symlink(root + "/outside", data + "/Links/out");
        put(data + "/Rel/file.bin", "rel");
        const auto read = [](const std::string& path) {
            std::string out = "-";
            const int fd = darwin_open(path.c_str(), 0);
            if (fd < 0) {
                std::printf("     errno %d: %s\n", errno, path.c_str());
                return out;
            }
            char b[64];
            const ssize_t n = ::read(fd, b, sizeof(b));
            out.assign(b, n > 0 ? static_cast<size_t>(n) : 0);
            ::close(fd);
            return out;
        };
        const auto read_f = [](const std::string& path, const char* mode) {
            std::string out = "-";
            FILE* f = darwin_fopen(path.c_str(), mode);
            if (!f) return out;
            char b[64];
            out.assign(b, std::fread(b, 1, sizeof(b), f));
            std::fclose(f);
            return out;
        };
        check(read(dir + "/Balance.bin") == "balance", "the exact name, nothing listed yet");
        check(read_f(dir + "/b/c.bin", "rb") == "deep", "... with fopen");
        check(read(dir + "/none.bin") == "-", "a name that is not there");
        check(read(dir + "/none.bin") == "-", "... again, by the table");
        check(read(dir + "/BALANCE.bin") == "balance", "another letter case");
        check(read(dir + "/Balance.bin") == "balance", "the exact name, the folder listed");
        check(read_f(upper(dir) + "/B/C.BIN", "r") == "deep", "every folder in another letter case");
        check(read(data + "/Folders/data/../OTHER.bin") == "other", "a name with ..");
        check(read(data + "//Folders/./other.bin") == "other", "a name with . and an empty part");
        check(read(data + "/Folders/other.bin/") == "-", "a file is not a folder");

        check(read(data + "/New/x.txt") == "one", "a folder the table does not have: read by its name");
        const int fd = darwin_open((data + "/New/z.txt").c_str(), 0x0201, 0644);  // O_CREAT | O_WRONLY on Darwin
        check(fd >= 0 && ::write(fd, "three", 5) == 5, "the game writes a file there");
        if (fd >= 0) ::close(fd);
        check(read(data + "/New/z.txt") == "three", "... and reads it at once");
        check(read(data + "/New/Z.TXT") == "three", "... by another letter case too");
        check(::unlink((data + "/New/y.txt").c_str()) == 0 && read(data + "/New/q.txt") == "-", "a missing one in that folder");

        check(read(data + "/Links/out/f.txt") == "outside", "through a link");
        if (::chdir(data.c_str()) == 0) {
            check(read("Links/out/f.txt") == "outside", "a name from the working folder");
            check(read("Rel/file.bin") == "rel", "... in a folder nothing has listed");
            check(read("rel/FILE.bin") == "rel", "... in another letter case");
        }
    }

    const std::string tail = "/Library/Application Support/HelloGames/NMS/SETTINGS/TkGraphicsSettings.mxml";
    const std::string rebuilt = data + upper(home + tail);  // what the game writes to
    const std::string written = nms + "/SETTINGS/TKGRAPHICSSETTINGS.MXML";

    check_path(rebuilt, written, "a rebuilt path inside the bundle goes to the home folder");
    check_path(home + tail, home + tail, "a plain home path stays as it is");

    put(remap_darwin_path(rebuilt.c_str()), "low");
    check(text_of(written) == "low", "a file written to the rebuilt path is in the home folder");
    check(!fs::exists(rebuilt), "... and not in the bundle");
    check_path(home + tail, written, "the game's own spelling finds it");
    check_path(upper(home) + "/Library", home + "/Library", "a home path in another letter case");
    check_path(upper(home + tail).substr(1), written, "a home path without its first '/'");
    check_path(data + upper(home), home, "the home folder itself");

    // 0.5.22 and before: the player's last settings are in the bundle.
    const std::string old_tail = "/Library/Application Support/HelloGames/NMS/SETTINGS/TkGameSettings.mxml";
    const std::string old_file = data + upper(home + old_tail);
    const std::string taken = nms + "/SETTINGS/TKGAMESETTINGS.MXML";
    put(old_file, "mine");
    check_path(old_file, taken, "an old file's path goes to the home folder too");
    check(text_of(taken) == "mine", "... with what was in it");
    check(!fs::exists(old_file) && text_of(old_file + ".moved") == "mine", "... its old copy is kept under another name");
    ::unlink(taken.c_str());
    remap_darwin_path(old_file.c_str());
    check(!fs::exists(taken), "a file the game removed does not come back");

    put(rebuilt, "old");  // both there: the one at home is the newer one
    remap_darwin_path(rebuilt.c_str());
    check(text_of(written) == "low", "a file that is at home already is not replaced");

    check_path(data + "/PCBANKS/A.PAK", data + "/PCBANKS/a.pak", "the bundle's own files are found as before");
    check_path(data + upper(home) + "X/file", data + upper(home) + "X/file", "a name that only begins like it stays");
    check_path(root + "/other" + home + "/x", root + "/other" + home + "/x", "a copy of the path outside the bundle stays");
    // A missing name in a folder that has not changed for a while is answered from its names.
    const std::string store = home + "/Library/Store";
    put(store + "/Base.db", "base");
    timespec long_ago[2] = {{1000000, 0}, {1000000, 0}};
    ::utimensat(AT_FDCWD, store.c_str(), long_ago, 0);
    for (int i = 0; i < 3; ++i) {
        check_path(store + "/Base.db-journal", store + "/Base.db-journal", "a missing name stays as it is");
        check_path(store + "/BASE.DB", store + "/Base.db", "another letter case beside it is found");
    }
    put(store + "/Base.db-Journal", "new");
    check_path(store + "/base.db-journal", store + "/Base.db-Journal", "a file made since is found in any letter case");
    ::unlink((store + "/Base.db-Journal").c_str());
    check_path(store + "/base.db-journal", store + "/base.db-journal", "... and not when it is gone");
    check_path("/Users/someone/Library", home + "/Library", "/Users/<name>");
    check_path("~/Library", home + "/Library", "~");

    // Steam's folder of the Workshop, as a game works it out from its own folder.
    const std::string shop = root + "/steam/workshop";
    put(shop + "/content/12/34/Mod.bin", "mod");
    machlator::darwin::add_moved_folder(root + "/workshop", shop);
    check_path(root + "/workshop/content/12/34/Mod.bin", shop + "/content/12/34/Mod.bin", "a file of a folder that is elsewhere");
    check_path(root + "/Games/A Game/../../workshop/content/12", shop + "/content/12", "... with .. in its path");
    check_path(root + "/workshop", shop, "... the folder itself");
    check_path(root + "/workshops/x", root + "/workshops/x", "a name that only begins like it stays");
    check_path(root + "/Games/../other/x", root + "/Games/../other/x", "another path with .. stays as it is");

    // Steam's folder for the player's files, put behind the game's own folder by a game that did not know its beginning.
    const std::string steam = root + "/files/steam/home/Steam";
    const std::string save = steam + "/userdata/1/2/local";
    put(save + "/Saved.bin", "save");
    check_path(root + "/Games/Data" + save + "/Saved.bin", root + "/Games/Data" + save + "/Saved.bin", "a path in another one, nothing told yet");
    machlator::darwin::add_told_folder(steam);
    check_path(root + "/Games/Data" + save + "/Saved.bin", save + "/Saved.bin", "Steam's folder inside a path of the game's");
    check_path(data + save + "/saved.bin", save + "/Saved.bin", "... inside the bundle, in another letter case");
    check_path(root + "/Games/Data" + save + "/savegame", save + "/savegame", "... a folder that is not there yet");
    check_path(root + "/Games/Data" + steam, steam, "... the folder itself");
    check_path(save + "/Saved.bin", save + "/Saved.bin", "its own path stays as it is");
    check_path(root + "/Games/Data" + steam + "s/x", root + "/Games/Data" + steam + "s/x", "a name that only begins like it stays");

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
