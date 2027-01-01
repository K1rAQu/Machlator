// The program's own memory through Mach calls: a place that cannot be read or written is an answer, not a fault.
#include "bench.h"

typedef unsigned long long U64;
extern unsigned mach_task_self_;
int mach_vm_read_overwrite(unsigned, U64, U64, U64, U64*);
int vm_read_overwrite(unsigned, U64, U64, U64, U64*);
int mach_vm_write(unsigned, U64, U64, unsigned);
void* mmap(void*, unsigned long, int, int, int, long long);
int mprotect(void*, unsigned long, int);

enum { kPage = 16384, kPrivateAnon = 0x1002 };

int main(void)
{
    char* m = mmap(0, 3 * kPage, 3, kPrivateAnon, -1, 0);
    for (int i = 0; i < 2 * kPage; ++i) m[i] = (char)(i * 7);
    check(mprotect(m + 2 * kPage, kPage, 0) == 0, "mprotect");
    static char to[2 * kPage];
    U64 got = 1;
    check(mach_vm_read_overwrite(mach_task_self_, (U64)m, 2 * kPage, (U64)to, &got) == 0 && got == 2 * kPage &&
              memcmp(to, m, 2 * kPage) == 0, "two pages");
    U64 word = 0;
    got = 1;
    check(vm_read_overwrite(mach_task_self_, (U64)m + 8, 8, (U64)&word, &got) == 0 && got == 8 && word == *(U64*)(m + 8), "a word");
    word = 5, got = 1;
    check(vm_read_overwrite(mach_task_self_, (U64)m + 2 * kPage, 8, (U64)&word, &got) != 0 && got == 0 && word == 5,
          "a page that cannot be read");
    check(vm_read_overwrite(mach_task_self_, 0, 8, (U64)&word, &got) != 0, "no address");
    check(vm_read_overwrite(mach_task_self_, (U64)m + 2 * kPage - 8, 16, (U64)to, &got) != 0, "over the edge");
    word = 0x1122334455667788ull;
    check(mach_vm_write(mach_task_self_, (U64)m + 16, (U64)&word, 8) == 0 && *(U64*)(m + 16) == word, "a write");
    check(mach_vm_write(mach_task_self_, (U64)m + 2 * kPage, (U64)&word, 8) != 0, "a write to a page that takes none");
    return finish();
}
