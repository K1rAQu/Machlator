// The border between the runtime and an Intel (x86-64) program.
//
// An Intel program is loaded by the same loader as an arm64 one and calls the same functions of the runtime, at their
// own addresses; its code is translated by libocerz.so (third_party/aarchx, a library of its own, opened only for such a
// program). What the translator cannot see is how a function takes its arguments, so
//  - what is given to a program (a symbol's address, a method) is written as host_fn(f): the same address, with the
//    signature of f noted down;
//  - what a program gave the runtime to call (a callback, a block's function) is written as callable(f): an arm64
//    address with the same meaning.
// Nothing here does anything for an arm64 program: both give back what they were given. On another processor than arm64
// (parts of the runtime in the tests on a PC) there is no translator, and no_guest.hpp says so without a library.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <tuple>
#include <type_traits>

#include "x86_sig.hpp"

namespace machlator::x86 {

// kIntel32: a 32-bit Intel program (guest32.cpp). It has a loader of its own and everything it hands over is made callable
// on its side of the border, so for the runtime it is an arm64 program; only the signatures are noted down for it.
enum class Guest : int { kUnknown = 0, kArm64 = 1, kIntel = 2, kIntel32 = 3 };
#if defined(__aarch64__)
extern std::atomic<Guest> g_guest;
#else
inline std::atomic<Guest> g_guest{Guest::kArm64};
#endif

// Whether the program is an Intel one. Known before the first image is loaded and the first symbol registered.
inline bool active() { return g_guest.load(std::memory_order_relaxed) == Guest::kIntel; }
// The same of either size: whether the signatures of what the program is given are wanted.
inline bool intel()
{
    const Guest guest = g_guest.load(std::memory_order_relaxed);
    return guest == Guest::kIntel || guest == Guest::kIntel32;
}

// how the arguments past the named ones are told apart (OCERZ_VA_* of ocerz/mlr.h)
enum class Varargs : int { kWords = 0, kPrintf = 1, kScanf = 2, kWidePrintf = 3, kObjectFormat = 4, kNilEnded = 5, kJavaSignature = 6 };

// How a function that nobody described takes and answers: every integer and floating point register as it is.
inline constexpr const char* kAnyNotation = "a(LLLLLLLLLLLLLLdddddddd)";

namespace detail {
constexpr int kNotVariadic = -1;
// what a variadic function's last named argument says about the rest: Varargs in the low byte, the format's number above
template <typename... A> constexpr int variadic_kind()
{
    if constexpr (sizeof...(A) == 0) {
        return static_cast<int>(Varargs::kWords);
    } else {
        using Last = std::remove_cv_t<std::tuple_element_t<sizeof...(A) - 1, std::tuple<A...>>>;
        constexpr int at = static_cast<int>(sizeof...(A) - 1) << 8;
        if constexpr (std::is_same_v<Last, const char*>) return static_cast<int>(Varargs::kPrintf) | at;
        else if constexpr (std::is_same_v<Last, const wchar_t*>) return static_cast<int>(Varargs::kWidePrintf) | at;
        else if constexpr (std::is_same_v<Last, void*> || std::is_same_v<Last, const void*>)
            return static_cast<int>(Varargs::kObjectFormat) | at;
        else return static_cast<int>(Varargs::kWords);
    }
}
// Where a pointer argument leads to something of eight bytes that has four in a 32-bit program: four bits for each argument.
// Of use to guest32.cpp alone; a 64-bit program's pointers need no conversion.
enum PointerKind : std::uint64_t {
    kPlainPointer = 0, kPointerOut = 1, kPointersIn = 2, kLongOut = 3, kUnsignedLongOut = 4, kLongsIn = 5, kDoubleOut = 6, kDoublesIn = 7,
    // a structure: CFRange and NSRange, CGPoint and CGSize, CGRect, CGAffineTransform
    kTwoLongsOut = 8, kTwoUnsignedLongsOut = 9, kTwoDoublesOut = 10, kFourDoublesOut = 11, kSixDoublesOut = 12, kSixDoublesIn = 13
};
// Becomes a T and nothing else: which values a structure is made of, one in an inner structure or an array like any other.
template <typename T> struct Exactly {
    template <typename V> requires std::is_same_v<V, T> constexpr operator V() const noexcept;
};
template <typename V, typename T, std::size_t... I> constexpr bool is_made_of(std::index_sequence<I...>)
{
    return requires { V{(static_cast<void>(I), Exactly<T>{})...}; };
}
template <typename V, typename T, std::size_t N>
constexpr bool made_of = sizeof(V) == N * sizeof(T) && is_made_of<V, T>(std::make_index_sequence<N>{});
template <typename V> constexpr std::uint64_t structure_kind(bool in)
{
    if constexpr (!requires { sizeof(V); }) {
        return kPlainPointer;  // only declared
    } else if constexpr (!std::is_aggregate_v<V> || std::is_union_v<V>) {
        return kPlainPointer;
    } else {
        if constexpr (made_of<V, long, 2>) return in ? kLongsIn : kTwoLongsOut;
        else if constexpr (made_of<V, unsigned long, 2>) return in ? kLongsIn : kTwoUnsignedLongsOut;
        else if constexpr (made_of<V, double, 2>) return in ? kDoublesIn : kTwoDoublesOut;
        else if constexpr (made_of<V, double, 4>) return in ? kDoublesIn : kFourDoublesOut;
        else if constexpr (made_of<V, double, 6>) return in ? kSixDoublesIn : kSixDoublesOut;
        else return kPlainPointer;
    }
}
template <typename T> constexpr std::uint64_t pointer_kind()
{
    if constexpr (!std::is_pointer_v<T>) {
        return kPlainPointer;
    } else {
        using To = std::remove_pointer_t<T>;
        using V = std::remove_cv_t<To>;
        constexpr bool in = std::is_const_v<To>;
        if constexpr (std::is_pointer_v<V>) return in ? kPointersIn : kPointerOut;
        else if constexpr (std::is_same_v<V, long>) return in ? kLongsIn : kLongOut;
        else if constexpr (std::is_same_v<V, unsigned long>) return in ? kLongsIn : kUnsignedLongOut;
        else if constexpr (std::is_same_v<V, double>) return in ? kDoublesIn : kDoubleOut;
        else if constexpr (std::is_class_v<V>) return structure_kind<V>(in);
        else return kPlainPointer;
    }
}
template <typename... A> constexpr std::uint64_t pointer_kinds()
{
    std::uint64_t all = 0;
    unsigned at = 0;
    ((all |= at < 64 ? pointer_kind<std::remove_cv_t<A>>() << at : 0, at += 4), ...);
    return all;
}
void note(const void* fn, const char* notation, int variadic, std::uint64_t pointers);
std::uint64_t pointers_of(const void* fn);
const void* guest_callable(const void* fn, const char* notation);
inline void noted(const void* fn, const char* notation, int variadic = kNotVariadic, std::uint64_t pointers = 0)
{
    // tables made before main() come while the program is still unknown
    if (g_guest.load(std::memory_order_relaxed) != Guest::kArm64) [[unlikely]] note(fn, notation, variadic, pointers);
}
}  // namespace detail

// void() is how a function is declared whose address alone matters (assembly, a C++ library's method): it may take anything.
template <typename R, typename... A>
inline void* host_fn(R (*fn)(A...))
{
    if constexpr (std::is_void_v<R> && sizeof...(A) == 0) detail::noted(reinterpret_cast<const void*>(fn), kAnyNotation);
    else detail::noted(reinterpret_cast<const void*>(fn), notation<R, A...>(), detail::kNotVariadic, detail::pointer_kinds<A...>());
    return reinterpret_cast<void*>(fn);
}
// The arguments after the named ones come as the arm64 Mac passes them: in eight-byte slots on the stack. How many there
// are and of what kind is read from the last named one when it is a format (a C string or an NSString); otherwise they are
// integers, unless varargs() below says more.
template <typename R, typename... A>
inline void* host_fn(R (*fn)(A..., ...))
{
    detail::noted(reinterpret_cast<const void*>(fn), notation<R, A...>(), detail::variadic_kind<A...>());
    return reinterpret_cast<void*>(fn);
}
// data, or a function whose type is not known
template <typename T>
    requires(!std::is_function_v<T>)
inline void* host_fn(T* p) { return const_cast<void*>(static_cast<const volatile void*>(p)); }
inline void* host_fn(std::nullptr_t) { return nullptr; }
inline void* host_fn(std::uintptr_t p) { return reinterpret_cast<void*>(p); }

// The same function by the signature given, for one written in assembly or registered as an address.
template <typename F>
inline void* host_fn_as(const void* fn)
{
    []<typename R, typename... A>(const void* f, R (*)(A...)) {
        detail::noted(f, notation<R, A...>(), detail::kNotVariadic, detail::pointer_kinds<A...>());
    }(fn, static_cast<std::add_pointer_t<std::remove_pointer_t<F>>>(nullptr));
    return const_cast<void*>(fn);
}
// The same, with the signature as text.
inline void* host_fn_noted(const void* fn, const char* notation)
{
    detail::noted(fn, notation);
    return const_cast<void*>(fn);
}
// A function whose C++ type here is made up (declared for its address only).
inline void* host_fn_any(const void* fn)
{
    detail::noted(fn, kAnyNotation);
    return const_cast<void*>(fn);
}
// A variadic function: R(named...), the argument that holds the format, and whether it takes a va_list instead of `...`.
void varargs(const void* fn, const char* named, Varargs how, int format, bool list = false);
template <typename F>
inline void* host_varargs(const void* fn, Varargs how, int format, bool list = false)
{
    []<typename R, typename... A>(const void* f, Varargs h, int at, bool l, R (*)(A...)) {
        if (g_guest.load(std::memory_order_relaxed) != Guest::kArm64) [[unlikely]] varargs(f, notation<R, A...>(), h, at, l);
    }(fn, how, format, list, static_cast<std::add_pointer_t<std::remove_pointer_t<F>>>(nullptr));
    return const_cast<void*>(fn);
}

// One of the virtual functions of an object of the runtime's that the program calls through the object's table: needed only
// where the result is made at an address the caller gives (a string), the rest works by the signature for everything.
template <typename Object, typename R, typename C, typename... A>
inline void note_virtual(const Object* object, R (C::*method)(A...) const)
{
    struct { std::uintptr_t offset; std::ptrdiff_t adjust; } raw;  // the C++ ABI of arm64: an odd adjustment is a virtual one
    static_assert(sizeof method == sizeof raw);
    __builtin_memcpy(&raw, &method, sizeof raw);
    if (!(raw.adjust & 1)) return;
    const char* const table = *reinterpret_cast<const char* const*>(static_cast<const C*>(object));
    detail::noted(*reinterpret_cast<const void* const*>(table + raw.offset), notation<R, const C*, A...>());
}

// The program's own function behind an address callable() made, or the address itself.
void* program_fn(void* fn);
// A function of the program, as something the runtime can call.
template <typename R, typename... A>
inline auto callable(R (*fn)(A...)) -> R (*)(A...)
{
    if (!active()) [[likely]] return fn;
    return reinterpret_cast<R (*)(A...)>(
        const_cast<void*>(detail::guest_callable(reinterpret_cast<const void*>(fn), notation<R, A...>())));
}
// For a 32-bit program, data the runtime writes into its memory or reads there itself: the four bytes that stand for a host
// address, and the address four bytes stand for. What functions take and answer is converted on the way (guest32.cpp).
#if defined(__aarch64__)
std::uint32_t address32(const void* host);
void* address64(std::uint32_t guest);
#else
inline std::uint32_t address32(const void*) { return 0; }
inline void* address64(std::uint32_t) { return nullptr; }
#endif
// what set_terminate and its like answer: a handler the program gave before, as it gave it
template <typename R, typename... A>
inline auto program_handler(R (*fn)(A...)) -> R (*)(A...)
{
    return reinterpret_cast<R (*)(A...)>(program_fn(reinterpret_cast<void*>(fn)));
}
// a method of the program by its type encoding ("v24@0:8@16"); an arm64 address comes back as it is
void* callable_method(void* imp, const char* types);

// the runtime's method tables changed: what the translated sends remember is void
void methods_changed();

// ---- starting (game_runner.cpp) ------------------------------------------------------------------------------------

// The folder where translated code is kept for the game's next start (runtime/third_party/aarchx/src/mlr_store.c), before
// begin(). MACHLATOR_X86_STORE=0: nothing is kept.
void set_store_dir(const std::string& dir);
// Whether the file is a program for 32-bit Intel processors and for no other the runtime knows.
bool is_program32(const std::string& path);
// Says what the program is. For an Intel one the translator is loaded; false when it is not in this build.
bool begin(Guest guest);

}  // namespace machlator::x86

namespace machlator::loader { class DyldRuntime; class SymbolResolver; }
namespace machlator::x86 {

// After every symbol is registered: the functions only an Intel program asks for, and the ones that need its registers.
void register_intel_symbols(loader::SymbolResolver& resolver);
// The folder with libraries of the system that only Intel programs have (GNU's C++ library, tools/build_gnu_cxx.py), and
// those of them that are there handed to the loader. The folder before the game starts; "" = none.
void set_library_dir(const std::string& dir);
void add_libraries(loader::DyldRuntime& dyld);
// The same for 32-bit programs, whose own loader looks there: GNU's and LLVM's C++ libraries (tools/guest32_cxx.py).
void set_library_dir32(const std::string& dir);

// code of the program: the pages [lo, hi) with the rights it asked for (PROT_*); never executable for the processor
void set_code(std::uintptr_t lo, std::uintptr_t hi, int prot);
inline void code_gone(std::uintptr_t lo, std::uintptr_t hi) { set_code(lo, hi, 0); }
// A file of the program is mapped at [lo, hi), its header at `header`: what is translated of it is kept for the next run.
void add_image(std::uintptr_t lo, std::uintptr_t hi, std::uintptr_t header);
void image_gone(std::uintptr_t lo, std::uintptr_t hi);
// Before the process ends: what is not in storage yet is written (it is by itself, two seconds after it was made).
void save_translations();
bool is_program_code(std::uintptr_t at);
// What the program may do with the page at `at` (PROT_*), where the kernel says `host`. The two differ for its code: that is
// never executable for the processor, and no longer writable once it has been translated. A program that asks what a page
// allows and sets it again (Harmony, before it changes a method) must hear its own answer. lo, hi: bounds around `at`,
// narrowed to the pages with the same rights as far as the program's code goes; may be null.
int program_rights(std::uintptr_t at, int host, std::uintptr_t* lo, std::uintptr_t* hi);

// SIGSEGV and SIGBUS: true when the thread may go on
bool fault(int sig, void* siginfo, void* ucontext);
// The program's registers, in the processor's numbering (rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8 .. r15).
struct Registers {
    std::uint64_t gpr[16], rip, rflags;
    std::uint32_t mxcsr;
    std::uint16_t fcw, fsw;
    unsigned char xmm[16][16];
};
// What the program does with a fault of its own code: whether it has a handler for the signal (Linux's number), and the
// call of it, which may change the registers it goes on with. It runs outside the signal handler, on the program's stack.
void set_fault_handler(bool (*has)(int sig), bool (*handle)(int sig, std::uint64_t addr, int code, std::uint32_t err, Registers& r));
// handler(a, b, c) of the program, called in a signal handler of this thread
void call_in_signal(void* ucontext, void* handler, std::uint64_t a, std::uint64_t b, std::uint64_t c, bool on_own_stack);
// its stack for them: {address, size}, zeros for none; now and old may be null. True when the thread runs on it.
bool signal_stack(const std::uint64_t* now, std::uint64_t old[2]);
// The next call into the program begins on that stack: a fault's handler with SA_ONSTACK. False: none was given, or the
// thread is on it already.
bool to_signal_stack();
// the thread left the program's code by a longjmp of the runtime's
void left_by_jump();
// In a function the program called: its registers at the call. False when this thread runs none of it.
bool caller_registers(Registers& r);
// what the program was doing in this context; false when the thread runs none of it
bool program_state(void* ucontext, std::uint64_t* rip, std::uint64_t gpr[16]);
// The same, and which of the two it is: 1 in its own code, 2 in a function it called (rip: where that one returns to), 0.
int program_place(void* ucontext, std::uint64_t* rip, std::uint64_t gpr[16]);
// Of a 32-bit program: its registers in the processor's numbering, and where its functions are, the innermost first, as
// addresses of the program; how many, 0 when this thread runs none of it. The other one says such an address in words.
int program_calls32(void* ucontext, std::uint32_t gpr[8], std::uint32_t* eip, int max);
void program_name32(std::uint32_t at, char* out, std::size_t n);
// How many of the n bytes at `from`, an address of an Intel program of either width, could be copied to `to`.
std::size_t read_program_memory(void* to, std::uint64_t from, std::size_t n);
// What the OpenGL buffers a 32-bit program has mapped for writing have cost, in all: how many mappings, their bytes, the bytes
// that went to the driver, faults at pages written for the first time, ns of copying. False: no 32-bit program.
bool buffer_copies32(std::uint64_t out[5]);
// The processor an Intel program runs on, as its own cpuid instruction describes it: eax, ebx, ecx, edx. False: no such program.
bool processor(std::uint32_t leaf, std::uint32_t out[4]);
// For reports of either width, safe in a signal handler: the instruction the interpreter was at on this thread; the initializer
// of a 32-bit program that runs now; and the bytes of the program's code around an address ("0x1000: 554889e5 >8b00"), by which a
// log says what the program was doing without its file.
bool program_instruction(std::uint64_t* at);
bool program_initializer32(char* out, std::size_t n);
bool program_code(std::uint64_t at, unsigned before, unsigned after, char* out, std::size_t n);
void translated_code(std::uintptr_t* lo, std::uintptr_t* hi);
// In a signal handler that stops the thread or runs one of the program's: true when the thread holds a lock of the
// translator, which whoever sent the signal may need. The handler returns then, and the signal comes again.
bool not_now(int sig, const void* siginfo);
// the program's stack of a thread
bool program_stack(unsigned long pthread, std::uintptr_t* lo, std::uintptr_t* hi);
// This thread's is the memory the program has brought for it (pthread_attr_setstack), before it runs any of its code.
void use_stack(std::uintptr_t lo, std::size_t size);

// For a fork whose child's part runs first in this thread (darwin/fork_in_place.hpp puts the runtime's stack back when it
// has ended): the program's registers and the part of its stack in use are kept, and put back before the parent's part.
void keep_for_parent();
void back_to_parent();

// Runs the program: main(argc, argv, envp, apple), or the start routine of an old one, which reads them off the stack.
int run_main(std::uintptr_t entry, bool start_routine, int argc, char** argv, char** envp, char** apple);
// Runs a 32-bit program from its file, after begin(Guest::kIntel32) and every symbol's registration. Most end the process.
// kNotStarted32: it could not be started, the log says why.
inline constexpr int kNotStarted32 = -32;  // OCERZ_M32_NOT_STARTED
int run_program32(loader::SymbolResolver& resolver, const std::string& path, int argc, char** argv, char** envp);
// For a game's profile or an engine's module: `ready` is called on the thread that runs the 32-bit program when that is in place and none of its code has
// run. From then on it may ask where the program's own function or variable of a name lies (leading underscore included; null: none,
// or a stripped program), and there alone make a constant text of the program empty (the answer: how many there were).
void when_loaded32(void (*ready)());
void* program_symbol32(const char* name);
int blank_text32(const char* text);
// There alone too: the functions of the program whose names begin so are the ones its threads hand work to each other with. They keep
// the order of their loads and stores when the player has given it up for the rest (MACHLATOR_X86_ORDER=1). How many there were.
int keep_order32(const char* prefix);

}  // namespace machlator::x86

#if !defined(__aarch64__)
#include "no_guest.hpp"
#endif
