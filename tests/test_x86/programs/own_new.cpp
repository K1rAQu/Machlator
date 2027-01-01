// A program with an operator new of its own, as many games have: what the C++ library's strings grow by comes from there and goes
// back there. The library calls it through a signature: the runner looks for "without a signature" in the log.
#include "bench.h"
extern "C" {
void* malloc(size_t);
void free(void*);
}
static int g_made, g_gone;
__attribute__((noinline)) void* operator new(size_t n)
{
    ++g_made;
    return malloc(n);
}
__attribute__((noinline)) void operator delete(void* p) noexcept
{
    ++g_gone;
    free(p);
}
// std::__1::string, by the names the library exports
struct Text {
#ifdef __x86_64__
    size_t room, size;  // a long one has the lowest bit of the first word
    char* at;
    bool is_long() const { return room & 1; }
#else
    char* at;
    size_t size, room;  // ... the highest of the last
    bool is_long() const { return room >> 63; }
#endif
};
extern "C" {
Text& string_append(Text*, const char*, size_t) __asm__("__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm");
void string_gone(Text*) __asm__("__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev");
}

extern "C" int main(int, char**, char**)
{
    bool same = true;
    for (int i = 0; i < 2000; i++) {
        Text t{};
        string_append(&t, "a text that is too long for the string itself", 45);
        same &= t.is_long() && t.size == 45 && t.at[0] == 'a' && t.at[44] == 'f';
        string_gone(&t);
    }
    check(same, "strings of the C++ library");
    check(g_made >= 2000, "they come from the program's operator new");
    check(g_gone == g_made, "and go back to its operator delete");
    return finish();
}
