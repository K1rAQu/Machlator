// Large OpenGL buffers that an i386 program maps as a whole and writes a little of, as engines made for Direct3D do. The program
// writes to a copy, and only the pages it has written go to the driver (third_party/aarchx/src/m32_gl.c): whatever way the bytes
// came into the mapping, the driver has to have them, and the rest of the buffer stays as it was.
#include "mac32.h"

typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLSetCurrentContext(CGLContextObj);
void glGenBuffers(int, uint32_t*);
void glDeleteBuffers(int, const uint32_t*);
void glBindBuffer(uint32_t, uint32_t);
void glBufferData(uint32_t, long, const void*, uint32_t);
void glBufferSubData(uint32_t, long, long, const void*);
unsigned char glUnmapBuffer(uint32_t);
void* glMapBufferRange(uint32_t, long, long, uint32_t);
void glFlushMappedBufferRange(uint32_t, long, long);
void glCopyBufferSubData(uint32_t, uint32_t, long, long, long);
char* getenv(const char*);
int open(const char*, int, ...);
int close(int);
int unlink(const char*);
ssize_t read(int, void*, size_t);
ssize_t pread(int, void*, size_t, off_t);
typedef struct Thread* pthread_t;
int pthread_create(pthread_t*, const void*, void* (*)(void*), void*);
int pthread_join(pthread_t, void**);
// the bench's own: whether the driver has these bytes in the buffer, and what the mappings have cost so far
int bench_gl_same(unsigned buffer, const void* model, unsigned at, unsigned n);
unsigned bench_gl_copied(int which);  // 0 mappings, 2 bytes that went to the driver, 3 faults

enum { kArray = 0x8892, kElements = 0x8893, kRead = 1, kWrite = 2, kNewRange = 4, kNewBuffer = 8, kFlush = 16, kAtOnce = 32,
       kSize = 256 << 10, kPage = 4096 };
static unsigned char model[kSize], other[kSize];
static uint32_t buffer;
static int whole;  // the switch is off: everything goes to the driver every time
static unsigned seed = 7;
static unsigned any(unsigned below) { return (seed = seed * 1103515245u + 12345u) / 65536u % below; }

static void put(unsigned char* p, unsigned at, unsigned n, int value)  // p: the mapping of the whole buffer
{
    memset(p + at, value, n);
    memset(model + at, value, n);
}
static unsigned char* map(unsigned access) { return glMapBufferRange(kArray, 0, kSize, access); }
static int all(void) { return bench_gl_same(buffer, model, 0, kSize); }

static void* writer(void* p)
{
    for (int i = 0; i < 40; i++) ((unsigned char*)p)[i * 6000 + 17] = (unsigned char)i;
    return NULL;
}

static void parts(void)
{
    unsigned char* p = map(kWrite | kAtOnce);
    unsigned had = bench_gl_copied(2);
    put(p, 100000, 20, 0x22);
    glUnmapBuffer(kArray);
    check(all(), "twenty bytes of the buffer, mapped as a whole");
    const unsigned first = bench_gl_copied(2) - had;
    check(whole || first <= 2 * kPage, "... and no more than their page goes to the driver");

    had = bench_gl_copied(2);
    unsigned faults = bench_gl_copied(3), at = 0, bytes = 0;
    int good = 1;
    for (int i = 0; i < 200; i++) {  // one mesh behind the other
        const unsigned n = 20 + any(900);
        p = map(at ? kWrite | kAtOnce : kWrite);
        good &= p[at] == model[at] && p[at + n] == model[at + n];
        put(p, at, n, i);
        glUnmapBuffer(kArray);
        at += n, bytes += n;
        if (i % 25 == 0) good &= all();
    }
    check(good && all(), "200 pieces, one behind the other");
    check(whole || (bench_gl_copied(2) - had < bytes + 200 * 2 * kPage && bench_gl_copied(3) - faults <= bytes / kPage + 20),
          "... with a page or two each, and one fault for each new page");

    faults = bench_gl_copied(3);
    p = map(kWrite | kNewBuffer | kAtOnce);
    put(p, 0, kSize, 0x5A);
    glUnmapBuffer(kArray);
    check(all(), "the whole of it");
    check(bench_gl_copied(3) - faults <= 12, "... is opened in growing steps");

    for (int i = 0; i < 40; i++) {
        p = map(kWrite);
        for (int k = 0; k < 12; k++) put(p, any(kSize - 9000), 1 + any(k == 3 ? 9000 : 40), any(256));
        glUnmapBuffer(kArray);
        good &= i % 8 || all();
    }
    check(good && all(), "here and there, 480 places");
}

static void other_ways(void)
{
    unsigned char* p = glMapBufferRange(kArray, 5003, 100001, kWrite);  // its first and last pages belong to others too
    memset(p, 0x71, 9);
    memset(p + 100001 - 9, 0x72, 9);
    glUnmapBuffer(kArray);
    memset(model + 5003, 0x71, 9);
    memset(model + 5003 + 100001 - 9, 0x72, 9);
    check(all(), "the ends of a range");

    memset(other, 0x33, sizeof other);
    glBufferSubData(kArray, 70001, 333, other);
    memset(model + 70001, 0x33, 333);
    glBufferSubData(kArray, 90001, 150000, other);
    memset(model + 90001, 0x33, 150000);
    p = map(kWrite);
    int good = p[70001] == 0x33 && p[70334] == model[70334] && p[240000] == 0x33;
    put(p, 70010, 5, 0x44);
    put(p, 200000, 5, 0x45);
    glUnmapBuffer(kArray);
    check(good && all(), "glBufferSubData between two mappings");

    for (int i = 0; i < kSize; i++) other[i] = (unsigned char)(i * 7 + i / 251);
    const int out = open("mapped_test.bin", 0x602, 0644);
    write(out, other, kSize);
    close(out);
    const int in = open("mapped_test.bin", 0);
    p = map(kWrite | kAtOnce);
    good = read(in, p + 30000, 50000) == 50000 && pread(in, p + 120001, 777, 1000) == 777;
    memcpy(model + 30000, other, 50000);
    memcpy(model + 120001, other + 1000, 777);
    glUnmapBuffer(kArray);
    close(in);
    unlink("mapped_test.bin");
    check(good, "the system reads a file into the mapping");
    check(all(), "... and the driver gets it");

    p = map(kWrite | kAtOnce);
    pthread_t t = NULL;
    pthread_create(&t, NULL, writer, p);
    put(p, 100, 4000, 0x61);
    pthread_join(t, NULL);
    for (int i = 0; i < 40; i++) model[i * 6000 + 17] = (unsigned char)i;
    p[17] = model[17] = 9;
    glUnmapBuffer(kArray);
    good = 1;
    for (int i = 1; i < 40; i++) good &= bench_gl_same(buffer, model + i * 6000, i * 6000, 64);
    check(good, "another thread writes as well");
    memset(model + 100, 0x61, 4000);

    p = map(kRead);
    for (int i = 0; i < kSize; i += 997) good &= p[i] == model[i];
    glUnmapBuffer(kArray);
    check(good, "what a mapping for reading shows");

    p = map(kWrite | kFlush);
    put(p, 12345, 100, 0x77);
    glFlushMappedBufferRange(kArray, 12345, 100);
    glUnmapBuffer(kArray);
    p = map(kWrite);
    put(p, 12400, 100, 0x78);
    glUnmapBuffer(kArray);
    check(all(), "a range the program flushes itself");

    // bytes the bridge does not see
    uint32_t from = 0;
    glGenBuffers(1, &from);
    glBindBuffer(0x8F36, from);
    memset(other, 0x29, sizeof other);
    glBufferData(0x8F36, kSize, other, 0x88E0);
    glBindBuffer(0x8F37, buffer);
    glCopyBufferSubData(0x8F36, 0x8F37, 0, 50000, 20000);
    memset(model + 50000, 0x29, 20000);
    p = map(kWrite);
    good = p[50000] == 0x29 && p[69999] == 0x29 && p[70000] == model[70000];
    put(p, 60000, 10, 0x2A);
    glUnmapBuffer(kArray);
    check(good && all(), "after glCopyBufferSubData");
    glDeleteBuffers(1, &from);
}

static void sizes(void)
{
    memset(other, 0x15, sizeof other);
    glBufferData(kArray, kSize / 2, other, 0x88E8);  // smaller, and back
    unsigned char* p = glMapBufferRange(kArray, 0, kSize / 2, kWrite);
    memset(model, 0x15, kSize / 2);
    put(p, 777, 7, 0x16);
    glUnmapBuffer(kArray);
    check(bench_gl_same(buffer, model, 0, kSize / 2), "the buffer made anew, half the size");
    glBufferData(kArray, kSize, NULL, 0x88E8);
    int good = 1;
    for (int i = 0; i < 16; i++) {
        p = map(kWrite | kAtOnce);
        put(p, i * (kSize / 16), kSize / 16, 0x80 + i);
        glUnmapBuffer(kArray);
    }
    check(all(), "made without contents and filled in parts");

    // more of them than may be kept at a time
    enum { kMany = 90, kLarge = 1 << 20 };
    uint32_t many[kMany];
    glGenBuffers(kMany, many);
    for (int round = 0; round < 3; round++)
        for (int i = 0; i < kMany; i++) {
            glBindBuffer(kElements, many[i]);
            if (!round) glBufferData(kElements, kLarge, NULL, 0x88E8);
            p = glMapBufferRange(kElements, 0, kLarge, kWrite | kAtOnce);
            good &= p != NULL;
            if (p) memset(p + 300000 * round + 11 * i, i + round, 5000);
            glUnmapBuffer(kElements);
        }
    for (int i = 0; i < kMany; i += 7)
        for (int round = 0; round < 3; round++) {
            memset(other, i + round, 5000);
            good &= bench_gl_same(many[i], other, 300000 * round + 11 * i, 5000);
        }
    check(good, "90 buffers of a megabyte");
    glDeleteBuffers(kMany, many);
    p = map(kWrite);
    put(p, 5, 5, 5);
    glUnmapBuffer(kArray);
    check(all(), "... and the first one still");
}

int main(int argc, char** argv, char** envp)
{
    const int wanted[] = {73, 8, 24, 0};
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    int formats = 0;
    CGLChoosePixelFormat(wanted, &format, &formats);
    CGLCreateContext(format, NULL, &context);
    check(CGLSetCurrentContext(context) == 0 && context, "a context");
    whole = getenv("OCERZ_M32_WHOLE_COPIES") != NULL;
    memset(model, 0x11, sizeof model);
    glGenBuffers(1, &buffer);
    glBindBuffer(kArray, buffer);
    glBufferData(kArray, kSize, model, 0x88E8);
    parts();
    other_ways();
    sizes();
    printf("     %u mappings, %u KB to the driver, %u faults\n", bench_gl_copied(0), bench_gl_copied(2) / 1024, bench_gl_copied(3));
    return done();
}
