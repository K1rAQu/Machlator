// A 32-bit program that ends by a fault: in a function of its own that the runtime called, or, with an argument, in a function
// of the runtime. run_32bit_test.py reads what the report says of the places.
#include "mac32.h"

void qsort(void*, size_t, size_t, int (*)(const void*, const void*));
size_t strlen(const char*);

__attribute__((noinline)) static int look(const int* p) { return *p + 1; }
__attribute__((noinline)) static int compare(const void* a, const void* b) { return look((const int*)0x7000020) - *(const int*)a + (b != 0); }
__attribute__((noinline)) static int measure(const char* text) { return (int)strlen(text) + 1; }

__attribute__((noinline)) int main(int argc, char** argv)
{
    int v[4] = {3, 1, 2, 0};
    if (argc > 1) return measure((const char*)0x7000030) + argc;
    qsort(v, 4, 4, compare);
    return 0;
}
