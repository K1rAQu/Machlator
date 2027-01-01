// How a program with a Vulkan of its own reaches the phone's: by a name it asks for, and by the entry points in its own image,
// over which a jump is written before any of it runs. The functions behind them here are the bench's.
#include "bench.h"
void* bench_vulkan(const char* name);                     // what vkGetDeviceProcAddr would answer
int bench_lead(void* entry, const char* name);            // writes the jump
int bench_lead_missing(void* entry, const char* name);    // the function is not there: called with its name instead

typedef struct { int type; const void* next; unsigned flags; uint64_t size; } BufferInfo;
typedef struct { void* user; void* (*alloc)(void*, size_t, size_t, int); void* rest[4]; } Callbacks;
static int g_called;
static void* own_alloc(void* user, size_t size, size_t align, int scope)
{
    (void)user, (void)align, (void)scope;
    g_called++;
    return malloc(size);
}

// 32 bytes and more each, as MoltenVK's are; never reached
#define ENTRY(name) \
    __attribute__((noinline, used, aligned(64))) int name(void* a, const BufferInfo* b, const Callbacks* c, uint64_t* out) \
    { \
        printf(#name " %p %p %p %p\n", a, (const void*)b, (const void*)c, (void*)out); \
        *out = 77; \
        return 77; \
    }
ENTRY(entry_create)
ENTRY(entry_missing)
static int (*volatile g_create)(void*, const BufferInfo*, const Callbacks*, uint64_t*) = entry_create;
static int (*volatile g_missing)(void*, const BufferInfo*, const Callbacks*, uint64_t*) = entry_missing;

int main(void)
{
    const BufferInfo info = {12, NULL, 0, 4096};
    const Callbacks own = {NULL, own_alloc, {0}};
    uint64_t buffer = 0;
    int (*create)(void*, const BufferInfo*, const Callbacks*, uint64_t*) = bench_vulkan("vkCreateBuffer");
    check(create && create((void*)0x100, &info, &own, &buffer) == 0 && buffer == 0x1100, "a function that takes callbacks: they stay here");
    void (*bias)(void*, float, float, float) = bench_vulkan("vkCmdSetDepthBias");
    float got[4] = {0};
    bias(got, 1.5f, -2.0f, 0.25f);
    check(got[0] == 1.5f && got[1] == -2.0f && got[2] == 0.25f, "floats");
    void (*barrier)(void*, unsigned, unsigned, unsigned, unsigned, const void*, unsigned, const void*, unsigned, const void*) =
        bench_vulkan("vkCmdPipelineBarrier");
    uint64_t sum[9] = {0};
    barrier(sum, 1, 2, 3, 4, (void*)5, 6, (void*)7, 8, (void*)9);
    int ok = 1;
    for (int i = 0; i < 9; i++) ok &= sum[i] == (uint64_t)i + 1;
    check(ok, "ten arguments, the last on the stack");
    void (*indexed)(void*, unsigned, unsigned, unsigned, int, unsigned) = bench_vulkan("vkCmdDrawIndexed");
    int64_t draw[5] = {0};
    indexed(draw, 36, 2, 3, -4, 5);
    check(draw[0] == 36 && draw[3] == -4 && draw[4] == 5, "a negative vertex offset");
    void (*unknown)(void*, unsigned, float, const void*) = bench_vulkan("vkCmdNewThingXYZ");
    double seen[3] = {0};
    unknown(seen, 7, 0.5f, seen);
    check(seen[0] == 7 && seen[1] == 0.5 && seen[2] == 1, "a function nobody described");
    check(!bench_vulkan("vkCreateNewThingXYZ"), "but not one that may take callbacks");

    check(bench_lead((void*)entry_create, "vkCreateBuffer"), "the jump is written");
    buffer = 0;
    check(g_create((void*)0x200, &info, &own, &buffer) == 0 && buffer == 0x1200, "the program's own entry point leads to the other function");
    check(bench_lead_missing((void*)entry_missing, "vkNotHere"), "the other is written");
    check(g_missing((void*)0x200, &info, &own, &buffer) == -7 && buffer == 0x1200, "an entry point without a function answers with an error");
    for (int i = 0; i < 20000; i++)
        if (g_create((void*)(uintptr_t)i, &info, &own, &buffer) || buffer != 4096ull + i) return 3;
    check(!g_called, "none of the program's callbacks was called");
    return finish();
}
