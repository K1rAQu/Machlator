// The compact unwind tables of i386 files (src/m32_unwind.c) against the frame descriptions beside them: for each function
// that has both, the place of the return address and of the saved registers has to be one of those __eh_frame gives.
// Built and run by run_32bit_test.py. usage: unwind32_test <i386 file> ...
#include "../../runtime/third_party/aarchx/src/m32_unwind.c"
#include <sys/mman.h>

uint64_t ocerz_guest_base;
FILE *ocerz_stderr;
int ocerz_addr_readable(uint64_t at) { return 1; }
M32Image *m32_images[M32_MAX_IMAGES];
int m32_nimages;
__thread int ocerz_critical_depth, ocerz_critical_late;
void ocerz_critical_over(void) {}
uint32_t m32_call(struct OcerzVM *vm, uint32_t fn, const uint32_t *args, int n, uint32_t *edx, double *st0) { return 0; }
uint32_t m32_malloc(uint32_t n) { return 0; }
void m32_free(uint32_t g) {}
void m32_ret(OcerzCPU *cpu, uint32_t eax, uint32_t edx, int pop) {}
void *ocerz_level32(void) { return NULL; }
void *ocerz_level32_outer(void *level, uint32_t regs[9]) { return NULL; }
void ocerz_level32_land(void *level, const uint32_t regs[9]) { abort(); }

static uint8_t *g_window;
static uint32_t load(const char *path, M32Image *img)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    uint8_t *d = malloc((size_t)n);
    fseek(f, 0, SEEK_SET);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) return 0;
    fclose(f);
#define AT(o) (*(const uint32_t *)(d + (o)))
    if (AT(0) != 0xfeedface || AT(4) != 7) return 0;
    const int32_t slide = 0x100000;
    img->slide = slide;
    img->lo = ~0u;
    snprintf(img->path, sizeof img->path, "%s", path);
    uint32_t at = 28;
    for (uint32_t i = 0; i < AT(16); i++, at += AT(at + 4)) {
        if (AT(at) != 1) continue;
        const uint32_t addr = AT(at + 24), size = AT(at + 28), off = AT(at + 32), have = AT(at + 36), sects = AT(at + 48);
        if (!memcmp(d + at + 8, "__PAGEZERO", 10) || addr > 0x3000000 || size > 0x1000000) continue;
        memcpy(g_window + addr + slide, d + off, have);
        if (!memcmp(d + at + 8, "__TEXT\0", 7)) {
            img->base = img->lo = addr + (uint32_t)slide;
            img->hi = img->lo + size;
        }
        for (uint32_t s = 0; s < sects && img->nsect < M32_MAX_SECTS; s++) {
            const uint32_t q = at + 56 + 68 * s;
            M32Sect *const x = &img->sect[img->nsect++];
            memcpy(x->name, d + q, 16);
            memcpy(x->seg, d + q + 16, 16);
            x->addr = AT(q + 32);
            x->size = AT(q + 36);
        }
    }
    free(d);
    return 1;
}

static int same(const Row *a, const Row *b)
{
    if (a->cfa_reg != b->cfa_reg || a->cfa_off != b->cfa_off) return 0;
    for (int r = 0; r < NREG; r++) {
        if (r == R_EAX || r == R_ECX || r == R_EDX || r == R_ESP) continue;
        if (a->kind[r] != b->kind[r] || (a->kind[r] == RULE_OFFSET && a->off[r] != b->off[r])) return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        g_window = mmap(NULL, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        ocerz_guest_base = (uint64_t)(uintptr_t)g_window;
        static M32Image img;
        memset(&img, 0, sizeof img);
        memset(g_index, 0, sizeof g_index);
        m32_images[0] = &img;
        m32_nimages = 1;
        if (!load(argv[i], &img)) {
            printf("FAILED  %s is no i386 file\n", argv[i]);
            bad++;
            continue;
        }
        const M32Image *in = NULL;
        find_fde(img.lo, &in);
        const EhIndex *x = &g_index[0];
        int by_mode[5] = {0}, tables = 0, wrong = 0;
        for (int k = 0; k < x->n; k++) {
            const Fde *e = &x->f[k];
            Frame by_table = {0}, by_cfi = {0};
            const uint32_t enc = compact_entry(&img, e->start, &by_table), mode = enc >> 24 & 15;
            if (!enc || mode == 4 || by_table.func != e->start) continue;
            Row want, row;
            if (!compact_row(enc, by_table.func, &row)) continue;
            int found = 0;
            for (uint32_t pc = e->start; pc < e->end && !found; pc++) {
                by_cfi.reg[R_EIP] = pc + 1;
                found = frame_info(&by_cfi, &want) && same(&row, &want);
            }
            by_mode[mode]++;
            tables += by_table.lsda != 0;
            if (!found || by_table.lsda != by_cfi.lsda || (by_cfi.lsda && by_table.personality != by_cfi.personality)) {
                if (wrong++ < 5)
                    printf("        %#x: %#x, table %#x not %#x\n", e->start, enc, by_table.lsda, by_cfi.lsda);
            }
        }
        const char *const leaf = strrchr(argv[i], '/');
        printf("%s  unwind tables of %s: %d functions with a frame pointer, %d without, %d of a large frame; %d with a table; %d wrong\n",
               wrong || !x->n ? "FAILED" : "passed", leaf ? leaf + 1 : argv[i], by_mode[1], by_mode[2], by_mode[3], tables, wrong);
        bad += wrong || !x->n;
    }
    return bad != 0;
}
