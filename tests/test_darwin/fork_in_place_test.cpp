// Test of runtime/darwin/fork_in_place.hpp: code written for fork() + exec() run through begin / end_child.
// Plain C++ with no runtime behind it: run_native_helpers_test.py builds it for the phone (arm64) and runs it over adb;
// it also builds and runs on a Linux PC (g++ -fno-omit-frame-pointer), which is how it was first run (x86-64).
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../runtime/darwin/fork_in_place.hpp"

using namespace machlator::fork_in_place;

static int failures = 0;
static void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static int g_started = 0;
static char g_program[128];
static int g_exits = 0;

// The shims, as the runtime has them.
[[gnu::noinline]] int shim_fork() { return begin(4242); }
[[gnu::noinline]] int shim_execv(const char* path) {
    if (!in_child()) return -1;
    ++g_started;
    std::snprintf(g_program, sizeof(g_program), "%s", path);
    end_child(true);
}
[[gnu::noinline]] void shim_exit(int) {
    if (in_child()) {
        ++g_exits;
        end_child(false);
    }
}

// What a P/Invoke wrapper looks like to the stack: a frame of its own with buffers in it.
[[gnu::noinline]] int wrapper_fork() {
    volatile char scratch[96];
    std::memset(const_cast<char*>(scratch), 0x11, sizeof(scratch));
    const int r = shim_fork();
    return r + (scratch[5] == 0x11 ? 0 : 1000000);
}
[[gnu::noinline]] int wrapper_execv(const char* path) {
    volatile char marshalled[512];  // larger than wrapper_fork's frame: writes over where that frame was
    std::memset(const_cast<char*>(marshalled), 0xEE, sizeof(marshalled));
    return shim_execv(path) + marshalled[0];
}
[[gnu::noinline]] void deeper_exit(int depth) {
    volatile char fill[300];
    std::memset(const_cast<char*>(fill), 0xDD, sizeof(fill));
    if (depth > 0) deeper_exit(depth - 1);
    else shim_exit(1);
}

// The game's function: fork, exec in the child, go on in the parent.
[[gnu::noinline]] int run_command(const char* program, bool exec_fails) {
    volatile long a = 111, b = 222;
    char name[64];
    std::snprintf(name, sizeof(name), "%s", program);
    const int pid = wrapper_fork();
    if (pid == 0) {
        a = 999;                      // a real child has its own copy of this
        std::memset(name, 'X', 10);
        if (!exec_fails) wrapper_execv(program);
        deeper_exit(3);               // exec failed: the child ends itself, from a few calls down
        return -5;                    // not reached
    }
    if (a != 111 || b != 222) return -2;
    if (std::strcmp(name, program) != 0) return -3;
    return pid;
}

[[gnu::noinline]] int caller(const char* program, bool exec_fails) {
    volatile long guard = 0x5a5a5a5a;
    const int pid = run_command(program, exec_fails);
    return guard == 0x5a5a5a5a ? pid : -4;
}

int main() {
    check("not in a child before any fork", !in_child());
    int pid = caller("/Games/X.app/Contents/MacOS/x", false);
    check("parent gets the child's pid, its frame as it was", pid == 4242);
    check("the child's exec was seen once", g_started == 1 && std::strcmp(g_program, "/Games/X.app/Contents/MacOS/x") == 0);
    check("no child's part after it ended", !in_child());
    pid = caller("/second", false);
    check("a second fork works the same", pid == 4242 && g_started == 2 && std::strcmp(g_program, "/second") == 0);
    pid = caller("/nothing", true);
    check("a child that ends with _exit, from deeper calls: the parent learns that nothing was started",
          pid == kNothingStarted && g_exits == 1 && g_started == 2);
    pid = caller("/after", false);
    check("a fork that starts a program after one that did not", pid == 4242 && g_started == 3);
    // exec / _exit with no fork before them stay what they are.
    check("exec outside a child's part is not taken", shim_execv("/x") == -1 && g_started == 3);
    shim_exit(0);
    check("exit outside a child's part is not taken", g_exits == 1);
    // A child's part that returns from the function that called fork is the program going on.
    {
        const int r = shim_fork();
        (void)r;
    }
    check("fork whose child's part is still open: in_child here", in_child());
    State& s = state();
    s.began_ns -= 2 * kChildPartLimitNs;
    check("...and not once the time limit has passed", !in_child());
    check("a fork can begin again after that", caller("/third", false) == 4242 && g_started == 4);
    std::printf("%s\n", failures ? "fork in place: FAILED" : "fork in place: OK");
    return failures ? 1 : 0;
}
