// What a game's profile does with a 32-bit program before its first line runs (x86::when_loaded32): the bench looks for the variable
// below by its name, and makes one text empty.
#include "mac32.h"
unsigned g_bench_word = 7;
static const char* const volatile g_texts[] = {"before -BENCHTEXT", " -BENCHTEXT", "-BENCHTEXT", "after"};

int main(int argc, char** argv)
{
    check(g_bench_word == 0x600d0001, "the program's variable is found by its name, and one text has been emptied");
    check(*g_texts[1] == 0, "the text is empty");
    check(strcmp(g_texts[0], "before -BENCHTEXT") == 0 && strcmp(g_texts[2], "-BENCHTEXT") == 0 && strcmp(g_texts[3], "after") == 0,
          "the others are as they were");
    return done();
}
