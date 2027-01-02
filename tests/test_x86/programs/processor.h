// The processor as the system describes it to an Intel program, for the programs of both widths (calls.c, programs32/system.c),
// which declare sysctlbyname and check before they take this in.
#pragma once
char* strcat(char*, const char*);
char* strstr(const char*, const char*);
int sysctl(int*, unsigned, void*, size_t*, void*, size_t);
int sysctlnametomib(const char*, int*, size_t*);
static void cpuid(uint32_t leaf, uint32_t* r)
{
    __asm__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

// The system's words about the processor beside the instruction's own: each name, and where cpuid has it.
static void processor(void)
{
    static const struct { const char* name; uint32_t leaf; int reg, bit; } k[] = {
        {"floatingpoint", 1, 3, 0}, {"mmx", 1, 3, 23}, {"sse", 1, 3, 25}, {"sse2", 1, 3, 26}, {"sse3", 1, 2, 0},
        {"supplementalsse3", 1, 2, 9}, {"sse4_1", 1, 2, 19}, {"sse4_2", 1, 2, 20}, {"fma", 1, 2, 12}, {"aes", 1, 2, 25},
        {"avx1_0", 1, 2, 28}, {"rdrand", 1, 2, 30}, {"avx2_0", 7, 1, 5}, {"bmi1", 7, 1, 3}, {"bmi2", 7, 1, 8},
        {"avx512f", 7, 1, 16}, {"x86_64", 0x80000001u, 3, 29},
    };
    uint32_t r[4], first[4];
    int alike = 0, there = 0;
    const int count = sizeof k / sizeof *k;
    for (int i = 0; i < count; i++) {
        char name[64] = "hw.optional.";
        strcat(name, k[i].name);
        int has = -1;
        size_t n = sizeof has;
        if (sysctlbyname(name, &has, &n, NULL, 0) != 0 || n != 4) continue;
        cpuid(k[i].leaf, r);
        const int want = r[k[i].reg] >> k[i].bit & 1;
        there += want;
        if (has == want) alike++;
        else printf("     %s: %d, cpuid says %d\n", name, has, want);
    }
    check(alike == count && there >= 8, "hw.optional.*: what cpuid says");
    cpuid(1, first);
    int family = 0, model = 0, vector = 0;
    uint64_t bits = 0;
    size_t n = 4, m = 4, o = 8, p = 4;
    char words[512] = "";
    size_t room = sizeof words;
    check(sysctlbyname("machdep.cpu.family", &family, &n, NULL, 0) == 0 && sysctlbyname("machdep.cpu.model", &model, &m, NULL, 0) == 0 &&
              family == (int)(first[0] >> 8 & 15) && model == (int)((first[0] >> 12 & 0xf0) | (first[0] >> 4 & 15)), "its family and model");
    check(sysctlbyname("machdep.cpu.feature_bits", &bits, &o, NULL, 0) == 0 && bits == ((uint64_t)first[2] << 32 | first[3]), "its bits");
    check(sysctlbyname("machdep.cpu.features", words, &room, NULL, 0) == 0 && strstr(words, "FPU ") == words && strstr(words, " SSE2 ") &&
              strstr(words, " SSE4.2 ") && room == strlen(words) + 1, "and in words");
    check(sysctlbyname("hw.vectorunit", &vector, &p, NULL, 0) == 0 && vector == 1, "it has a vector unit");
    int numbers[4] = {0}, has = -1;
    n = 4, m = 4;
    check(sysctlnametomib("hw.optional.sse4_2", numbers, &n) == 0 && n == 2 && sysctl(numbers, 2, &has, &m, NULL, 0) == 0 && has == 1,
          "a name asked by its numbers");
    n = 4;
    check(sysctlbyname("hw.optional.neon", &vector, &n, NULL, 0) == -1, "and nothing of an ARM processor");
}
