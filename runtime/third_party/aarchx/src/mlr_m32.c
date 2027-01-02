/*
 * Machlator's side of the 32-bit half: what upstream's m32 files (src/m32_*.c) ask of macOS and of the parts of
 * AArchX this library does not carry, answered by the runtime (include/ocerz/m32_port.h), and the start of an i386
 * program inside this process.
 *
 * The guest lives in a window of 4 GB that lies anywhere in the address space (src/mlr_mem.c, ocerz_mem_init); a
 * guest address is an offset into it. That is the one large difference from the 64-bit half, where a guest address is
 * the host's: nothing of the first 4 GB of the process, where ART has its heap, is touched.
 */
#include "ocerz/m32_host.h"
#include "ocerz/m32_port.h"
#include "ocerz/m32_db.h"
#include "ocerz/m32_image.h"
#include "ocerz/m32_sig.h"
#include "ocerz/jit.h"
#include "ocerz/mlr.h"
#include "ocerz/syscall.h"

/* ---- the runtime's symbols ------------------------------------------------------------------------------------------ */

void *(*ocerz_m32_symbol)(const char *symbol);
int (*ocerz_m32_describe)(const char *symbol, OcerzM32Symbol *out);

static uint64_t nothing(void) { return 0; }

void *m32_rt_find(const char *symbol) { return ocerz_m32_symbol ? ocerz_m32_symbol(symbol) : NULL; }

void *m32_rt(const char *symbol)
{
    void *p = m32_rt_find(symbol);
    if (!p) {
        ocerz_mlr_logf("m32: the runtime has no %s, which the 32-bit half calls; it answers 0", symbol);
        p = (void *)nothing;
    }
    return p;
}

int m32_db_lookup(const char *install_name, const char *symbol, M32DbRec *out)
{
    (void)install_name;
    memset(out, 0, sizeof *out);
    char base[512];
    const char *dollar = strchr(symbol, '$');
    snprintf(base, sizeof base, "%.*s", dollar ? (int)(dollar - symbol) : (int)strlen(symbol), symbol);
    OcerzM32Symbol s = { 0 };
    if (!ocerz_m32_describe || !ocerz_m32_describe(base, &s) || !s.kind)
        return 0;
    out->kind = s.kind == 1 ? M32_DB_FN : s.kind == 2 ? M32_DB_DATA : M32_DB_BAD;
    out->name = strdup(base);
    out->host_symbol = strdup(base[0] == '_' ? base + 1 : base);
    out->guest = s.guest ? strdup(s.guest) : NULL;
    out->host = s.host ? strdup(s.host) : NULL;
    out->guest_size = s.guest_size;
    out->host_size = s.host_size;
    out->data_kind = s.data_kind ? strdup(s.data_kind) : NULL;
    out->reason = strdup(s.reason ? s.reason : "");
    out->variant = dollar;
    return 1;
}

void *ocerz_bridge_host_library(const char *install_name) { (void)install_name; return NULL; }
void *ocerz_bridge_host_symbol(const char *install_name, const char *host_sym)
{
    (void)install_name;
    return m32_dlsym(host_sym);
}
void ocerz_bridge_raise(struct OcerzBridgeFrame *outer, const char *lib, const char *sym, const char *sig, const void *fn)
{
    (void)outer; (void)lib; (void)sym; (void)sig; (void)fn;
}
void ocerz_bridge_lower(const struct OcerzBridgeFrame *outer) { (void)outer; }

/* libraries a program may look for by their leaf name in /usr/lib */
int m32_system_library(const char *path)
{
    static const char *const names[] = { "libSystem", "libz", "libiconv", "libobjc", "libbz2", "libcurl", "libxml2",
                                         "libsqlite3", "libncurses", "libcrypto", "libssl", "libexpat" };
    const char *leaf = strrchr(path, '/');
    leaf = leaf ? leaf + 1 : path;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const size_t n = strlen(names[i]);
        if (!strncmp(leaf, names[i], n) && leaf[n] == '.')
            return 1;
    }
    return 0;
}

/* ---- the engine's questions ------------------------------------------------------------------------------------------ */

/* The interpreter and the JIT send every address of the trap window here (android_stubs.c has the weak ones). */
int ocerz_dyldapi_dispatch(struct OcerzVM *vm, OcerzCPU *cpu) { return cpu->mode32 ? m32_trap(vm, cpu) : 0; }

/* The flat 32-bit code segment every i386 program runs in, and those a program makes with i386_set_ldt: a game made with eON
 * gives each of its threads one for what Windows has at %fs (Hearts of Iron III). Descriptors as the processor has them;
 * of each only the base is looked at, when a segment register is loaded with its selector. */
void ocerz_ldt_install(uint32_t sel, uint64_t base, uint32_t limit, uint8_t access, int big, int is_long, int gran)
{
    (void)sel; (void)base; (void)limit; (void)access; (void)big; (void)is_long; (void)gran;
}
enum { LDT_ENTRIES = 8192, LDT_FIRST_FREE = 17 };   /* those below are the system's on a Mac */
static uint64_t g_ldt[LDT_ENTRIES];
static pthread_mutex_t g_ldt_lock = PTHREAD_MUTEX_INITIALIZER;
uint64_t ocerz_ldt_base(uint32_t sel)
{
    if (!m32_active || !(sel & 4))
        return 0;
    const uint64_t d = __atomic_load_n(&g_ldt[(sel & 0xffff) >> 3], __ATOMIC_ACQUIRE);
    return (d >> 16 & 0xffffff) | (d >> 56) << 24;
}
/* i386_set_ldt (5) and i386_get_ldt (6): the first entry or how many there are, or an error's number below zero */
long ocerz_ldt_call(int num, int32_t start, uint64_t descs, int32_t count)
{
    const uint32_t at = (uint32_t)descs;
    long r = start;
    ocerz_lock(&g_ldt_lock);
    if (num == 6) {
        for (r = LDT_ENTRIES; r > 0 && !g_ldt[r - 1];)
            r--;
        for (int32_t i = 0; at && start >= 0 && i < count && start + i < r; i++)
            memcpy(m32_h(at + 8 * (uint32_t)i), &g_ldt[start + i], 8);
    } else if (start == -1 && at && count == 1) {   /* LDT_AUTO_ALLOC */
        for (r = LDT_FIRST_FREE; r < LDT_ENTRIES && g_ldt[r];)
            r++;
        if (r == LDT_ENTRIES)
            r = -ENOMEM;
    } else if (!at && !start && !count) {
        memset(g_ldt, 0, sizeof g_ldt);
    } else if (start < 0 || count <= 0 || start > LDT_ENTRIES - count) {
        r = -EINVAL;
    }
    for (int32_t i = 0; num != 6 && r >= 0 && i < count; i++) {
        uint64_t d = 0;
        if (at)
            memcpy(&d, m32_h(at + 8 * (uint32_t)i), 8);
        __atomic_store_n(&g_ldt[r + i], d, __ATOMIC_RELEASE);
    }
    ocerz_unlock(&g_ldt_lock);
    return r;
}
int ocerz_ldt_is_big(uint32_t sel) { return m32_active && (sel & ~7u) == (M32_CS & ~7u); }
int ocerz_ldt_is_long(uint32_t sel) { (void)sel; return 0; }

/* no leaves so far: they run with the guest's vector registers in place (upstream's src/m32_leaf.c is built without
 * SIMD, and bionic's string functions use it) */
const M32Leaf *m32_leaf_for(uint32_t trap) { (void)trap; return NULL; }
uint64_t m32_leaf_tramp(const M32Leaf *l, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                        uint64_t a6)
{
    (void)l; (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return 0;
}

/* int 0x80 and sysenter: a program that talks to the kernel itself. ENOSYS, with the carry flag, as the kernel says it */
int m32_raw_syscall(struct OcerzVM *vm, OcerzCPU *cpu, int sysenter)
{
    (void)vm; (void)sysenter;
    char what[32];
    snprintf(what, sizeof what, "%u", (unsigned)cpu->gpr[OCERZ_RAX]);
    m32_log_once("a raw system call is not carried over:", what);
    ocerz_flags_materialize(cpu);
    cpu->gpr[OCERZ_RAX] = 78;
    cpu->rflags |= OCERZ_CF;
    return OCERZ_STEP_OK;
}

/* ---- functions of the system that hand out functions --------------------------------------------------------------------- */

/* The program calls what it gets, so it is the trap of that function; one that cannot be crossed is not there. */
static uint32_t function_by_name(uint32_t name)
{
    char sym[256];
    snprintf(sym, sizeof sym, "_%s", name ? (const char *)m32_h(name) : "");
    const uint32_t at = m32_export(NULL, sym);
    const M32Export *const e =
        at - (uint32_t)OCERZ_DYLDAPI_LO < OCERZ_DYLDAPI_HI - OCERZ_DYLDAPI_LO ? m32_export_by_id(at - (uint32_t)OCERZ_DYLDAPI_LO) : NULL;
    return e && (e->kind == M32_EX_BAD || e->kind == M32_EX_UNRESOLVED) ? 0 : at;
}
static int sp_alGetProcAddress(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    m32_ret(cpu, function_by_name(m32_arg(cpu, 0)), 0, 0);
    return OCERZ_STEP_OK;
}
static int sp_alcGetProcAddress(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    m32_ret(cpu, function_by_name(m32_arg(cpu, 1)), 0, 0);
    return OCERZ_STEP_OK;
}
/* libgcc's conversion of the x87's 80-bit number, which lies on the stack */
static int sp_fixunsxfdi(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    const uint64_t mantissa = m32_arg(cpu, 0) | (uint64_t)m32_arg(cpu, 1) << 32;
    const uint32_t sign_exponent = m32_arg(cpu, 2) & 0xffff;
    const int right = 16383 + 63 - (int)(sign_exponent & 0x7fff);
    const uint64_t v = (sign_exponent & 0x8000) || right > 63 ? 0 : right < 0 ? ~0ull : mantissa >> right;
    m32_ret(cpu, (uint32_t)v, (uint32_t)(v >> 32), 0);
    return OCERZ_STEP_OK;
}
/* libm's functions of long double: sixteen bytes on the stack, of which the x87's number has ten. The library computes in
 * double, as the translated x87 does. */
static double long_double(OcerzCPU *cpu, int arg)
{
    const uint64_t mantissa = m32_arg(cpu, arg) | (uint64_t)m32_arg(cpu, arg + 1) << 32;
    const uint32_t se = m32_arg(cpu, arg + 2) & 0xffff;
    const int e = (int)(se & 0x7fff);
    const double v = !mantissa ? 0 : e == 0x7fff ? (mantissa << 1 ? __builtin_nan("") : __builtin_inf()) : ldexp((double)mantissa, e - 16446);
    return se & 0x8000 ? -v : v;
}
static void long_double_out(uint32_t to, double v)
{
    int e = 0;
    const double f = frexp(fabs(v), &e);
    const uint64_t mantissa = isnan(v) ? 3ull << 62 : isinf(v) ? 1ull << 63 : v == 0 ? 0 : (uint64_t)ldexp(f, 64);
    const uint32_t se = (isnan(v) || isinf(v) ? 0x7fff : v == 0 ? 0 : (uint32_t)(e + 16382)) | (signbit(v) ? 0x8000 : 0);
    m32_wr(to, (uint32_t)mantissa);
    m32_wr(to + 4, (uint32_t)(mantissa >> 32));
    m32_wr(to + 8, se);
}
#define SP(name) static int sp_##name(struct OcerzVM *vm, OcerzCPU *cpu)
#define ONE(f) SP(f##l) { (void)vm; m32_ret_st0(cpu, f(long_double(cpu, 0))); return OCERZ_STEP_OK; }
#define TWO(f) SP(f##l) { (void)vm; m32_ret_st0(cpu, f(long_double(cpu, 0), long_double(cpu, 4))); return OCERZ_STEP_OK; }
#define WHOLE(f)                                                                                                        \
    SP(f##l) { (void)vm; m32_ret(cpu, (uint32_t)(int32_t)f(long_double(cpu, 0)), 0, 0); return OCERZ_STEP_OK; }
#define WIDE(f)                                                                                                         \
    SP(f##l)                                                                                                            \
    {                                                                                                                   \
        (void)vm;                                                                                                       \
        const uint64_t v = (uint64_t)f(long_double(cpu, 0));                                                            \
        m32_ret(cpu, (uint32_t)v, (uint32_t)(v >> 32), 0);                                                              \
        return OCERZ_STEP_OK;                                                                                           \
    }
ONE(acos) ONE(acosh) ONE(asin) ONE(asinh) ONE(atan) ONE(atanh) ONE(cbrt) ONE(ceil) ONE(cos) ONE(cosh) ONE(erf) ONE(erfc)
ONE(exp) ONE(exp2) ONE(expm1) ONE(fabs) ONE(floor) ONE(lgamma) ONE(log) ONE(log10) ONE(log1p) ONE(log2) ONE(logb)
ONE(nearbyint) ONE(rint) ONE(round) ONE(sin) ONE(sinh) ONE(sqrt) ONE(tan) ONE(tanh) ONE(tgamma) ONE(trunc)
TWO(atan2) TWO(copysign) TWO(fdim) TWO(fmax) TWO(fmin) TWO(fmod) TWO(hypot) TWO(nextafter) TWO(pow) TWO(remainder)
WHOLE(lrint) WHOLE(lround) WHOLE(ilogb) WIDE(llrint) WIDE(llround)
SP(ldexpl) { (void)vm; m32_ret_st0(cpu, ldexp(long_double(cpu, 0), (int)m32_arg(cpu, 4))); return OCERZ_STEP_OK; }
SP(frexpl)
{
    (void)vm;
    int e = 0;
    const double f = frexp(long_double(cpu, 0), &e);
    m32_wr(m32_arg(cpu, 4), (uint32_t)e);
    m32_ret_st0(cpu, f);
    return OCERZ_STEP_OK;
}
SP(modfl)
{
    (void)vm;
    double whole = 0;
    const double f = modf(long_double(cpu, 0), &whole);
    long_double_out(m32_arg(cpu, 4), whole);
    m32_ret_st0(cpu, f);
    return OCERZ_STEP_OK;
}

/* where a thread's stack begins and how large it is: that of the program, not the one the runtime works on */
static int stack_of(OcerzCPU *cpu, int size)
{
    void *thread = m32_host(m32_arg(cpu, 0));   /* as the runtime names it, which knows the host's thread behind it */
    m32_ret(cpu, size ? (uint32_t)M32_RT(size_t, pthread_get_stacksize_np, (void *))(thread)
                      : (uint32_t)(uintptr_t)M32_RT(void *, pthread_get_stackaddr_np, (void *))(thread), 0, 0);
    return OCERZ_STEP_OK;
}
/* The segment or section by its name, in the load commands of the image whose header that is: Mono's collector finds the
 * static data of each image that way. */
static uint32_t section_at(uint32_t header, uint32_t segment, uint32_t section)
{
    if (!header || !segment || m32_rd(header) != 0xfeedface)
        return 0;
    const char *want = (const char *)m32_h(segment);
    for (uint32_t i = 0, at = header + 28; i < m32_rd(header + 16) && m32_rd(at + 4) >= 8; at += m32_rd(at + 4), i++) {
        if (m32_rd(at) != 1 /* LC_SEGMENT */)
            continue;
        if (!section && !strncmp((const char *)m32_h(at + 8), want, 16))
            return at;
        for (uint32_t k = 0, s = at + 56; section && k < m32_rd(at + 48); k++, s += 68)
            if (!strncmp((const char *)m32_h(s), (const char *)m32_h(section), 16) && !strncmp((const char *)m32_h(s + 16), want, 16))
                return s;
    }
    return 0;
}
static uint32_t main_header(void) { return m32_nimages ? m32_images[0]->base : 0; }
SP(getsectbynamefromheader)
{
    (void)vm;
    m32_ret(cpu, section_at(m32_arg(cpu, 0), m32_arg(cpu, 1), m32_arg(cpu, 2)), 0, 0);
    return OCERZ_STEP_OK;
}
SP(getsectbyname) { (void)vm; m32_ret(cpu, section_at(main_header(), m32_arg(cpu, 0), m32_arg(cpu, 1)), 0, 0); return OCERZ_STEP_OK; }
SP(getsegbyname) { (void)vm; m32_ret(cpu, section_at(main_header(), m32_arg(cpu, 0), 0), 0, 0); return OCERZ_STEP_OK; }

/* A list a Mach call made, in pages of the window: the program reads it and gives it back with vm_deallocate. As a handle it read
 * 0 and the cell's number where the threads should be, so the collector of Dead Bits' Mono stopped none of them. */
static int list_out(OcerzCPU *cpu, int rc, uint32_t *list, uint32_t words, uint32_t at, uint32_t count_at)
{
    const uint32_t bytes = words * 4;
    uint32_t g = 0;
    if (!rc && list) {
        g = m32_map(((uint64_t)bytes + 0x3fff) & ~0x3fffull);
        if (g)
            memcpy(m32_h(g), list, bytes);
        else
            rc = 3;   /* KERN_NO_SPACE */
        M32_RT(int, vm_deallocate, (uint32_t, uint64_t, uint64_t))(0, (uint64_t)(uintptr_t)list, bytes);
    }
    m32_wr(at, g);
    m32_wr(count_at, g ? words : 0);
    m32_ret(cpu, (uint32_t)rc, 0, 0);
    return OCERZ_STEP_OK;
}
SP(task_threads)
{
    (void)vm;
    uint32_t *list = NULL, n = 0;
    const int rc = M32_RT(int, task_threads, (uint32_t, void **, uint32_t *))(m32_arg(cpu, 0), (void **)&list, &n);
    return list_out(cpu, rc, list, n, m32_arg(cpu, 1), m32_arg(cpu, 2));
}
SP(host_processor_info)
{
    (void)vm;
    uint32_t *list = NULL, processors = 0, n = 0;
    const int rc = M32_RT(int, host_processor_info, (uint32_t, int, uint32_t *, uint32_t **, uint32_t *))(
        m32_arg(cpu, 0), (int)m32_arg(cpu, 1), &processors, &list, &n);
    m32_wr(m32_arg(cpu, 2), processors);
    return list_out(cpu, rc, list, n, m32_arg(cpu, 3), m32_arg(cpu, 4));
}

SP(stack_address) { (void)vm; return stack_of(cpu, 0); }
SP(stack_size) { (void)vm; return stack_of(cpu, 1); }

const M32SpecialEntry mlr_m32_specials[] = {
#define E(name) { "_" #name, sp_##name }
    E(acosl), E(acoshl), E(asinl), E(asinhl), E(atanl), E(atanhl), E(cbrtl), E(ceill), E(cosl), E(coshl), E(erfl), E(erfcl),
    E(expl), E(exp2l), E(expm1l), E(fabsl), E(floorl), E(lgammal), E(logl), E(log10l), E(log1pl), E(log2l), E(logbl),
    E(nearbyintl), E(rintl), E(roundl), E(sinl), E(sinhl), E(sqrtl), E(tanl), E(tanhl), E(tgammal), E(truncl), E(atan2l),
    E(copysignl), E(fdiml), E(fmaxl), E(fminl), E(fmodl), E(hypotl), E(nextafterl), E(powl), E(remainderl), E(lrintl),
    E(lroundl), E(ilogbl), E(llrintl), E(llroundl), E(ldexpl), E(frexpl), E(modfl),
    E(getsectbynamefromheader), E(getsectbyname), E(getsegbyname), E(task_threads), E(host_processor_info),
    { "_scalbnl", sp_ldexpl },
    { "_scalblnl", sp_ldexpl },
    { "_pthread_get_stackaddr_np", sp_stack_address },
    { "_pthread_get_stacksize_np", sp_stack_size },
    { "___fixunsxfdi", sp_fixunsxfdi },
    { "_alGetProcAddress", sp_alGetProcAddress },
    { "_alcGetProcAddress", sp_alcGetProcAddress },
    { NULL, NULL },
};

/* ---- upstream's parts that are not carried over ------------------------------------------------------------------------ */

#define NONE(table) const M32SpecialEntry table[] = { { NULL, NULL } }
NONE(m32_atsu_specials);
NONE(m32_qd_specials);
NONE(m32_agl_specials);
NONE(m32_carbon_specials);
NONE(m32_controls_specials);
NONE(m32_cg_specials);
NONE(m32_iokit_specials);
NONE(m32_cl_specials);

M32Special m32_carbon_special(const char *symbol) { (void)symbol; return NULL; }
void *m32_carbon_wrap(const char *symbol, void *fn) { (void)symbol; return fn; }
int m32_dyld_entry(struct OcerzVM *vm, OcerzCPU *cpu) { (void)vm; (void)cpu; return OCERZ_STEP_FATAL; }


/* ---- calls into the runtime -------------------------------------------------------------------------------------------- */

/* Upstream catches what an Objective-C method throws around each call (src/m32_catch.m). Here an exception goes through
 * these frames to the runtime's own handler; a program's @catch around a call of the system does not see it yet. */
int m32_call_native_catching(const void *fn, const uint64_t *x, const uint64_t *v, const uint64_t *stack,
                             uint64_t stackbytes, void *x8, uint64_t *out_x, uint64_t *out_v, void **exception)
{
    *exception = NULL;
    ocerz_abi_call_native(fn, x, v, stack, stackbytes, x8, out_x, out_v);
    return 1;
}
void m32_describe_exception(void *exception, char *buf, unsigned long size) { snprintf(buf, size, "exception %p", exception); }

/* The program ends itself: abort(), a signal it has no handler for, something of it that cannot be gone on from. The
 * reason has been logged by who calls. */
void ocerz_vm_request_exit(OcerzVM *vm, int code)
{
    vm->exit_code = code;
    vm->exited = 1;
    ocerz_mlr_logf("m32: the program is ended, code %d", code);
    fflush(NULL);
    abort();
}
/* ---- reports ----------------------------------------------------------------------------------------------------------- */

/* Both are called in signal handlers: nothing is allocated and no lock taken; m32_images only grows. */
int ocerz_m32_calls(void *ctx, uint32_t gpr[8], uint32_t *eip, int max)
{
    uint64_t at = 0, wide[16];
    if (!m32_active || max < 1 || !ocerz_guest_state(ctx, &at, wide))
        return 0;
    for (int i = 0; i < 8; i++)
        gpr[i] = (uint32_t)wide[i];
    int n = 0;
    void *level = ocerz_level32();
    eip[n++] = (uint32_t)at;
    /* the frames of functions that keep one; those of others are missing from the list */
    for (uint32_t bp = gpr[OCERZ_RBP]; n < max && !(bp & 3) && ocerz_addr_readable(bp) && ocerz_addr_readable(bp + 7);) {
        const uint32_t next = m32_rd(bp), back = m32_rd(bp + 4);
        if (back < 0x1000)
            break;
        eip[n++] = back;
        uint32_t outer[9];
        if (back == M32_TRAP(M32_ID_SENTINEL) && n < max && level && (level = ocerz_level32_outer(level, outer))) {
            eip[n++] = outer[8];   /* the function whose call of the runtime led to this one */
            bp = outer[4];
            continue;
        }
        if (next <= bp)
            break;
        bp = next;
    }
    return n;
}

uint32_t ocerz_m32_address(void *host) { return m32_active ? m32_handle(host) : 0; }
void *ocerz_m32_object(uint32_t guest) { return m32_active ? m32_host(guest) : NULL; }

void ocerz_m32_name(uint32_t at, char *out, size_t n)
{
    if (at - (uint32_t)OCERZ_DYLDAPI_LO < OCERZ_DYLDAPI_HI - OCERZ_DYLDAPI_LO) {
        const uint32_t id = at - (uint32_t)OCERZ_DYLDAPI_LO;
        const M32Export *const e = id >= M32_ID_FIRST && id < M32_ID_LIMIT ? m32_export_by_id(id) : NULL;
        snprintf(out, n, "%s", e && e->name ? e->name : id == M32_ID_SENTINEL ? "called by the runtime" : "the runtime");
        return;
    }
    for (int i = 0; i < m32_nimages; i++) {
        const M32Image *const img = m32_images[i];
        if (!img || at < img->lo || at >= img->hi)
            continue;
        const char *const leaf = strrchr(img->path, '/');
        snprintf(out, n, "%s+0x%x", leaf ? leaf + 1 : img->path, (unsigned)(at - img->base));
        return;
    }
    snprintf(out, n, "0x%x", (unsigned)at);
}

int ocerz_m32_initializer(char *out, size_t n)
{
    const M32Image *const img = m32_init_image;
    if (!m32_active || !img)
        return 0;
    const char *const leaf = strrchr(img->path, '/');
    snprintf(out, n, "initializer %d of %s at 0x%x", m32_init_number, leaf ? leaf + 1 : img->path, (unsigned)m32_init_at);
    return 1;
}

/* ---- the start ------------------------------------------------------------------------------------------------------- */

/* The program as its file has it, for one that ends before its main(): segments with their protections and flags, the load
 * commands by number, where it begins, and whose initializers run, in their order. Metro Last Light's first initializer leads
 * into bytes that are no code (2027-01-01); what should have run before it stands here. */
void mlr_m32_describe(const M32Image *img)
{
    char segments[900] = "", commands[500] = "", order_text[900] = "";
    size_t s = 0, c = 0, o = 0;
#define PUT(to, n, ...) do { if (n < sizeof to) n += (size_t)snprintf(to + n, sizeof to - n, __VA_ARGS__); } while (0)
    const uint8_t *const f = img->file;
#define WORD(at) ((uint32_t)(at)[0] | (uint32_t)(at)[1] << 8 | (uint32_t)(at)[2] << 16 | (uint32_t)(at)[3] << 24)
    const uint8_t *lc = f + 28, *const end = lc + WORD(f + 20);
    for (uint32_t i = 0; i < WORD(f + 16) && lc + 8 <= end && WORD(lc + 4) >= 8 && lc + WORD(lc + 4) <= end; lc += WORD(lc + 4), i++) {
        if (WORD(lc) == 1 /* LC_SEGMENT */)
            PUT(segments, s, " %.16s %x+%x file %x+%x prot %x/%x flags %x;", (const char *)lc + 8, WORD(lc + 24), WORD(lc + 28), WORD(lc + 32),
                WORD(lc + 36), WORD(lc + 44), WORD(lc + 40), WORD(lc + 52));
        else
            PUT(commands, c, " %x", WORD(lc) & 0x7fffffff);
    }
#undef WORD
    static M32Image *order[M32_MAX_IMAGES];
    for (int i = 0, n = m32_dep_order(0, order); i < n; i++) {
        uint32_t count = 0, first = 0;
        for (int k = 0; k < order[i]->nsect; k++) {
            const M32Sect *const t = &order[i]->sect[k];
            if ((t->flags & 0xff) != 9 /* S_MOD_INIT_FUNC_POINTERS */ || t->size < 4)
                continue;
            if (!count)
                first = m32_rd(t->addr + (uint32_t)order[i]->slide);
            count += t->size / 4;
        }
        const char *const leaf = strrchr(order[i]->path, '/');
        if (count)
            PUT(order_text, o, " %s %u (0x%x)", leaf ? leaf + 1 : order[i]->path, count, first);
    }
#undef PUT
    ocerz_mlr_logf("m32: the program:%s", segments);
    ocerz_mlr_logf("m32: it begins at 0x%x; other load commands (hex):%s; initializers, in their order:%s", img->entry_main ? img->entry_main : img->entry_thread,
                   commands, *order_text ? order_text : " none");
}

/* ---- the program in place, before any of its code runs ------------------------------------------------------------------ */

void (*ocerz_m32_loaded)(void);
static const M32Image *the_program;

void mlr_m32_in_place(const M32Image *img)
{
    the_program = img;
    if (ocerz_m32_loaded)
        ocerz_m32_loaded();
}

void *ocerz_m32_program_symbol(const char *symbol)
{
    const M32Image *const img = the_program;
    const size_t entry = 12, n = strlen(symbol) + 1;
    if (!img || img->symoff > img->flen || (img->flen - img->symoff) / entry < img->nsyms || img->stroff > img->flen ||
        img->flen - img->stroff < img->strsize)
        return NULL;
    const char *const names = (const char *)img->file + img->stroff;
    for (uint32_t i = 0; i < img->nsyms; i++) {
        const uint8_t *const at = img->file + img->symoff + entry * i;
        uint32_t name, value;
        memcpy(&name, at, 4);
        memcpy(&value, at + 8, 4);
        if ((at[4] & 0xe0) /* N_STAB */ || (at[4] & 0x0e) != 0x0e /* N_SECT */)
            continue;
        if (name < img->strsize && img->strsize - name >= n && !memcmp(names + name, symbol, n))
            return m32_h(value + (uint32_t)img->slide);
    }
    return NULL;
}

int ocerz_m32_keep_order(const char *prefix)
{
    enum { MOST = 128 };
    const M32Image *const img = the_program;
    const size_t entry = 12, n = strlen(prefix);
    uint32_t from[MOST], to[MOST];
    uint8_t section[MOST];
    int found = 0, kept = 0;
    if (!img || !n || img->symoff > img->flen || (img->flen - img->symoff) / entry < img->nsyms || img->stroff > img->flen ||
        img->flen - img->stroff < img->strsize)
        return 0;
    const char *const names = (const char *)img->file + img->stroff;
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < img->nsyms; i++) {
            const uint8_t *const at = img->file + img->symoff + entry * i;
            uint32_t name, value;
            memcpy(&name, at, 4);
            memcpy(&value, at + 8, 4);
            if ((at[4] & 0xe0) /* N_STAB */ || (at[4] & 0x0e) != 0x0e /* N_SECT */)
                continue;
            if (pass) {   /* a function ends where the next one of its section begins */
                for (int k = 0; k < found; k++)
                    if (at[5] == section[k] && value > from[k] && value < to[k])
                        to[k] = value;
            } else if (found < MOST && name < img->strsize && img->strsize - name > n && !memcmp(names + name, prefix, n)) {
                from[found] = value;
                to[found] = value + 0x4000;
                section[found++] = at[5];
            }
        }
    }
    for (int k = 0; k < found; k++)
        kept += ocerz_order_kept_at((uint64_t)from[k] + (uint32_t)img->slide, (uint64_t)to[k] + (uint32_t)img->slide);
    return kept;
}

int ocerz_m32_blank_text(const char *text)
{
    const M32Image *const img = the_program;
    const size_t n = strlen(text);
    int found = 0;
    if (!img || !n)
        return 0;
    for (int k = 0; k < img->nsect; k++) {
        const M32Sect *const t = &img->sect[k];
        if ((t->flags & 0xff) != 2 /* S_CSTRING_LITERALS */)
            continue;
        const uint32_t from = t->addr + (uint32_t)img->slide;
        for (uint32_t at = 0; at < t->size;) {
            char *const here = m32_h(from + at);
            const size_t length = strnlen(here, t->size - at);
            if (length == n && !memcmp(here, text, n)) {
                const uint32_t page = (from + at) & ~0xfffu;
                int rights = PROT_READ;
                for (int i = 0; i < img->nseg; i++)
                    if (t->addr - img->seg[i].vmaddr < img->seg[i].vmsize)
                        rights = (int)(img->seg[i].initprot & 7);
                ocerz_protect(page, 0x1000, PROT_READ | PROT_WRITE);
                *here = 0;
                ocerz_protect(page, 0x1000, rights);
                found++;
            }
            at += (uint32_t)length + 1;
        }
    }
    return found;
}

int ocerz_m32_guest_address(uint64_t host, uint32_t *guest)
{
    if (!m32_active || host - ocerz_guest_base >= M32_WINDOW)
        return 0;
    *guest = (uint32_t)(host - ocerz_guest_base);
    return 1;
}

/* a fault's signal as the host numbers it, in the program's numbers: only the bus error has another one */
static int darwin_signal(int sig) { return sig == 7 ? 10 : sig; }
static int handles(int sig) { return m32_guest_handles(darwin_signal(sig)); }
static int fault(struct OcerzCPU *cpu, int sig, uint64_t addr, int code, uint32_t err)
{
    return m32_signal_fault(cpu, darwin_signal(sig), addr, code, err);
}

/*
 * The kernel's page at 0xffff0000, which libraries read by address: zlib asks it what the processor can do (Deponia's
 * libz.1.dylib crashed there). Offsets and bits as the kernel's sources have them. The routines that lay behind the data
 * until 10.6 (memcpy, spin locks) were libSystem's alone to call, and libSystem is ours. m32.c calls this when the window is
 * there and its top closed.
 */
#define COMMON_PAGE 0xffff0000u
void mlr_m32_common_page(void)
{
    enum { MMX = 1, SSE = 2, SSE2 = 4, SSE3 = 8, CACHE_64 = 0x20, SSSE3 = 0x100, BITS_64 = 0x200, SSE4_1 = 0x400, SSE4_2 = 0x800 };
    if (ocerz_map_fixed(COMMON_PAGE, 0x4000, PROT_READ | PROT_WRITE) != OCERZ_OK)
        return;
    int (*const ask)(const char *, void *, size_t *, void *, size_t) =
        (int (*)(const char *, void *, size_t *, void *, size_t))m32_rt("_sysctlbyname");
    int processors = 0;
    uint64_t memory = 0;
    size_t n = sizeof processors;
    if (ask("hw.logicalcpu_max", &processors, &n, NULL, 0) != 0 || processors < 1 || processors > 255)
        processors = 1;
    n = sizeof memory;
    if (ask("hw.memsize", &memory, &n, NULL, 0) != 0)
        memory = 1ull << 32;
    const uint32_t can = MMX | SSE | SSE2 | SSE3 | CACHE_64 | SSSE3 | BITS_64 | SSE4_1 | SSE4_2 | (uint32_t)processors << 16;
    uint8_t *const page = m32_h(COMMON_PAGE);
    memcpy(page, "commpage 32-bit", 16);
    memcpy(page + 0x10, &(uint64_t){ can }, 8);
    memcpy(page + 0x1e, &(uint16_t){ 14 }, 2);   /* the page's version */
    memcpy(page + 0x20, &can, 4);
    memcpy(page + 0x26, &(uint16_t){ 64 }, 2);   /* a cache line */
    page[0x34] = page[0x35] = page[0x36] = (uint8_t)processors;
    memcpy(page + 0x38, &memory, 8);
    ocerz_protect(COMMON_PAGE, 0x4000, PROT_READ);
}

int ocerz_m32_main(const char *path, int argc, char **argv, char **envp)
{
    OcerzVM *vm = ocerz_vm_process();
    if (!vm || !ocerz_m32_symbol)
        return 70;
    ocerz_guest_handles = handles;
    ocerz_guest_fault = fault;
    const int code = m32_run(vm, path, argc, argv, envp);
    return m32_started || vm->exited ? code : OCERZ_M32_NOT_STARTED;
}
