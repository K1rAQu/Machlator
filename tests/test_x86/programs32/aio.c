// Reads and writes that a thread of the system does (aio_*), from an i386 program: its control block has 48 bytes, the system's 80,
// and the list aio_suspend gets has pointers of 4 bytes. DiRT 3 reads its archives so, and ended itself when nothing came.
#include "mac32.h"

struct aiocb {
    int aio_fildes;
    off_t aio_offset;
    volatile void* aio_buf;
    size_t aio_nbytes;
    int aio_reqprio;
    struct { int sigev_notify, sigev_signo, value; void *function, *attributes; } aio_sigevent;
    int aio_lio_opcode;
};
_Static_assert(sizeof(struct aiocb) == 48, "the i386 control block");
struct timespec { long tv_sec, tv_nsec; };
int aio_read(struct aiocb*);
int aio_write(struct aiocb*);
int aio_error(const struct aiocb*);
ssize_t aio_return(struct aiocb*);
int aio_cancel(int, struct aiocb*);
int aio_suspend(const struct aiocb* const*, int, const struct timespec*);
int open(const char*, int, ...);
int close(int);
int unlink(const char*);
int pipe(int*);
ssize_t pread(int, void*, size_t, off_t);
int* __error(void);

enum { kSize = 300000, kPieces = 24, kPiece = 10000, kInProgress = 36 };
static unsigned char file[kSize], got[kPieces][kPiece + 16];

static int arrived(const unsigned char* p, int at, int n)
{
    for (int i = 0; i < n; i++)
        if (p[i] != file[at + i]) return 0;
    return p[n] == 0xEE;  // nothing behind it
}

int main(int argc, char** argv, char** envp)
{
    for (int i = 0; i < kSize; i++) file[i] = (unsigned char)(i * 13 + i / 255);
    const int f = open("aio_test.bin", 0x602, 0644);
    check(f >= 0 && write(f, file, kSize) == kSize, "a file");

    // one, waited for without an end
    static struct aiocb one;
    memset(got, 0xEE, sizeof got);
    one.aio_fildes = f;
    one.aio_offset = 123457;
    one.aio_buf = got[0];
    one.aio_nbytes = 5001;
    check(aio_read(&one) == 0, "aio_read");
    const struct aiocb* list[kPieces + 1] = {&one};
    check(aio_suspend(list, 1, NULL) == 0, "aio_suspend");
    check(aio_error(&one) == 0, "aio_error");
    check(aio_return(&one) == 5001 && arrived(got[0], 123457, 5001), "aio_return, and the bytes");
    *__error() = 0;
    check(aio_error(&one) == -1 && *__error() == 22, "a request that is gone: EINVAL");
    check(aio_return(&one) == -1, "... there is no second result");

    // many at a time, some of them nobody's in the list
    static struct aiocb many[kPieces];
    memset(got, 0xEE, sizeof got);
    int good = 1;
    for (int i = 0; i < kPieces; i++) {
        many[i].aio_fildes = f;
        many[i].aio_offset = (off_t)i * 11111;
        many[i].aio_buf = got[i];
        many[i].aio_nbytes = kPiece;
        good &= aio_read(&many[i]) == 0;
        list[i] = &many[i];
    }
    int left = kPieces;
    const struct timespec soon = {5, 0};
    while (left && good) {
        good &= aio_suspend(list, kPieces + 1, &soon) == 0;  // the last one is none
        for (int i = 0; i < kPieces; i++) {
            if (!list[i] || aio_error(list[i]) == kInProgress) continue;
            good &= aio_return(&many[i]) == kPiece;
            list[i] = NULL;
            left--;
        }
    }
    for (int i = 0; i < kPieces; i++) good &= arrived(got[i], i * 11111, kPiece);
    check(good, "24 requests, taken as they come");

    // behind the file's end, and past 4 GB: both halves of the offset count
    one.aio_offset = (1ll << 32) + 100;
    check(aio_read(&one) == 0, "a place behind 4 GB");
    list[0] = &one;
    aio_suspend(list, 1, NULL);
    check(aio_error(&one) == 0 && aio_return(&one) == 0, "... where the file has nothing");
    one.aio_offset = kSize - 10;
    aio_read(&one);
    aio_suspend(list, 1, &soon);
    check(aio_return(&one) == 10, "the last ten bytes");

    // writing
    static unsigned char text[6000], back[6000];
    memset(text, 0x42, sizeof text);
    one.aio_buf = text;
    one.aio_offset = 7000;
    one.aio_nbytes = sizeof text;
    check(aio_write(&one) == 0 && aio_suspend(list, 1, NULL) == 0 && aio_return(&one) == sizeof text, "aio_write");
    good = pread(f, back, sizeof back, 7000) == sizeof back;
    for (int i = 0; i < (int)sizeof back; i++) good &= back[i] == 0x42;
    check(good, "... and it is in the file");

    // one that cannot be done
    int ends[2] = {-1, -1};
    pipe(ends);
    one.aio_fildes = ends[0];
    aio_read(&one);
    aio_suspend(list, 1, NULL);
    check(aio_error(&one) == 29, "a pipe has no places: ESPIPE");
    *__error() = 0;
    check(aio_return(&one) == -1 && *__error() == 29, "... from aio_return as well");
    check(aio_cancel(f, NULL) == 1, "aio_cancel: everything is done");

    const struct timespec now = {0, 1000000};
    check(aio_suspend(list, 0, &now) == 0, "an empty list");
    close(f);
    unlink("aio_test.bin");
    return done();
}
