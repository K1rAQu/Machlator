// runtime/darwin/working_folder.hpp: the working folder's path when the kernel says for a moment that there is none.
#include <cstdio>
#include <string>

#include "../../runtime/darwin/working_folder.hpp"

using namespace machlator::darwin;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    if (!ok) ++g_failed, std::printf("FAIL %s\n", what);
}

static int g_asked = 0, g_error = ENOENT;
static char* never(char*, size_t) {
    ++g_asked;
    errno = g_error;
    return nullptr;
}

int main() {
    using working_folder_impl::ask;
    using working_folder_impl::name_of;
    check(name_of("/storage/emulated/0/Games/a b/data (deleted)") == "/storage/emulated/0/Games/a b/data", "the word behind the name");
    check(name_of("/a/b") == "/a/b" && name_of("/a (deleted)/b") == "/a (deleted)/b" && name_of("") == "", "only there");

    char top[] = "/tmp/mlr_folder_XXXXXX", out[4096], real[4096];
    check(mkdtemp(top) && chdir(top) == 0 && getcwd(real, sizeof real), "a folder");
    check(working_folder(out, sizeof out) == out && std::string(out) == real, "as getcwd says");
    char* const made = working_folder(nullptr, 0);
    check(made && std::string(made) == real, "into memory of its own");
    std::free(made);

    std::memset(out, 1, sizeof out);
    check(ask(out, sizeof out, never) == out && std::string(out) == real && g_asked == 1, "the kernel does not know: the path all the same");
    char* const other = ask(nullptr, 0, never);
    check(other && std::string(other) == real, "the same into memory of its own");
    std::free(other);
    check(!ask(out, 4, never) && errno == ERANGE, "too little room");
    check(!ask(nullptr, 4, never) && errno == ERANGE, "too little room asked for");
    g_error = EACCES, g_asked = 0;
    check(!ask(out, sizeof out, never) && errno == EACCES && g_asked == 1, "another error is the answer");

    g_error = ENOENT, g_asked = 0;
    check(rmdir(top) == 0 && !working_folder(out, sizeof out) && errno == ENOENT, "a folder that is gone is gone");
    check(!ask(out, sizeof out, never) && errno == ENOENT && g_asked == 4, "asked a few times");
    check(mkdir(top, 0700) == 0 && !working_folder(out, sizeof out) && errno == ENOENT, "also with a new one in its place");
    check(chdir("/") == 0 && rmdir(top) == 0 && working_folder(out, sizeof out) && std::string(out) == "/", "the root");

    std::printf(g_failed ? "working_folder: %d FAILED\n" : "working_folder: OK\n", g_failed);
    return g_failed != 0;
}
