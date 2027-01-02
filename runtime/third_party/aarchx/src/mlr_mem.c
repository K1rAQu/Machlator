/*
 * Guest memory for Machlator: the process's own (see include/ocerz/mlr.h).
 *
 * A guest address is the host address, whoever mapped it. All this file keeps is which 4 KB pages hold x86 code, and,
 * for those the guest may write (the JIT of a game that has one), which of them the translator has read code from: such
 * a page is write-protected, the write faults, and the fault handler gives the page back and drops the translations of
 * it. The host's page size is asked for once: with 16 KB pages the protection covers four guest pages at a time.
 *
 * An i386 program (src/mlr_m32.c) has a window of 4 GB of its own instead, at ocerz_guest_base, and a guest address is
 * an offset into it. The base is 0 for everybody else, so adding it costs nothing that could be measured; the window's
 * own part is at the end of this file.
 */
#include "ocerz/jit.h"
#include "ocerz/vm.h"
#include "ocerz/types.h"
#include "ocerz/mem.h"
#include "ocerz/mlr.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

uint64_t ocerz_guest_base;
uint64_t ocerz_guest_slide;
uint64_t ocerz_low_base;
uint64_t ocerz_top_base;
/* every address a process can have: a fault anywhere may be the guest's */
uint64_t ocerz_arena_lo = 0x1000;
uint64_t ocerz_arena_hi = 1ull << 47;
int ocerz_low_spec_ok;
uint8_t *ocerz_commpage;
uint8_t *ocerz_pin_map;
int ocerz_wine_process;

uint8_t *ocerz_pg_top[1u << 17];

static pthread_mutex_t g_map_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int g_armed;

#define LEAF_BYTES ((size_t)1 << 18)

static uint64_t host_page(void)
{
    static uint64_t size;
    if (!size)
        size = (uint64_t)sysconf(_SC_PAGESIZE);
    return size;
}

static uint8_t *leaf_of(uint64_t a, int make)
{
    if (a >> 47)
        return NULL;
    uint8_t **at = &ocerz_pg_top[a >> 30];
    if (!*at && make) {
        void *p = mmap(NULL, LEAF_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED)
            return NULL;
        __atomic_store_n(at, (uint8_t *)p, __ATOMIC_RELEASE);
    }
    return *at;
}

void ocerz_mem_set_guest(uint64_t lo, uint64_t hi, int prot)
{
    lo &= ~0xfffull;
    hi = (hi + 0xfff) & ~0xfffull;
    uint8_t now = prot & PROT_EXEC ? OCERZ_PG_EXEC | (prot & PROT_WRITE ? OCERZ_PG_WRITE : 0) : 0;
    int was_code = 0;
    ocerz_lock(&g_map_lock);
    for (uint64_t p = lo; p < hi;) {
        uint8_t *leaf = leaf_of(p, now != 0);
        if (!leaf) {   /* nothing of this gigabyte is known: go on behind it */
            p = (p | 0x3fffffff) + 1;
            continue;
        }
        uint8_t *f = &leaf[(p >> 12) & 0x3ffff];
        if (*f & OCERZ_PG_ARMED)
            atomic_fetch_sub_explicit(&g_armed, 1, memory_order_relaxed);
        was_code |= *f & OCERZ_PG_EXEC;
        __atomic_store_n(f, now, __ATOMIC_RELEASE);
        p += 0x1000;
    }
    ocerz_unlock(&g_map_lock);
    /* A program that makes code at run time opens the pages for writing and closes them again: what was translated from
     * them before may be old. */
    if (was_code && ocerz_vm_process())
        ocerz_jit_invalidate_range(ocerz_vm_process(), lo, hi - lo);
}

/* ---- writes to code that has been translated ---------------------------------------------------------------------- */

int ocerz_mem_arm_exec(uint64_t lo, uint64_t hi)
{
    if (hi <= lo)
        return 0;
    const uint64_t size = host_page();
    int n = 0;
    for (uint64_t p = lo & ~(size - 1); p < hi; p += size) {
        unsigned f = 0;
        for (uint64_t g = p; g < p + size; g += 0x1000)
            f |= ocerz_page_flags(g);
        if ((f & (OCERZ_PG_EXEC | OCERZ_PG_WRITE | OCERZ_PG_ARMED)) != (OCERZ_PG_EXEC | OCERZ_PG_WRITE))
            continue;
        ocerz_lock(&g_map_lock);
        uint8_t *leaf = leaf_of(p, 0);
        uint8_t *at = leaf ? &leaf[(p >> 12) & 0x3ffff] : NULL;
        if (at && !(*at & OCERZ_PG_ARMED) && mprotect((void *)(uintptr_t)(p + ocerz_guest_base), size, PROT_READ) == 0) {
            __atomic_store_n(at, *at | OCERZ_PG_ARMED, __ATOMIC_RELEASE);
            atomic_fetch_add_explicit(&g_armed, 1, memory_order_relaxed);
            n++;
        }
        ocerz_unlock(&g_map_lock);
    }
    return n;
}

static int disarm_page(uint64_t page, uint64_t size)
{
    int hit = 0;
    ocerz_lock(&g_map_lock);
    uint8_t *leaf = leaf_of(page, 0);
    uint8_t *at = leaf ? &leaf[(page >> 12) & 0x3ffff] : NULL;
    if (at && (*at & OCERZ_PG_ARMED)) {
        if (mprotect((void *)(uintptr_t)(page + ocerz_guest_base), size, PROT_READ | PROT_WRITE) == 0) {
            __atomic_store_n(at, *at & (uint8_t)~OCERZ_PG_ARMED, __ATOMIC_RELEASE);
            atomic_fetch_sub_explicit(&g_armed, 1, memory_order_relaxed);
            hit = 1;
        }
    } else if (at && (*at & OCERZ_PG_WRITE)) {
        hit = 2;   /* another thread's write gave it back meanwhile */
    }
    ocerz_unlock(&g_map_lock);
    return hit;
}

int ocerz_mem_exec_write_fault(uint64_t gaddr)
{
    const uint64_t size = host_page();
    return disarm_page(gaddr & ~(size - 1), size);
}

int ocerz_mem_disarm_range(uint64_t lo, uint64_t hi, uint64_t *pages, int max)
{
    if (hi <= lo || !ocerz_mem_armed_any())
        return 0;
    const uint64_t size = host_page();
    int n = 0;
    for (uint64_t p = lo & ~(size - 1); p < hi && n < max; p += size)
        if ((ocerz_page_flags(p) & OCERZ_PG_ARMED) && disarm_page(p, size) == 1)
            pages[n++] = p;
    return n;
}

int ocerz_mem_armed_any(void) { return atomic_load_explicit(&g_armed, memory_order_relaxed) > 0; }

/* ---- what is at an address ----------------------------------------------------------------------------------------- */

/* where process_vm_readv is missing (qemu's user emulation): write() says EFAULT for memory it cannot read */
static size_t read_by_pipe(void *to, uint64_t from, size_t n)
{
    int fd[2];
    if (syscall(SYS_pipe2, fd, O_CLOEXEC | O_NONBLOCK) != 0)
        return 0;
    size_t done = 0;
    while (done < n) {
        size_t part = 4096 - ((from + done) & 4095);
        if (part > n - done)
            part = n - done;
        ssize_t w = write(fd[1], (const void *)(uintptr_t)(from + done), part);
        if (w <= 0 || read(fd[0], (char *)to + done, (size_t)w) != w)
            break;
        done += (size_t)w;
    }
    close(fd[0]);
    close(fd[1]);
    return done;
}

size_t ocerz_safe_read(void *to, uint64_t from, size_t n)
{
    struct iovec here = { to, n }, there = { (void *)(uintptr_t)from, n };
    ssize_t got = syscall(SYS_process_vm_readv, getpid(), &here, 1ul, &there, 1ul, 0ul);
    if (got < 0 && errno == ENOSYS)
        return read_by_pipe(to, from, n);
    return got < 0 ? 0 : (size_t)got;
}

int ocerz_addr_readable(uint64_t gaddr)
{
    uint8_t b;
    return gaddr >= 0x1000 && gaddr < ocerz_arena_hi && ocerz_safe_read(&b, gaddr + ocerz_guest_base, 1) == 1;
}

int ocerz_addr_committed(uint64_t gaddr) { return ocerz_addr_readable(gaddr) ? 1 : 0; }

int ocerz_addr_prot(uint64_t gaddr)
{
    if (!ocerz_addr_readable(gaddr))
        return -1;
    unsigned f = ocerz_page_flags(gaddr);
    return PROT_READ | (f & OCERZ_PG_EXEC ? PROT_EXEC : 0) | (f & OCERZ_PG_WRITE ? PROT_WRITE : 0);
}

int ocerz_commit_fault_page(uint64_t gaddr)
{
    (void)gaddr;
    return 0;
}

unsigned ocerz_host_region_prot(uint64_t gaddr, uint64_t *base, uint64_t *size)
{
    (void)gaddr;
    if (base) *base = 0;
    if (size) *size = 0;
    return ~0u;
}

/* ---- host code: the mappings that can be executed, read again only for an address none of them holds ------------- */

static struct { uint64_t lo, hi; } g_text[1024];
static int g_text_n;
static pthread_mutex_t g_text_lock = PTHREAD_MUTEX_INITIALIZER;

/* /proc/self/maps line by line, without the C library's streams, which take memory; -1: the end */
typedef struct { int fd, at, n; char buf[4096]; } Lines;
static int line_of(Lines *in, char *line, int size)
{
    for (int len = 0;;) {
        if (in->at == in->n) {
            in->at = 0;
            in->n = (int)TEMP_FAILURE_RETRY(read(in->fd, in->buf, sizeof in->buf));
            if (in->n <= 0) {
                in->n = 0;
                return -1;
            }
        }
        const char c = in->buf[in->at++];
        if (c == '\n') {
            line[len] = '\0';
            return len;
        }
        if (len < size - 1)
            line[len++] = c;
    }
}

static int text_has(uint64_t a)
{
    for (int i = 0; i < g_text_n; i++)
        if (a >= g_text[i].lo && a < g_text[i].hi)
            return 1;
    return 0;
}

int ocerz_host_code(uint64_t a)
{
    if (a < 0x1000 || a >> 47 || (a & 3) || ocerz_guest_code(a))
        return 0;
    ocerz_lock(&g_text_lock);
    int hit = text_has(a);
    if (!hit) {
        Lines in = { .fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC) };
        if (in.fd >= 0) {
            char line[128];
            g_text_n = 0;
            while (line_of(&in, line, sizeof line) >= 0) {
                char *end;
                uint64_t lo = strtoull(line, &end, 16), hi = *end == '-' ? strtoull(end + 1, &end, 16) : 0;
                if (hi <= lo || end[0] != ' ' || end[3] != 'x')
                    continue;
                /* neighbours are one: the area of the translations can be in thousands of pieces */
                if (g_text_n && g_text[g_text_n - 1].hi == lo) {
                    g_text[g_text_n - 1].hi = hi;
                } else if (g_text_n < (int)(sizeof g_text / sizeof g_text[0])) {
                    g_text[g_text_n].lo = lo;
                    g_text[g_text_n].hi = hi;
                    g_text_n++;
                }
            }
            close(in.fd);
            hit = text_has(a);
        }
    }
    ocerz_unlock(&g_text_lock);
    return hit;
}

/* ---- memory for guest stacks --------------------------------------------------------------------------------------- */

static uint64_t window_anywhere(uint64_t len, int prot);
static int window_unmap(uint64_t gaddr, uint64_t len);

uint64_t ocerz_map_anywhere(uint64_t len, int prot)
{
    if (ocerz_guest_base)
        return window_anywhere(len, prot);
    void *p = mmap(NULL, len, prot & (PROT_READ | PROT_WRITE), MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? 0 : (uint64_t)(uintptr_t)p;
}

int ocerz_unmap(uint64_t gaddr, uint64_t len)
{
    if (ocerz_guest_base)
        return window_unmap(gaddr, len);
    return munmap((void *)(uintptr_t)gaddr, len) == 0 ? OCERZ_OK : OCERZ_ENOMEM;
}

/* ---- the window of an i386 program -------------------------------------------------------------------------------------
 *
 * 4 GB of address space, reserved in one piece wherever the kernel has it, with nothing readable in it but what is
 * mapped below. It is handed out in pieces of 16 KB, the largest page a phone has, so one table does for both page
 * sizes. An i386 processor of that time runs whatever it can read, and programs rely on it (the stubs in __IMPORT,
 * trampolines on the stack, code of a compiler of their own): every page that can be written counts as code that can
 * be written, and one the translator has read from is write-protected like a 64-bit program's.
 */
#define WINDOW (1ull << 32)
#define PIECE 0x4000ull
#define GUARD 0x100000ull   /* behind the window: an access of a few bytes at its last address */
enum { FREE = 0, MAPPED = 1, KEPT = 2 };
static uint8_t g_piece[WINDOW / PIECE];
static uint64_t g_floor = 0x10000000;   /* what has no address of its own begins above the usual place of a program */
static pthread_mutex_t g_window_lock = PTHREAD_MUTEX_INITIALIZER;

int ocerz_mem_init(uint64_t lo, uint64_t hi)
{
    if (lo != 0 || hi != WINDOW)
        return OCERZ_EUNSUP;
    if (ocerz_guest_base)
        return OCERZ_OK;
    void *p = mmap(NULL, WINDOW + GUARD, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
        return OCERZ_ENOMEM;
    ocerz_guest_base = (uint64_t)(uintptr_t)p;
    ocerz_arena_lo = 0;
    ocerz_arena_hi = WINDOW;
    g_piece[0] = KEPT;   /* the null pointer's; a program without __PAGEZERO maps over it by address */
    return OCERZ_OK;
}

void ocerz_mem_set_alloc_floor(uint64_t floor) { g_floor = (floor + PIECE - 1) & ~(PIECE - 1); }

static void *at(uint64_t g) { return (void *)(uintptr_t)(g + ocerz_guest_base); }

/* what i386 code finds there: anything readable runs, so an executable page is one that can be read */
static int guest_flags(int prot) { return prot & (PROT_READ | PROT_WRITE | PROT_EXEC) ? PROT_EXEC | (prot & PROT_WRITE) : 0; }
static int host_prot(int prot) { return (prot & (PROT_EXEC | PROT_READ) ? PROT_READ : 0) | (prot & PROT_WRITE ? PROT_READ | PROT_WRITE : 0); }

/* the pieces [lo, hi) mapped afresh, or taken away with state FREE; under the lock */
static int put(uint64_t lo, uint64_t hi, int prot, uint8_t state)
{
    if (mmap(at(lo), hi - lo, host_prot(prot), MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED)
        return OCERZ_ENOMEM;
    memset(&g_piece[lo / PIECE], state, (hi - lo) / PIECE);
    ocerz_mem_set_guest(lo, hi, guest_flags(prot));
    return OCERZ_OK;
}

static uint64_t window_anywhere(uint64_t len, int prot)
{
    const uint64_t n = (len + PIECE - 1) / PIECE, end = 0xE0000000ull / PIECE;   /* the handle cells begin there */
    uint64_t found = 0;
    if (!n || n > end)
        return 0;
    ocerz_lock(&g_window_lock);
    for (int low = 0; low < 2 && !found; low++) {   /* above the floor first, then the rest */
        uint64_t run = 0;
        for (uint64_t i = low ? 4 : g_floor / PIECE, stop = low ? g_floor / PIECE : end; i < stop; i++) {
            run = g_piece[i] == FREE ? run + 1 : 0;
            if (run == n) {
                found = (i + 1 - n) * PIECE;
                break;
            }
        }
    }
    if (found && put(found, found + n * PIECE, prot, MAPPED) != OCERZ_OK)
        found = 0;
    ocerz_unlock(&g_window_lock);
    return found;
}

int ocerz_map_fixed(uint64_t gaddr, uint64_t len, int prot)
{
    const uint64_t end = gaddr + len;
    if (!ocerz_guest_base || end > WINDOW || !len)
        return OCERZ_EUNSUP;
    uint64_t lo = gaddr & ~(PIECE - 1), hi = (end + PIECE - 1) & ~(PIECE - 1);
    int r = OCERZ_OK;
    ocerz_lock(&g_window_lock);
    /* a piece the range covers in part keeps what is in its other part */
    if (lo != gaddr && g_piece[lo / PIECE] == MAPPED) {
        mprotect(at(lo), PIECE, PROT_READ | PROT_WRITE);
        ocerz_mem_set_guest(lo, lo + PIECE, PROT_EXEC | PROT_WRITE);
        lo += PIECE;
    }
    if (hi != end && hi > lo && g_piece[hi / PIECE - 1] == MAPPED) {
        mprotect(at(hi - PIECE), PIECE, PROT_READ | PROT_WRITE);
        ocerz_mem_set_guest(hi - PIECE, hi, PROT_EXEC | PROT_WRITE);
        hi -= PIECE;
    }
    if (lo < hi)
        r = put(lo, hi, prot, prot == PROT_NONE ? KEPT : MAPPED);
    ocerz_unlock(&g_window_lock);
    return r;
}

static int window_unmap(uint64_t gaddr, uint64_t len)
{
    const uint64_t lo = (gaddr + PIECE - 1) & ~(PIECE - 1), hi = (gaddr + len) & ~(PIECE - 1);
    if (hi > WINDOW)
        return OCERZ_EUNSUP;
    ocerz_lock(&g_window_lock);
    const int r = lo < hi ? put(lo, hi, PROT_NONE, FREE) : OCERZ_OK;
    ocerz_unlock(&g_window_lock);
    return r;
}

int ocerz_protect(uint64_t gaddr, uint64_t len, int prot)
{
    const uint64_t page = host_page(), lo = gaddr & ~(page - 1), hi = (gaddr + len + page - 1) & ~(page - 1);
    if (!ocerz_guest_base || hi > WINDOW)
        return OCERZ_EUNSUP;
    if (lo >= hi)
        return OCERZ_OK;
    ocerz_lock(&g_window_lock);
    const int r = mprotect(at(lo), hi - lo, host_prot(prot)) == 0 ? OCERZ_OK : OCERZ_ENOMEM;
    if (r == OCERZ_OK)
        ocerz_mem_set_guest(lo, hi, guest_flags(prot));
    ocerz_unlock(&g_window_lock);
    return r;
}

int ocerz_map_shared_file(uint64_t gaddr, uint64_t len, int prot, int fd, uint64_t off)
{
    const uint64_t hi = (gaddr + len + PIECE - 1) & ~(PIECE - 1);
    if (!ocerz_guest_base || (gaddr & (PIECE - 1)) || hi > WINDOW)
        return OCERZ_EUNSUP;
    ocerz_lock(&g_window_lock);
    const int ok = mmap(at(gaddr), hi - gaddr, host_prot(prot), MAP_SHARED | MAP_FIXED, fd, (off_t)off) != MAP_FAILED;
    if (ok) {
        memset(&g_piece[gaddr / PIECE], MAPPED, (hi - gaddr) / PIECE);
        ocerz_mem_set_guest(gaddr, hi, guest_flags(prot));
    }
    ocerz_unlock(&g_window_lock);
    return ok ? OCERZ_OK : OCERZ_ENOMEM;
}

uint64_t ocerz_window_left(void)
{
    uint64_t n = 0;
    for (uint64_t i = 4; ocerz_guest_base && i < 0xE0000000ull / PIECE; i++)
        n += g_piece[i] == FREE;
    return n * PIECE;
}

/* the first region of the window that ends above *lo: the pages from *lo on that have the same rights. The null pointer's
 * piece is no region, unless the program has mapped something there. 0: there is none */
int ocerz_window_region(uint64_t *lo, uint64_t *hi, int *prot)
{
    if (!ocerz_guest_base)
        return 0;
    ocerz_lock(&g_window_lock);
    uint64_t a = *lo & ~0xfffull;
    while (a < WINDOW && (g_piece[a / PIECE] == FREE || (a < PIECE && g_piece[0] == KEPT)))
        a = (a & ~(PIECE - 1)) + PIECE;
    uint64_t end = a;
    unsigned rights = 0;
    for (uint8_t state = 0; end < WINDOW; end += 0x1000) {
        const uint8_t s = g_piece[end / PIECE];
        const unsigned r = ocerz_page_flags(end) & (OCERZ_PG_EXEC | OCERZ_PG_WRITE);
        if (end == a)
            state = s, rights = r;
        else if (s != state || r != rights)
            break;
    }
    ocerz_unlock(&g_window_lock);
    *lo = a;
    *hi = end;
    *prot = rights & OCERZ_PG_WRITE ? PROT_READ | PROT_WRITE : rights ? PROT_READ | PROT_EXEC : PROT_NONE;
    return a < end;
}

int ocerz_addr_mapped(uint64_t gaddr)
{
    return ocerz_guest_base ? gaddr < WINDOW && g_piece[gaddr / PIECE] != FREE : ocerz_addr_readable(gaddr);
}
