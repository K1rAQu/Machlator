#pragma once

#include <cstdint>
#include <string>

#include "../loader/symbol_resolver.hpp"

namespace machlator::darwin {

// libSystem calls that macOS arm64 games beyond Cyberpunk 2077 import, each with the macOS behaviour (Control, 0.1.67
// log 174258; who imports what: docs/control_unresolved_imports.txt). Registered by register_darwin_compat_shims after
// its own set, so these replace the fallbacks there of the same name:
//   named semaphores over a futex; Mach thread suspend / resume / get_state / info by a signal that parks the thread
//   and keeps its registers; get/make/setcontext with the Darwin ucontext layout (libplatform's arm64 code);
//   pthread *_np queries; mach_vm_remap, host_page_size, mlock; POSIX calls whose structures or constants differ
//   (utimes, futimens, setitimer, termios, getifaddrs with sa_len, sendmsg / recvmsg control messages, uname, confstr,
//   struct passwd); regex; clonefile / copyfile; exec / posix_spawn as the errors macOS gives for a program that cannot
//   run; ncurses' terminal set-up and curl_global_init.
void register_libsystem_ext(loader::SymbolResolver& resolver);

// The user's language and region as macOS names them, from the phone's locale (MACHLATOR_LOCALE, a BCP 47 tag the
// launcher sets; "en-US" without it): CFLocale / NSLocale answer from it.
struct SystemLocale {
    std::string language;    // "ru"
    std::string country;     // "RU"
    std::string identifier;  // "ru_RU"
    std::string tag;         // "ru-RU" (preferredLanguages)
    std::string currency;    // "RUB"
    std::string currency_symbol;
    std::string decimal_separator;
    std::string grouping_separator;
    bool metric = true;
};
const SystemLocale& system_locale();

// Mach thread suspension, for tests: suspend `tid` (a kernel thread id, which is this runtime's Mach thread port),
// read its ARM_THREAD_STATE64 (68 words) and resume it. KERN_SUCCESS (0) or a Mach error.
int mach_thread_suspend(uint32_t tid);
int mach_thread_resume(uint32_t tid);
int mach_thread_get_state(uint32_t tid, int flavor, uint32_t* state, uint32_t* count);
// thread_set_state (ARM_THREAD_STATE64, ARM_UNIFIED_THREAD_STATE, ARM_NEON_STATE64): a suspended thread takes the state
// when resumed. thread_abort(_safely): a blocking system call of the thread returns EINTR (after the resume if the
// thread is suspended).
int mach_thread_set_state(uint32_t tid, int flavor, const uint32_t* state, uint32_t count);
int mach_thread_abort(uint32_t tid, bool safely);

// The calling thread runs the game on a stack of the runtime's own (the runner's 64 MiB stack for main()): from now
// on pthread_get_stackaddr_np / pthread_get_stacksize_np answer that stack for this thread, not the one the thread
// was created with. A garbage collector that scans "from the stack pointer up to the stack's top" (IL2CPP's Boehm GC
// takes GC_stackbottom from pthread_get_stackaddr_np) would otherwise walk from the game stack into unrelated memory.
// lo = nullptr clears it.
void set_thread_stack_override(void* lo, size_t size);

}  // namespace machlator::darwin

// Darwin ucontext functions (arm64 assembly and their C parts), exported for tests. The game's makecontext is
// variadic with Darwin's convention (every variadic argument on the stack); mlr_makecontext_args is its body with the
// arguments in an array, callable from host code.
extern "C" int mlr_darwin_getcontext(void* ucp);
extern "C" int mlr_darwin_setcontext(const void* ucp);
extern "C" void mlr_makecontext_args(void* ucp, void (*func)(), int argc, const uint64_t* args);
