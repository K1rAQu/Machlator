// Darwin's getc_unlocked / putc_unlocked, as a game compiles them (macros on the FILE: _p, _r, _w, _lbfsize, then
// __srget / __swbuf), run on bionic's FILE through darwin_crt.cpp's darwin___srget / darwin___swbuf. Ren'Py's Python
// reads its .py scripts this way (Doki Doki Literature Club Plus).
#include <cstdio>
#include <cstring>
#include <string>

extern "C" int darwin___srget(FILE* fp);
extern "C" int darwin___swbuf(int c, FILE* fp);

namespace {
// The start of Darwin's struct __sFILE (_stdio.h), LP64.
struct DarwinFile {
    unsigned char* _p;
    int _r;
    int _w;
    short _flags;
    short _file;
    struct {
        unsigned char* _base;
        int _size;
    } _bf;
    int _lbfsize;
};
static_assert(offsetof(DarwinFile, _r) == 8 && offsetof(DarwinFile, _w) == 12 && offsetof(DarwinFile, _lbfsize) == 40);

int darwin_getc_unlocked(FILE* f) {  // __sgetc
    auto* p = reinterpret_cast<DarwinFile*>(f);
    return --p->_r < 0 ? darwin___srget(f) : static_cast<int>(*p->_p++);
}
int darwin_putc_unlocked(int c, FILE* f) {  // __sputc
    auto* p = reinterpret_cast<DarwinFile*>(f);
    if (--p->_w >= 0 || (p->_w >= p->_lbfsize && static_cast<char>(c) != '\n')) return *p->_p++ = static_cast<unsigned char>(c);
    return darwin___swbuf(c, f);
}
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}
}  // namespace

int main(int argc, char** argv) {
    const std::string path = std::string(argc > 1 ? argv[1] : "/tmp") + "/stdio_macros_test.txt";
    // More than one buffer (BUFSIZ), with bytes above 0x7f and newlines, as a script in Latin-1 or UTF-8 has.
    std::string want;
    for (int i = 0; i < 20000; ++i) want += static_cast<char>(i % 7 == 0 ? '\n' : (i % 5 == 0 ? 0xc0 + i % 32 : 'a' + i % 26));

    FILE* w = std::fopen(path.c_str(), "wb");
    if (!w) return 2;
    flockfile(w);
    for (unsigned char c : want) darwin_putc_unlocked(c, w);
    funlockfile(w);
    std::fclose(w);
    FILE* chk = std::fopen(path.c_str(), "rb");
    std::string written;
    for (int c; (c = std::fgetc(chk)) != EOF;) written += static_cast<char>(c);
    std::fclose(chk);
    check(written == want, "putc_unlocked macro: the file holds every byte, in order (20000 bytes)");

    FILE* r = std::fopen(path.c_str(), "rb");
    if (!r) return 2;
    std::string got;
    flockfile(r);
    for (int c; (c = darwin_getc_unlocked(r)) != EOF;) got += static_cast<char>(c);
    funlockfile(r);
    check(got == want, "getc_unlocked macro: every byte read back, in order, then EOF");
    check(std::feof(r) != 0, "feof after the last byte");
    std::fclose(r);

    // Line-buffered: the putc_unlocked macro's _lbfsize branch (a '\n' flushes).
    FILE* lb = std::fopen(path.c_str(), "wb");
    setvbuf(lb, nullptr, _IOLBF, 64);
    for (char c : std::string("line one\nline two\n")) darwin_putc_unlocked(c, lb);
    std::fclose(lb);
    FILE* lr = std::fopen(path.c_str(), "rb");
    char buf[64] = {};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, lr);
    std::fclose(lr);
    check(n == 18 && std::strcmp(buf, "line one\nline two\n") == 0, "line-buffered putc_unlocked macro");
    std::remove(path.c_str());
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
