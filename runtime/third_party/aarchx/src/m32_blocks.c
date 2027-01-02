/*
 * i386 guest blocks and host blocks (include/ocerz/m32_objc.h).
 *
 * An i386 block is {isa, flags, reserved, invoke, descriptor}; its descriptor {reserved, size, [copy, dispose],
 * [signature]}.  A guest block crossing to the host becomes a global host block (never copied or freed by the host)
 * whose invoke is a callback slot into the guest invoke, aliased to the guest block so the invoke's first argument
 * converts back to it.  A guest stack block is first copied to the guest heap, as Block_copy would, because the host
 * may run it after the frame that made it is gone (dispatch_async).  _Block_copy and friends run here on the i386
 * layout, calling the block's own copy/dispose helpers in the guest.
 *
 * Machlator: the references are counted as in libclosure. A block given to a C function (dispatch_async, qsort_b) crosses as
 * a counted host block for that call, m32_block_lend: what the function keeps of it, it copies, and with the last reference
 * the guest's copy goes too. Only the blocks that cross as objects, in messages, stay for good as before, and the guest's
 * copy behind such a one keeps a reference of its own.
 */
#include "ocerz/m32_objc_host.h"   /* Machlator: our runtime in place of macOS's */

#include "ocerz/interp.h"
#include "ocerz/m32_objc.h"
#include "ocerz/vm.h"

#define BLOCK_REFCOUNT_MASK 0xfffe
#define BLOCK_NEEDS_FREE (1 << 24)
#define BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define BLOCK_IS_GLOBAL (1 << 28)
#define BLOCK_HAS_SIGNATURE (1 << 30)
#define BLOCK_FIELD_IS_OBJECT 3
#define BLOCK_FIELD_IS_BLOCK 7
#define BLOCK_FIELD_IS_BYREF 8
#define BLOCK_BYREF_CALLER 128

typedef struct HostDesc { unsigned long reserved, size; void *copy, *dispose; const char *signature; } HostDesc;
typedef struct HostBlock { void *isa; int flags, reserved; void *invoke; HostDesc *desc; } HostBlock;

static uint32_t isa_of(const char *name) { return m32_export("/usr/lib/libSystem.B.dylib", name); }
static uint32_t stack_isa(void) { static uint32_t a; if (!a) a = isa_of("__NSConcreteStackBlock"); return a; }
static uint32_t global_isa(void) { static uint32_t a; if (!a) a = isa_of("__NSConcreteGlobalBlock"); return a; }
static uint32_t malloc_isa(void) { static uint32_t a; if (!a) a = m32_static_alloc(16, 4); return a; }

/* Machlator: the references in the flags of a block or of a __block variable, two for each; all bits set: for ever */
static void count_up(uint32_t at)
{
    uint32_t *p = (uint32_t *)m32_h(at), old = __atomic_load_n(p, __ATOMIC_RELAXED);
    while ((old & BLOCK_REFCOUNT_MASK) != BLOCK_REFCOUNT_MASK &&
           !__atomic_compare_exchange_n(p, &old, old + 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {}
}
static int count_down(uint32_t at)   /* 1: that was the last one */
{
    uint32_t *p = (uint32_t *)m32_h(at), old = __atomic_load_n(p, __ATOMIC_RELAXED);
    while ((old & BLOCK_REFCOUNT_MASK) != BLOCK_REFCOUNT_MASK && (old & BLOCK_REFCOUNT_MASK) != 0)
        if (__atomic_compare_exchange_n(p, &old, old - 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return (old & BLOCK_REFCOUNT_MASK) == 2;
    return 0;
}

static uint32_t desc_signature(uint32_t blk)
{
    uint32_t flags = m32_rd(blk + 4), d = m32_rd(blk + 16);
    if (!(flags & BLOCK_HAS_SIGNATURE) || !d)
        return 0;
    return m32_rd(d + ((flags & BLOCK_HAS_COPY_DISPOSE) ? 16 : 8));
}

/* the guest's Block_copy: a stack block moves to the guest heap, a heap block gains a reference */
static uint32_t block_copy(uint32_t blk)
{
    if (!blk)
        return 0;
    uint32_t isa = m32_rd(blk), flags = m32_rd(blk + 4);
    if (isa == global_isa() || (flags & BLOCK_IS_GLOBAL))
        return blk;
    if (flags & BLOCK_NEEDS_FREE) {
        count_up(blk + 4);
        return blk;
    }
    uint32_t d = m32_rd(blk + 16), size = d ? m32_rd(d + 4) : 20;
    uint32_t heap = m32_malloc(size < 20 ? 20 : size);
    memcpy(m32_h(heap), m32_h(blk), size);
    m32_wr(heap, malloc_isa());
    m32_wr(heap + 4, (flags & ~BLOCK_REFCOUNT_MASK) | BLOCK_NEEDS_FREE | 2);
    if ((flags & BLOCK_HAS_COPY_DISPOSE) && d && m32_rd(d + 8)) {
        uint32_t args[2] = { heap, blk };
        m32_call(ocerz_vm_process(), m32_rd(d + 8), args, 2, NULL, NULL);
    }
    return heap;
}

/* Machlator: one reference less; with the last one what the block holds goes first, by its own helper */
static void block_release(uint32_t blk)
{
    struct OcerzVM *vm = ocerz_vm_process();
    if (!blk || m32_is_handle(blk) || !vm || vm->exited)
        return;
    uint32_t flags = m32_rd(blk + 4), d = m32_rd(blk + 16);
    if ((flags & BLOCK_IS_GLOBAL) || !(flags & BLOCK_NEEDS_FREE) || !count_down(blk + 4))
        return;
    if ((flags & BLOCK_HAS_COPY_DISPOSE) && d && m32_rd(d + 12))
        m32_call(vm, m32_rd(d + 12), &blk, 1, NULL, NULL);
    m32_free(blk);
}

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   /* Machlator: ocerz_lock */

int m32_is_guest_block(uint32_t g)
{
    if (!g || m32_is_handle(g))
        return 0;
    if (g < 0x1000 || g & 3)   /* Machlator: anything may be asked about here */
        return 0;
    uint32_t isa = m32_rd(g);
    return isa == stack_isa() || isa == global_isa() || isa == malloc_isa();
}

/* the host function that runs the guest block; *signature: the block's own, 0 for none */
static void *host_invoke(uint32_t blk, const char *guest_sig, const char *host_sig, uint32_t *signature)
{
    char gn[512];
    uint32_t sig = *signature = desc_signature(blk);
    const char *gnote = NULL;
    if (sig && !m32_encoding_notation((const char *)m32_h(sig), 1, gn, sizeof gn))
        gnote = gn;
    else
        gnote = guest_sig ? guest_sig : "v(k)";
    if (!guest_sig && !sig)
        m32_log_once("a guest block with no signature crosses as void(^)(void):", "block");
    const char *hnote = host_sig && !sig ? host_sig : gnote;   /* the same letters: the widths follow the side */
    void *invoke = m32_callback(m32_rd(blk + 12), gnote, hnote);
    if (!invoke) {
        char why[200];
        snprintf(why, sizeof why, "invoke %#x isa %#x flags %#x %s / %s", m32_rd(blk + 12), m32_rd(blk), m32_rd(blk + 4),
                 gnote, hnote);
        m32_log_once("a guest block has no callback:", why);
    }
    return invoke;
}

/* Machlator: what a C function gets for a guest's stack or heap block. The host counts on it as on any heap block of its own,
 * and the last release gives up the reference to the guest's. */
typedef struct LentBlock { HostBlock b; HostDesc d; uint32_t guest; } LentBlock;
static void lent_copy(void *to, void *from) { (void)to, (void)from; }   /* a heap block is counted, not copied */
static void lent_dispose(void *b) { block_release(((LentBlock *)b)->guest); }

/* *give_back: to be released when the call is over, or NULL */
void *m32_block_lend(uint32_t blk, const char *guest_sig, const char *host_sig, void **give_back)
{
    *give_back = NULL;
    const uint32_t isa = m32_is_guest_block(blk) ? m32_rd(blk) : 0;
    if ((isa != stack_isa() && isa != malloc_isa()) || m32_host(blk) != m32_h(blk))
        return m32_block_to_host(blk, guest_sig, host_sig);
    uint32_t sig;
    void *invoke = host_invoke(blk, guest_sig, host_sig, &sig);
    LentBlock *l = invoke ? calloc(1, sizeof *l) : NULL;
    if (!l)
        return NULL;
    static void *heap_isa;
    if (!heap_isa)
        heap_isa = m32rt_sym("_NSConcreteMallocBlock");
    l->guest = block_copy(blk);
    l->b = (HostBlock){ heap_isa, BLOCK_NEEDS_FREE | BLOCK_HAS_COPY_DISPOSE | (sig ? BLOCK_HAS_SIGNATURE : 0) | 2, 0, invoke, &l->d };
    l->d = (HostDesc){ 0, sizeof *l, (void *)lent_copy, (void *)lent_dispose, sig ? (const char *)m32_h(sig) : NULL };
    return *give_back = l;
}

void *m32_block_to_host(uint32_t blk, const char *guest_sig, const char *host_sig)
{
    if (!blk)
        return NULL;
    if (m32_is_handle(blk) || m32_host(blk) != m32_h(blk)) {
        if (!m32_host(blk))
            m32_log_once("a guest block's alias is NULL:", "m32_block_to_host");
        return m32_host(blk);   /* a host block, or one already crossed */
    }
    uint32_t sig;
    void *invoke = host_invoke(blk, guest_sig, host_sig, &sig);
    if (!invoke)
        return NULL;
    if (m32_is_guest_block(blk))
        blk = block_copy(blk);   /* Machlator: a heap block as well: this reference stays, so the address is never another block's */
    HostBlock *h = calloc(1, sizeof *h);
    HostDesc *d = calloc(1, sizeof *d);
    static void *global_host_isa;
    if (!global_host_isa)
        global_host_isa = m32rt_sym("_NSConcreteGlobalBlock");
    d->size = sizeof *h;
    d->signature = sig ? strdup((const char *)m32_h(sig)) : NULL;
    h->isa = global_host_isa;
    h->flags = BLOCK_IS_GLOBAL | (sig ? BLOCK_HAS_SIGNATURE : 0);
    h->invoke = invoke;
    h->desc = d;
    ocerz_lock(&g_lock);
    m32_alias(blk, h);
    ocerz_unlock(&g_lock);
    return h;
}

/* a host block handed to the guest: a window block whose invoke calls the host block's */
uint32_t m32_block_to_guest(void *hb)
{
    if (!hb)
        return 0;
    uint32_t g = m32_handle_twin_lookup(hb);
    if (g)
        return g;
    const HostDesc *own = ((HostBlock *)hb)->desc;   /* Machlator: a lent one is asked for by its own invoke */
    if ((((HostBlock *)hb)->flags & BLOCK_HAS_COPY_DISPOSE) && own && own->dispose == (void *)lent_dispose)
        return ((LentBlock *)hb)->guest;
    static const char *(*sigf)(void *);
    if (!sigf)
        sigf = (const char *(*)(void *))m32rt_sym("_Block_signature");
    const char *enc = sigf ? sigf(hb) : NULL;
    char gn[512], hn[512];
    if (!enc || m32_encoding_notation(enc, 0, hn, sizeof hn)) {
        m32_log_once("a host block with no usable signature reaches the guest as void(^)(void):", "block");
        snprintf(hn, sizeof hn, "v(k)");
    }
    snprintf(gn, sizeof gn, "%s", hn);
    uint32_t blk = m32_static_alloc(20, 4);
    m32_wr(blk, global_isa());
    m32_wr(blk + 4, BLOCK_IS_GLOBAL);
    m32_wr(blk + 12, m32_export_hostfn(((HostBlock *)hb)->invoke, gn, hn));
    m32_alias(blk, hb);
    return blk;
}

#define RET(v) do { m32_ret(cpu, (uint32_t)(v), 0, 0); return OCERZ_STEP_OK; } while (0)

static int sp_Block_copy(struct OcerzVM *vm, OcerzCPU *cpu)
{
    uint32_t b = m32_arg(cpu, 0);
    RET(m32_is_handle(b) ? b : block_copy(b));   /* a host block is a handle here, or a global one (m32_block_to_guest) */
}

static int sp_Block_release(struct OcerzVM *vm, OcerzCPU *cpu)
{
    block_release(m32_arg(cpu, 0));
    RET(0);
}

/* _Block_object_assign(dst, src, flags): what a block's copy helper does per captured variable */
static int sp_Block_object_assign(struct OcerzVM *vm, OcerzCPU *cpu)
{
    uint32_t dst = m32_arg(cpu, 0), src = m32_arg(cpu, 1), flags = m32_arg(cpu, 2);
    if (flags & BLOCK_BYREF_CALLER) {   /* a __block variable's own copy helper: the value is assigned as is (libclosure) */
        m32_wr(dst, src);
        RET(0);
    }
    switch (flags & 0x1f) {
    case BLOCK_FIELD_IS_OBJECT: {
        void *h = m32_objc_to_host(src);
        if (h)
            ((void *(*)(void *, SEL))M32_MSGSEND)(h, sel_registerName("retain"));
        m32_wr(dst, src);
        break;
    }
    case BLOCK_FIELD_IS_BLOCK:
        m32_wr(dst, m32_is_handle(src) ? src : block_copy(src));
        break;
    case BLOCK_FIELD_IS_BYREF: {   /* {isa, forwarding, flags, size, [keep, destroy], vars} */
        uint32_t fwd = m32_rd(src + 4);
        if (m32_rd(fwd + 8) & BLOCK_REFCOUNT_MASK) {          /* already on the heap */
            count_up(fwd + 8);
            m32_wr(dst, fwd);
            break;
        }
        uint32_t size = m32_rd(src + 12), bflags = m32_rd(src + 8);
        uint32_t heap = m32_malloc(size < 16 ? 16 : size);
        memcpy(m32_h(heap), m32_h(src), size);
        m32_wr(heap + 8, bflags | BLOCK_NEEDS_FREE | 4);   /* the block's reference, and that of the frame it was made in */
        m32_wr(heap + 4, heap);
        m32_wr(src + 4, heap);
        if ((bflags & BLOCK_HAS_COPY_DISPOSE) && m32_rd(src + 16)) {
            uint32_t args[2] = { heap, src };
            m32_call(vm, m32_rd(src + 16), args, 2, NULL, NULL);
        }
        m32_wr(dst, heap);
        break;
    }
    default:
        m32_wr(dst, src);
    }
    RET(0);
}

/* _Block_object_dispose(object, flags): what a block's dispose helper does for each, and a function that made a __block
 * variable when it is left */
static int sp_Block_object_dispose(struct OcerzVM *vm, OcerzCPU *cpu)
{
    uint32_t what = m32_arg(cpu, 0), flags = m32_arg(cpu, 1);
    if (!what || (flags & BLOCK_BYREF_CALLER))   /* assigned without a reference, see above */
        RET(0);
    switch (flags & 0x1f) {
    case BLOCK_FIELD_IS_OBJECT: {
        void *h = m32_objc_to_host(what);
        if (h)
            ((void *(*)(void *, SEL))M32_MSGSEND)(h, sel_registerName("release"));
        break;
    }
    case BLOCK_FIELD_IS_BLOCK:
        block_release(what);
        break;
    case BLOCK_FIELD_IS_BYREF: {
        uint32_t var = m32_rd(what + 4), bflags = m32_rd(var + 8);
        if (!(bflags & BLOCK_NEEDS_FREE) || !count_down(var + 8))
            break;
        if ((bflags & BLOCK_HAS_COPY_DISPOSE) && m32_rd(var + 20))
            m32_call(vm, m32_rd(var + 20), &var, 1, NULL, NULL);
        m32_free(var);
        break;
    }
    }
    RET(0);
}

const M32SpecialEntry m32_block_specials[] = {
    { "__Block_copy", sp_Block_copy }, { "__Block_release", sp_Block_release },
    { "__Block_object_assign", sp_Block_object_assign }, { "__Block_object_dispose", sp_Block_object_dispose },
    { NULL, NULL }
};
