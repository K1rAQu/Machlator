// Test of runtime/frameworks/steam_sem_compat.hpp's named semaphores: the calls Valve's CThreadSemaphore makes.
// Plain C++: run_native_helpers_test.py builds it for the phone (arm64) and runs it over adb; it also runs on a Linux PC.
#include <cstdio>
#include <cstdlib>

#include "../../runtime/frameworks/steam_sem_compat.hpp"

static int failures = 0;
static void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

int main() {
    using namespace mlr_sem_compat;
    // CThreadSemaphore(initial 1, max 1): sem_open(name, O_CREAT | O_EXCL (0xc0), 0700, value).
    sem_t* a = named_sem_open("0x7b00001000", 0xc0, 0x1c0, 1L);
    check("created", a != SEM_FAILED && a != nullptr);
    check("first wait gets the one count", sem_trywait(a) == 0);
    check("second wait finds none", sem_trywait(a) != 0 && errno == EAGAIN);
    check("post gives it back", sem_post(a) == 0 && sem_trywait(a) == 0);
    // The same name again, exclusive: EEXIST, then the client opens it without O_CREAT.
    errno = 0;
    sem_t* dup = named_sem_open("0x7b00001000", 0xc0, 0x1c0, 5L);
    check("exclusive create of a name in use: EEXIST", dup == SEM_FAILED && errno == EEXIST);
    sem_t* again = named_sem_open("0x7b00001000", 0);
    check("plain open gives the same semaphore", again == a);
    check("another name is another semaphore", named_sem_open("0x7b00002000", 0xc0, 0x1c0, 3L) != a);
    errno = 0;
    check("open of a name never made: ENOENT", named_sem_open("nothing", 0) == SEM_FAILED && errno == ENOENT);
    // Two handles: the first close keeps it, the second takes it away with its name.
    check("close 1", named_sem_close(a) == 0);
    check("still there", named_sem_open("0x7b00001000", 0) == a && named_sem_close(a) == 0);
    check("close 2", named_sem_close(a) == 0);
    errno = 0;
    check("gone", named_sem_open("0x7b00001000", 0) == SEM_FAILED && errno == ENOENT);
    // A new object at the same address: its own initial value (3 counts, not what was left).
    sem_t* b = named_sem_open("0x7b00001000", 0xc0, 0x1c0, 3L);
    int v = -1;
    check("made anew with its own value", b != SEM_FAILED && sem_getvalue(b, &v) == 0 && v == 3);
    errno = 0;
    check("close of a semaphore not from here: EINVAL", named_sem_close(reinterpret_cast<sem_t*>(&v)) == -1 && errno == EINVAL);
    errno = 0;
    check("no name: EINVAL", named_sem_open(nullptr, 0xc0, 0x1c0, 1L) == SEM_FAILED && errno == EINVAL);
    // A library that is not loaded.
    check("patch of a library that is not loaded: -1", patch_library("libnot_loaded_here.so") == -1);
    std::printf("%s\n", failures ? "sem compat: FAILED" : "sem compat: OK");
    return failures ? 1 : 0;
}
