/*
 * Mapped OpenGL buffers for i386 guests (include/ocerz/m32.h).
 *
 * glMapBuffer hands back driver memory far outside the guest's 4 GB window, so a guest could never write its vertices
 * there (handed a handle instead, the writes went nowhere and every 3D draw came out empty).  A mapping gets a shadow
 * in the guest heap instead: flushed ranges (glFlushMappedBufferRange[APPLE]) are copied out as they are flushed, and
 * at unmap the whole shadow is copied out unless the guest flushed ranges itself (it is then in explicit-flush mode and
 * has said what it wrote).  A shadow is kept per (share group, buffer) for the next mapping.
 *
 * A shadow is the buffer's mirror once it has been mapped through it: what the buffer holds is what the guest last
 * wrote there, or undefined after glBufferData without data (the orphaning a game does before refilling a dynamic
 * buffer).  Mapping it again copies nothing in, and maps ask the driver nothing either: the buffer's size is the
 * shadow's.  Both cost Left 4 Dead 2's render thread about half its time: the copy of the whole buffer in at each map,
 * and glGetBufferParameteriv, which on Apple's multithreaded engine waits for every queued command to run first.
 * glBufferData with data and glBufferSubData keep the mirror true; anything else that writes a buffer (a pixel pack,
 * transform feedback, glCopyBufferSubData) does not go through m32, so only array and element array buffers are
 * mirrored and a buffer bound elsewhere is copied in at every map.
 *
 * Machlator: a range (glMapBufferRange) lies at its own place in a copy of the whole buffer and is mirrored like the
 * rest: the driver's memory is uncached on a phone, reading it back is what costs.  Borderlands maps 500 ranges a frame.
 * The copies are found by buffer, eight to a set; the one not used for longest goes.  (Up to 0.6.97 the first slot not
 * mapped was taken over, an empty one or not: with two buffers in turns neither copy was ever there again.)
 *
 * Machlator: of a large copy only the pages the guest wrote go to the driver.  An engine made for Direct3D maps a whole
 * vertex buffer to put one mesh into it, 480 times a frame in BioShock Infinite, and with every one of them copied whole
 * the thread that draws needed 110 ms.  Such a copy has pages of its own, and they are closed (read-only) until the guest
 * writes there.  The fault opens the page and notes it (m32_gl_written), the unmap copies what is noted and closes it
 * again.  A page that is not noted holds nothing the driver does not have.  The page opened last stays open and noted: the
 * next mesh usually goes on in it.
 */
#include "ocerz/m32_host.h"   /* Machlator: the runtime's C library in place of macOS's */

#include "ocerz/bridge.h"
#include "ocerz/interp.h"
#include "ocerz/m32.h"

#define GL_LIB "/System/Library/Frameworks/OpenGL.framework/Versions/A/OpenGL"

typedef struct Shadow {
    void *group;
    uint32_t buffer, guest, cap;   /* the guest copy and its capacity */
    uint8_t *host;                 /* while mapped: the driver's pointer to the mapped range */
    uint32_t at, size;             /* the mapped range in the guest copy */
    uint32_t bufsize;              /* the buffer's size (0: not known) */
    uint32_t used;                 /* g_clock when it was last mapped */
    uint8_t flushed, write;        /* whether the guest flushed any part of the range; whether it may write there */
    uint8_t mirror, undefined;     /* the copy is the buffer's mirror; the buffer holds nothing yet, so any copy would be */
    uint8_t own;                   /* Machlator: the copy has pages of its own, closed but for those noted */
    uint32_t next, step;           /* where the pages opened last while it is mapped end, and how much that was */
    uint32_t kept;                 /* the page left open by the last unmap */
} Shadow;
#define SHADOW_SETS 128            /* a power of two: set_of */
#define SHADOW_WAYS 8
#define COPIES_MOST (64u << 20)    /* of the guest's window, for all copies that are not mapped */
#define COPIES_ROOMY (192u << 20)  /* the same while the window has more than ROOMY left */
#define ROOMY (1280ull << 20)
#define OWN_LEAST (64u << 10)      /* a copy of this size has pages of its own: below it, copying costs less than a fault */
/* a larger buffer's range gets a copy of its own size, which mirrors nothing */
#define WHOLE_MOST (whole_copies() ? 4u << 20 : 16u << 20)
static Shadow g_shadows[SHADOW_SETS * SHADOW_WAYS];
static uint32_t g_clock, g_copies; /* g_copies: bytes of all guest copies */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   /* Machlator: ocerz_lock */

/* ---- Machlator: the pages of the large copies ---- */

static uint16_t g_copy_at[M32_WINDOW >> 14];   /* by 16 KB of the window: whose copy is there, its place in g_shadows + 1 */
static uint64_t g_noted[M32_WINDOW >> 18];     /* a bit for each 4 KB of the window: open, and to be copied out */
static uint32_t g_own;                         /* how many copies have pages of their own */
static uint64_t g_counts[5];                   /* mappings written to, their bytes, bytes copied out, pages' faults, ns of copying */

static void count(int which, uint64_t n) { __atomic_fetch_add(&g_counts[which], n, __ATOMIC_RELAXED); }
/* the sums so far, for the log */
void ocerz_m32_gl_counts(uint64_t out[5])
{
    for (int i = 0; i < 5; i++)
        out[i] = __atomic_load_n(&g_counts[i], __ATOMIC_RELAXED);
}

static int whole_copies(void)
{
    static int known;
    int k = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (!k) {
        const char *v = getenv("OCERZ_M32_WHOLE_COPIES");
        k = v && *v && strcmp(v, "0") ? 1 : 2;
        __atomic_store_n(&known, k, __ATOMIC_RELAXED);
    }
    return k == 1;
}

static uint32_t host_page(void)
{
    static uint32_t size;
    uint32_t s = __atomic_load_n(&size, __ATOMIC_RELAXED);
    if (!s) {
        s = (uint32_t)getpagesize();
        __atomic_store_n(&size, s, __ATOMIC_RELAXED);
    }
    return s;
}
static uint32_t page_down(uint32_t g) { return g & ~(host_page() - 1); }
static uint32_t page_up(uint32_t g) { return (g + host_page() - 1) & ~(host_page() - 1); }

static void note(uint32_t lo, uint32_t hi, int on)
{
    for (uint32_t p = lo >> 12, end = hi >> 12; p < end;) {
        const uint32_t room = 64 - (p & 63), n = room < end - p ? room : end - p;
        const uint64_t bits = (n == 64 ? ~0ull : (1ull << n) - 1) << (p & 63);
        if (on)
            __atomic_fetch_or(&g_noted[p >> 6], bits, __ATOMIC_ACQ_REL);
        else
            __atomic_fetch_and(&g_noted[p >> 6], ~bits, __ATOMIC_ACQ_REL);
        p += n;
    }
}
/* the first address from lo on, below hi, whose page is noted (on) or is not; hi if there is none */
static uint32_t next_page(uint32_t lo, uint32_t hi, int on)
{
    uint32_t p = lo >> 12;
    const uint32_t end = hi >> 12;
    while (p < end) {
        const uint64_t w = __atomic_load_n(&g_noted[p >> 6], __ATOMIC_ACQUIRE), bits = (on ? w : ~w) >> (p & 63);
        if (bits) {
            p += (uint32_t)__builtin_ctzll(bits);
            break;
        }
        p = (p | 63) + 1;
    }
    return p < end ? p << 12 : hi;
}

/* Writable first, then noted, and the other way round: whatever comes between the two, a page that can be written is noted
 * in the end, or the next write to it faults. */
static int open_pages(uint32_t lo, uint32_t hi)
{
    if (mprotect(m32_h(lo), hi - lo, PROT_READ | PROT_WRITE) != 0)
        return 0;
    note(lo, hi, 1);
    return 1;
}
static void close_pages(uint32_t lo, uint32_t hi)
{
    if (lo >= hi)
        return;
    note(lo, hi, 0);
    if (mprotect(m32_h(lo), hi - lo, PROT_READ) != 0)
        note(lo, hi, 1);
}

/* In the handler of a fault at addr of the guest: 1 when a closed page of a copy is open now and the access can be made
 * again.  One that is written from its beginning to its end is opened in steps that grow. */
int m32_gl_written(uint64_t addr)
{
    if (addr >= M32_WINDOW || !__atomic_load_n(&g_own, __ATOMIC_ACQUIRE))
        return 0;
    const uint16_t who = __atomic_load_n(&g_copy_at[addr >> 14], __ATOMIC_ACQUIRE);
    if (!who)
        return 0;
    Shadow *s = &g_shadows[who - 1];
    const uint32_t lo = page_down((uint32_t)addr), end = page_up(s->guest + s->at + s->size);
    uint32_t n = host_page();
    if (s->next == lo && s->step)
        n = s->step < 128u << 10 ? s->step * 2 : 256u << 10;
    if (lo >= end || n > end - lo)
        n = lo < end && s->host ? end - lo : host_page();
    while (n > host_page() && __atomic_load_n(&g_copy_at[(lo + n - 1) >> 14], __ATOMIC_ACQUIRE) != who)
        n = page_down(n / 2) ? page_down(n / 2) : host_page();
    s->next = lo + n;
    s->step = n;
    count(3, 1);
    return open_pages(lo, lo + n);
}

/* The kernel does not fault on a closed page, the system call fails: the runtime tells before one is made that writes to
 * n bytes at p. */
void ocerz_m32_kernel_writes(const void *p, size_t n)
{
    if (!__atomic_load_n(&g_own, __ATOMIC_ACQUIRE) || !m32_in_window(p) || !n)
        return;
    const uint64_t lo = m32_g(p), hi = n < M32_WINDOW - lo ? lo + n : M32_WINDOW;
    for (uint64_t a = lo & ~0x3fffull; a < hi; a += 0x4000)
        if (__atomic_load_n(&g_copy_at[a >> 14], __ATOMIC_ACQUIRE))
            open_pages(page_down((uint32_t)(a > lo ? a : lo)), page_up((uint32_t)(a + 0x4000 < hi ? a + 0x4000 : hi)));
}

/* size bytes (a multiple of 16 KB) for the copy s, all closed */
static uint32_t own_pages(const Shadow *s, uint32_t size)
{
    const uint32_t g = m32_map(size);
    if (!g)
        return 0;
    for (uint32_t a = g; a < g + size; a += 0x4000)
        __atomic_store_n(&g_copy_at[a >> 14], (uint16_t)(s - g_shadows + 1), __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_own, 1, __ATOMIC_ACQ_REL);
    close_pages(g, g + size);
    return g;
}
static void own_pages_back(uint32_t g, uint32_t size)
{
    for (uint32_t a = g; a < g + size; a += 0x4000)
        __atomic_store_n(&g_copy_at[a >> 14], 0, __ATOMIC_RELEASE);
    note(g, g + size, 0);
    __atomic_fetch_sub(&g_own, 1, __ATOMIC_ACQ_REL);
    ocerz_unmap(g, size);
}

/* n bytes the driver has as well, into the copy */
static void copy_in(Shadow *s, uint32_t at, const void *from, uint32_t n)
{
    const uint32_t g = s->guest + at;
    if (s->own && n) {
        const uint32_t lo = page_down(g), hi = page_up(g + n);
        if (next_page(lo, hi, 0) < hi)
            mprotect(m32_h(lo), hi - lo, PROT_READ | PROT_WRITE);
        memcpy(m32_h(g), from, n);
        if (n >= OWN_LEAST)
            close_pages(lo, hi);
        else   /* small ones come again and again: it stays open, and is copied out once more with the next mapping */
            note(lo, hi, 1);
        return;
    }
    memcpy(m32_h(g), from, n);
}

/* what the guest wrote to the mapped range, to the driver */
static void copy_out(Shadow *s)
{
    const uint32_t lo = s->guest + s->at, hi = lo + s->size;
    if (!s->own) {
        memcpy(s->host, m32_h(lo), s->size);
        count(2, s->size);
        return;
    }
    const uint32_t end = page_up(hi), kept = s->next ? s->next - host_page() : s->kept;
    for (uint32_t a = next_page(page_down(lo), end, 1), b; a < end; a = next_page(b, end, 1)) {
        b = next_page(a, end, 0);
        const uint32_t from = a > lo ? a : lo, to = b < hi ? b : hi;
        if (kept >= a && kept < b) {
            close_pages(a, kept);
            close_pages(kept + host_page(), b);
        } else {
            close_pages(a, b);
        }
        memcpy(s->host + (from - lo), m32_h(from), to - from);
        count(2, to - from);
    }
    s->kept = kept;
}

static struct {
    void *(*current)(void);
    void *(*share_group)(void *);
    void (*buffer_data)(unsigned, intptr_t, const void *, unsigned);
    void (*buffer_sub_data)(unsigned, intptr_t, intptr_t, const void *);
    void (*delete_buffers)(int, const uint32_t *);
    void (*getiv)(unsigned, int *);
    void (*buffer_iv)(unsigned, unsigned, int *);
    void *(*map)(unsigned, unsigned);
    void *(*map_range)(unsigned, intptr_t, intptr_t, unsigned);
    unsigned char (*unmap)(unsigned);
    void (*flush_apple)(unsigned, intptr_t, intptr_t);
    void (*flush_range)(unsigned, intptr_t, intptr_t);
} gl;

static void gl_init(void)
{
    if (gl.map)
        return;
    gl.current = (void *(*)(void))ocerz_bridge_host_symbol(GL_LIB, "CGLGetCurrentContext");
    gl.getiv = (void (*)(unsigned, int *))ocerz_bridge_host_symbol(GL_LIB, "glGetIntegerv");
    gl.buffer_iv = (void (*)(unsigned, unsigned, int *))ocerz_bridge_host_symbol(GL_LIB, "glGetBufferParameteriv");
    gl.map_range = (void *(*)(unsigned, intptr_t, intptr_t, unsigned))ocerz_bridge_host_symbol(GL_LIB, "glMapBufferRange");
    gl.unmap = (unsigned char (*)(unsigned))ocerz_bridge_host_symbol(GL_LIB, "glUnmapBuffer");
    gl.flush_apple = (void (*)(unsigned, intptr_t, intptr_t))ocerz_bridge_host_symbol(GL_LIB, "glFlushMappedBufferRangeAPPLE");
    gl.flush_range = (void (*)(unsigned, intptr_t, intptr_t))ocerz_bridge_host_symbol(GL_LIB, "glFlushMappedBufferRange");
    gl.share_group = (void *(*)(void *))ocerz_bridge_host_symbol(GL_LIB, "CGLGetShareGroup");
    gl.buffer_data = (void (*)(unsigned, intptr_t, const void *, unsigned))ocerz_bridge_host_symbol(GL_LIB, "glBufferData");
    gl.buffer_sub_data =
        (void (*)(unsigned, intptr_t, intptr_t, const void *))ocerz_bridge_host_symbol(GL_LIB, "glBufferSubData");
    gl.delete_buffers = (void (*)(int, const uint32_t *))ocerz_bridge_host_symbol(GL_LIB, "glDeleteBuffers");
    __atomic_store_n(&gl.map, (void *(*)(unsigned, unsigned))ocerz_bridge_host_symbol(GL_LIB, "glMapBuffer"),
                     __ATOMIC_RELEASE);
}

/*
 * Vertex and element arrays in buffer objects.  With a buffer bound to GL_ARRAY_BUFFER, a gl*Pointer's pointer is an
 * offset into it, and with one bound to GL_ELEMENT_ARRAY_BUFFER, so is a glDraw*Elements' indices pointer.  m32 made
 * every such pointer a window address: GL then read at the buffer's storage plus the window's base, and Nexuiz's
 * benchmark demo faulted in gleRunVertexSubmitImmediate whenever a surface drew from its buffers.  Each context's two
 * bindings are kept as the guest binds them (asking GL would wait on its multithreaded engine); with a vertex array
 * object bound, the element binding is the object's and GL is asked.  Deleting a bound buffer unbinds it.
 * Machlator: what glPopClientAttrib brings back, and what a context has that this thread turns to (it may be a new one
 * where an old one was), is asked once, when it is needed.
 */
static uint32_t bound(unsigned target);

enum { ASK_ARRAY = 1, ASK_ELEMENT = 2, ASK_VAO = 4, ASK_ALL = 7 };
typedef struct Binds { void *ctx; uint32_t array, element, vao, ask; } Binds;   /* ask: which of them are not known */
static Binds g_binds[64];
static pthread_mutex_t g_bind_lock = PTHREAD_MUTEX_INITIALIZER;   /* Machlator: ocerz_lock */
static __thread Binds *t_binds;

static Binds *binds(void)
{
    gl_init();
    void *ctx = gl.current ? gl.current() : NULL;
    if (t_binds && t_binds->ctx == ctx)
        return t_binds;
    Binds *b = NULL;
    ocerz_lock(&g_bind_lock);
    for (int i = 0; i < 64 && !b; i++)
        if (g_binds[i].ctx == ctx)
            b = &g_binds[i];
    for (int i = 0; i < 64 && !b; i++)
        if (!g_binds[i].ctx) {
            b = &g_binds[i];
            *b = (Binds){ ctx, 0, 0, 0, 0 };
        }
    ocerz_unlock(&g_bind_lock);
    if (b && ctx)
        b->ask = ASK_ALL;
    t_binds = b;
    return b;
}

int m32_gl_ptr_kind(const char *name)
{
    static const char *const arrays[] = { "_glVertexPointer", "_glNormalPointer", "_glColorPointer", "_glIndexPointer",
        "_glTexCoordPointer", "_glEdgeFlagPointer", "_glFogCoordPointer", "_glFogCoordPointerEXT",
        "_glSecondaryColorPointer", "_glSecondaryColorPointerEXT", "_glVertexAttribPointer", "_glVertexAttribPointerARB",
        "_glVertexAttribIPointer", "_glVertexAttribIPointerEXT", "_glInterleavedArrays", NULL };
    static const char *const elements[] = { "_glDrawElements", "_glDrawRangeElements", "_glDrawRangeElementsEXT",
        "_glDrawElementsInstanced", "_glDrawElementsInstancedARB", "_glDrawElementsInstancedEXT",
        "_glDrawElementsBaseVertex", "_glDrawRangeElementsBaseVertex", "_glDrawElementsInstancedBaseVertex", NULL };
    if (strncmp(name, "_gl", 3))
        return M32_GL_NONE;
    for (int i = 0; arrays[i]; i++)
        if (!strcmp(name, arrays[i]))
            return M32_GL_ARRAY;
    for (int i = 0; elements[i]; i++)
        if (!strcmp(name, elements[i]))
            return M32_GL_ELEMENT;
    if (!strcmp(name, "_glBindBuffer") || !strcmp(name, "_glBindBufferARB"))
        return M32_GL_BIND;
    if (!strcmp(name, "_glBindVertexArray") || !strcmp(name, "_glBindVertexArrayAPPLE"))
        return M32_GL_BIND_VAO;
    if (!strcmp(name, "_glPopClientAttrib"))
        return M32_GL_POP;
    if (!strcmp(name, "_glDeleteVertexArrays") || !strcmp(name, "_glDeleteVertexArraysAPPLE"))
        return M32_GL_DELETE_VAO;
    if (!strcmp(name, "_glCopyBufferSubData"))
        return M32_GL_COPY;
    return M32_GL_NONE;
}

uint64_t m32_gl_ptr(int kind, uint32_t g)
{
    gl_init();
    return bound(kind == M32_GL_ARRAY ? 0x8892 : 0x8893) ? g : (uint64_t)(uintptr_t)m32_host(g);
}

static uint32_t ask(unsigned query)
{
    int v = 0;
    if (gl.getiv)
        gl.getiv(query, &v);
    return (uint32_t)v;
}
static uint32_t vertex_array(Binds *b)
{
    if (b->ask & ASK_VAO) {
        b->vao = ask(0x85B5);   /* GL_VERTEX_ARRAY_BINDING */
        b->ask &= ~ASK_VAO;
    }
    return b->vao;
}

static void forget(uint32_t buffer);

/* after a call that binds (kind): glBindBuffer(a: target, b: buffer), glBindVertexArray(a), glCopyBufferSubData(a, b: the
 * target written to), or one that changes bindings in a way not seen here */
void m32_gl_bound(int kind, uint32_t target, uint32_t buffer)
{
    Binds *b = binds();
    if (kind == M32_GL_COPY) {
        forget(bound(buffer));
        return;
    }
    if (!b)
        return;
    if (kind == M32_GL_POP) {
        b->ask = ASK_ALL;
    } else if (kind == M32_GL_DELETE_VAO) {
        b->ask |= ASK_VAO;
    } else if (kind == M32_GL_BIND_VAO) {
        b->vao = target;   /* glBindVertexArray(array): one argument */
        b->ask &= ~ASK_VAO;
    } else if (target == 0x8892) {
        b->array = buffer;
        b->ask &= ~ASK_ARRAY;
    } else if (target == 0x8893 && !vertex_array(b)) {
        b->element = buffer;
        b->ask &= ~ASK_ELEMENT;
    }
}

static void unbind_deleted(uint32_t buffer)
{
    Binds *b = binds();
    if (b && b->array == buffer)
        b->array = 0;
    if (b && b->element == buffer)
        b->element = 0;
}

/* buffers are shared by the contexts of a share group, so their shadows are too */
static void *share_group(void)
{
    void *ctx = gl.current();
    void *g = ctx && gl.share_group ? gl.share_group(ctx) : NULL;
    return g ? g : ctx;
}

/* what the copy of the buffer mapped at target goes by: its name, or the target where GL does not say which one it is */
static uint32_t name_at(unsigned target)
{
    uint32_t buffer = bound(target);
    return buffer ? buffer : 0x80000000u | target;
}

/* only these are mirrored: the guest's own calls are the only writers m32 sees */
static int mirrored(unsigned target) { return target == 0x8892 || target == 0x8893; }   /* GL_[ELEMENT_]ARRAY_BUFFER */

/* the buffer bound to target (the binding query of each buffer target) */
static uint32_t bound(unsigned target)
{
    unsigned q;
    Binds *b = target == 0x8892 || target == 0x8893 ? binds() : NULL;
    if (b && target == 0x8892) {
        if (b->ask & ASK_ARRAY)
            b->array = ask(0x8894), b->ask &= ~ASK_ARRAY;
        return b->array;
    }
    if (b && !vertex_array(b)) {
        if (b->ask & ASK_ELEMENT)
            b->element = ask(0x8895), b->ask &= ~ASK_ELEMENT;
        return b->element;
    }
    switch (target) {
    case 0x8892: q = 0x8894; break;   /* GL_ARRAY_BUFFER */
    case 0x8893: q = 0x8895; break;   /* GL_ELEMENT_ARRAY_BUFFER */
    case 0x88EB: q = 0x88ED; break;   /* GL_PIXEL_PACK_BUFFER */
    case 0x88EC: q = 0x88EF; break;   /* GL_PIXEL_UNPACK_BUFFER */
    case 0x8A11: q = 0x8A28; break;   /* GL_UNIFORM_BUFFER */
    case 0x8C8E: q = 0x8C8F; break;   /* GL_TRANSFORM_FEEDBACK_BUFFER */
    default: q = target; break;       /* GL_COPY_READ/WRITE_BUFFER and the rest bind under their own name */
    }
    return ask(q);
}

/* the copy's slot, mapped or not; with g_lock held */
static Shadow *set_of(uint32_t buffer) { return &g_shadows[((buffer * 2654435761u) >> 25) % SHADOW_SETS * SHADOW_WAYS]; }

static Shadow *find(void *group, uint32_t buffer)
{
    Shadow *set = set_of(buffer);
    for (int i = 0; buffer && i < SHADOW_WAYS; i++)
        if (set[i].buffer == buffer && set[i].group == group)
            return &set[i];
    return NULL;
}

static void give_back(Shadow *s)
{
    if (s->own)
        own_pages_back(s->guest, s->cap);
    else
        m32_free(s->guest);
    g_copies -= s->cap;
    s->guest = s->cap = 0;
    s->mirror = s->own = 0;
}

/* the copies not used for longest go until there is room for size more bytes */
static void make_room(uint32_t size, uint32_t most, const Shadow *keep)
{
    while (g_copies && g_copies + (uint64_t)size > most) {
        Shadow *old = NULL;
        for (int i = 0; i < SHADOW_SETS * SHADOW_WAYS; i++) {
            Shadow *s = &g_shadows[i];
            if (s->cap && !s->host && s != keep && (!old || g_clock - s->used > g_clock - old->used))
                old = s;
        }
        if (!old)
            return;
        give_back(old);
    }
}

/* the place of (group, buffer), taken if it has none yet, without memory for a copy; NULL when all of its set are mapped.
 * With g_lock held */
static Shadow *place_for(void *group, uint32_t buffer)
{
    Shadow *s = find(group, buffer);
    if (!s && buffer) {
        Shadow *set = set_of(buffer);
        for (int i = 0; i < SHADOW_WAYS; i++) {   /* an empty one, or the one not used for longest */
            Shadow *o = &set[i];
            if (!o->host && (!s || (s->buffer && (!o->buffer || g_clock - o->used > g_clock - s->used))))
                s = o;
        }
        if (s) {
            give_back(s);
            *s = (Shadow){ 0 };
            s->group = group;
            s->buffer = buffer;
        }
    }
    if (s)
        s->used = ++g_clock;
    return s;
}

/* the shadow of (group, buffer), made or grown to size (a grown one mirrors nothing yet); NULL when there is no room.
 * With g_lock held */
static Shadow *shadow_for(void *group, uint32_t buffer, uint32_t size)
{
    Shadow *s = place_for(group, buffer);
    if (!s)
        return NULL;
    if (s->cap < size) {
        give_back(s);
        const int own = size >= OWN_LEAST && !whole_copies();
        size = own ? (size + 0x3fff) & ~0x3fffu : (size + 255) & ~255u;
        const int roomy = own && g_copies + (uint64_t)size > COPIES_MOST && ocerz_window_left() > ROOMY;
        make_room(size, roomy ? COPIES_ROOMY : COPIES_MOST, s);
        s->guest = own ? own_pages(s, size) : m32_malloc(size);
        if (!s->guest) {
            make_room(size, 0, s);
            s->guest = own ? own_pages(s, size) : m32_malloc(size);
        }
        s->cap = s->guest ? size : 0;
        s->own = own && s->guest;
        g_copies += s->cap;
    }
    return s->guest ? s : NULL;
}

static Shadow *mapped(unsigned target)
{
    void *group = share_group();
    uint32_t buffer = name_at(target);
    ocerz_lock(&g_lock);
    Shadow *s = find(group, buffer);
    if (s && !s->host)
        s = NULL;
    ocerz_unlock(&g_lock);
    return s;
}

/* something m32 does not see the bytes of wrote the buffer */
static void forget(uint32_t buffer)
{
    void *group = share_group();
    ocerz_lock(&g_lock);
    Shadow *s = find(group, buffer);
    if (s)
        s->mirror = s->undefined = 0, s->bufsize = 0;
    ocerz_unlock(&g_lock);
}
/* GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER: any buffer may be bound there to be filled */
static int for_copies(unsigned target) { return target == 0x8F36 || target == 0x8F37; }

#define RET(v) do { m32_ret(cpu, (uint32_t)(v), 0, 0); return OCERZ_STEP_OK; } while (0)

enum { MAP_READ = 1, MAP_WRITE = 2, MAP_NEW_RANGE = 4, MAP_NEW_BUFFER = 8 };   /* glMapBufferRange's access */

/* host: the driver's pointer to len bytes at `at` of a buffer of size bytes (0: not known).  whole: the shadow is a copy
 * of the whole buffer and may be (or become) its mirror, otherwise it holds the range alone */
static int map_common(OcerzCPU *cpu, unsigned target, uint32_t buffer, void *group, uint8_t *host, uint32_t at,
                      uint32_t len, uint32_t size, int whole, unsigned access)
{
    if (!host)
        RET(0);
    /* the guest gave up what was there and does not want to read: there is nothing to copy in */
    const int unread = !(access & MAP_READ) && (access & (MAP_NEW_RANGE | MAP_NEW_BUFFER));
    int copy = 0;
    ocerz_lock(&g_lock);
    Shadow *s = shadow_for(group, buffer, whole ? size : len ? len : 1);
    if (s) {
        if (!whole)
            s->mirror = 0;
        else if (s->undefined || (unread && (access & MAP_NEW_BUFFER)))
            s->mirror = 1;
        copy = !s->mirror && !unread;
        if (whole && !at && len == size)
            s->mirror = 1;
        s->undefined = 0;
        s->bufsize = size;
        s->host = host;
        s->at = whole ? at : 0;
        s->size = len;
        s->flushed = 0;
        s->write = (access & MAP_WRITE) != 0;
    }
    ocerz_unlock(&g_lock);
    if (!s) {
        fprintf(stderr, "ocerz: m32: glMapBuffer: no guest shadow for %u bytes\n", (unsigned)len);
        gl.unmap(target);
        RET(0);
    }
    if (copy)
        copy_in(s, s->at, host, len);
    RET(s->guest + s->at);
}

/* the size of the buffer bound to target: GL is asked once (it waits for every queued command to run first) */
static uint32_t buffer_size(unsigned target, void *group, uint32_t buffer)
{
    uint32_t size = 0;
    ocerz_lock(&g_lock);
    Shadow *s = mirrored(target) ? find(group, buffer) : NULL;
    if (s)
        size = s->bufsize;
    ocerz_unlock(&g_lock);
    if (!size) {
        int q = 0;
        gl.buffer_iv(target, 0x8764, &q);   /* GL_BUFFER_SIZE */
        size = q > 0 ? (uint32_t)q : 0;
    }
    return size;
}

/* glMapBuffer(target, access) */
static int sp_glMapBuffer(struct OcerzVM *vm, OcerzCPU *cpu)
{
    gl_init();
    unsigned target = m32_arg(cpu, 0), access = m32_arg(cpu, 1);
    uint32_t buffer = name_at(target);
    void *group = share_group();
    uint32_t size = buffer_size(target, group, buffer);
    return map_common(cpu, target, buffer, group, gl.map(target, access), 0, size, size, size && mirrored(target),
                      access == 0x88B8 ? MAP_READ : MAP_READ | MAP_WRITE);   /* GL_READ_ONLY: nothing to copy out */
}
/* glMapBufferRange(target, offset, length, access) */
static int sp_glMapBufferRange(struct OcerzVM *vm, OcerzCPU *cpu)
{
    gl_init();
    unsigned target = m32_arg(cpu, 0), access = m32_arg(cpu, 3);
    uint32_t at = m32_arg(cpu, 1), len = m32_arg(cpu, 2), buffer = name_at(target);
    void *group = share_group();
    uint32_t size = mirrored(target) ? buffer_size(target, group, buffer) : 0;
    int whole = size && size <= WHOLE_MOST && at <= size && len <= size - at;
    return map_common(cpu, target, buffer, group, gl.map_range(target, (int32_t)at, len, access), at, len, size, whole,
                      access);
}

/* glBufferData(target, size, data, usage): the buffer's new size; without data its contents are undefined, which any
 * shadow mirrors, and with data the shadow takes them too */
static int sp_glBufferData(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    gl_init();
    unsigned target = m32_arg(cpu, 0);
    int32_t size = (int32_t)m32_arg(cpu, 1);
    uint32_t data = m32_arg(cpu, 2);
    gl.buffer_data(target, size, data ? m32_host(data) : NULL, m32_arg(cpu, 3));
    if (mirrored(target)) {
        void *group = share_group();
        uint32_t buffer = bound(target);
        ocerz_lock(&g_lock);
        /* one made without contents is filled through mappings: known from now on, its parts need no copy in */
        Shadow *s = !data && size > 0 && buffer ? place_for(group, buffer) : find(group, buffer);
        if (s) {
            int room = size > 0 && s->cap >= (uint32_t)size;
            s->host = NULL;   /* a mapped buffer is unmapped by it */
            s->bufsize = size > 0 ? (uint32_t)size : 0;
            s->undefined = !data && !room;
            s->mirror = room;   /* undefined contents: whatever the shadow holds will do */
            if (data && room)
                copy_in(s, 0, m32_host(data), (uint32_t)size);
        }
        ocerz_unlock(&g_lock);
    } else if (for_copies(target)) {
        forget(bound(target));
    }
    RET(0);
}
/* glBufferSubData(target, offset, size, data): written into the mirror too */
static int sp_glBufferSubData(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    gl_init();
    unsigned target = m32_arg(cpu, 0);
    int32_t off = (int32_t)m32_arg(cpu, 1), size = (int32_t)m32_arg(cpu, 2);
    uint32_t data = m32_arg(cpu, 3);
    gl.buffer_sub_data(target, off, size, data ? m32_host(data) : NULL);
    if (mirrored(target)) {
        void *group = share_group();
        uint32_t buffer = bound(target);
        ocerz_lock(&g_lock);
        Shadow *s = find(group, buffer);
        if (s)
            s->undefined = 0;
        if (s && s->mirror) {
            if (data && off >= 0 && size >= 0 && (uint64_t)off + (uint64_t)size <= s->cap)
                copy_in(s, (uint32_t)off, m32_host(data), (uint32_t)size);
            else
                s->mirror = 0;
        }
        ocerz_unlock(&g_lock);
    } else if (for_copies(target)) {
        forget(bound(target));
    }
    RET(0);
}
/* glDeleteBuffers(n, buffers): their shadows go, so a name made again starts with none */
static int sp_glDeleteBuffers(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    gl_init();
    int32_t n = (int32_t)m32_arg(cpu, 0);
    uint32_t names = m32_arg(cpu, 1);
    void *group = share_group();
    ocerz_lock(&g_lock);
    for (int32_t i = 0; names && i < n; i++) {
        Shadow *s = find(group, m32_rd(names + 4 * (uint32_t)i));
        if (s) {
            give_back(s);
            *s = (Shadow){ 0 };
        }
    }
    ocerz_unlock(&g_lock);
    for (int32_t i = 0; names && i < n && i < 65536; i++)
        unbind_deleted(m32_rd(names + 4 * (uint32_t)i));
    if (n >= 0)
        gl.delete_buffers(n, names ? (const uint32_t *)m32_h(names) : NULL);
    RET(0);
}
/* glFlushMappedBufferRange[APPLE](target, offset, size): the offset is within the mapped range */
static int flush_common(OcerzCPU *cpu, void (*flush)(unsigned, intptr_t, intptr_t))
{
    gl_init();
    unsigned target = m32_arg(cpu, 0);
    uint32_t off = m32_arg(cpu, 1), len = m32_arg(cpu, 2);
    Shadow *s = mapped(target);
    if (s && off <= s->size && len <= s->size - off) {
        memcpy(s->host + off, m32_h(s->guest + s->at + off), len);
        s->flushed = 1;
    }
    if (flush)
        flush(target, off, len);
    RET(0);
}
static int sp_glFlushMappedBufferRangeAPPLE(struct OcerzVM *vm, OcerzCPU *cpu) { return flush_common(cpu, gl.flush_apple); }
static int sp_glFlushMappedBufferRange(struct OcerzVM *vm, OcerzCPU *cpu) { return flush_common(cpu, gl.flush_range); }
/* glUnmapBuffer(target) */
static int sp_glUnmapBuffer(struct OcerzVM *vm, OcerzCPU *cpu)
{
    gl_init();
    unsigned target = m32_arg(cpu, 0);
    Shadow *s = mapped(target);
    if (s) {
        if (s->write) {
            struct timespec from, to;
            clock_gettime(CLOCK_MONOTONIC, &from);
            if (!s->flushed)
                copy_out(s);
            clock_gettime(CLOCK_MONOTONIC, &to);
            count(0, 1);
            count(1, s->size);
            count(4, (uint64_t)(to.tv_sec - from.tv_sec) * 1000000000u + (uint64_t)to.tv_nsec - (uint64_t)from.tv_nsec);
        }
        s->host = NULL;
        s->next = s->step = 0;
    }
    RET(gl.unmap(target));
}

/* CGLSetParameter(ctx, param, const GLint *values): passed through; the swap interval (kCGLCPSwapInterval, 222) the
 * game asks for is logged once, and OCERZ_M32_SWAPINTERVAL=<n> replaces it (vsync quantizes a frame to 60/n fps) */
static int sp_CGLSetParameter(struct OcerzVM *vm, OcerzCPU *cpu)
{
    int (*f)(void *, int, const int32_t *) =
        (int (*)(void *, int, const int32_t *))ocerz_bridge_host_symbol(GL_LIB, "CGLSetParameter");
    int param = (int)m32_arg(cpu, 1);
    uint32_t vals = m32_arg(cpu, 2);
    int32_t local[4];
    const int32_t *v = vals ? (const int32_t *)m32_h(vals) : NULL;
    if (param == 222 && v) {
        static int logged;
        const char *o = getenv("OCERZ_M32_SWAPINTERVAL");
        if (!logged++)
            fprintf(stderr, "ocerz: m32: swap interval %d requested%s%s\n", v[0], o ? ", using " : "", o ? o : "");
        if (o) {
            local[0] = atoi(o);
            v = local;
        }
    }
    RET(f ? f(m32_host(m32_arg(cpu, 0)), param, v) : 10000);   /* kCGLBadAttribute */
}

/* glShaderSource(shader, count, const GLchar *const *strings, const GLint *lengths): the strings are an array of
 * 4-byte guest pointers (Feral's IndirectX with UseGLSL=1); the lengths are ints either way.  glShaderSourceARB
 * takes a GLhandleARB (a pointer-sized integer on the Mac), zero-extended. */
static int shader_source(OcerzCPU *cpu, const char *name)
{
    void (*f)(uintptr_t, int, const char *const *, const int32_t *) =
        (void (*)(uintptr_t, int, const char *const *, const int32_t *))ocerz_bridge_host_symbol(GL_LIB, name);
    int count = (int)m32_arg(cpu, 1);
    uint32_t strings = m32_arg(cpu, 2), lengths = m32_arg(cpu, 3);
    if (!f || count < 0 || count > 4096)
        RET(0);
    const char **host = calloc((size_t)count + 1, sizeof *host);
    if (!host)
        RET(0);
    for (int i = 0; i < count; i++)
        host[i] = (const char *)m32_host(m32_rd(strings + 4 * (uint32_t)i));
    const char *dump = getenv("OCERZ_M32_SHADERDUMP");   /* <dir>: each source as shader-<n>.glsl */
    if (dump) {
        static int n;
        char path[1024];
        snprintf(path, sizeof path, "%s/shader-%04d.glsl", dump, __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED));
        FILE *fp = fopen(path, "w");
        for (int i = 0; fp && i < count; i++) {
            const int32_t *len = lengths ? (const int32_t *)m32_h(lengths) : NULL;
            if (len && len[i] >= 0) fwrite(host[i], 1, (size_t)len[i], fp);
            else fputs(host[i], fp);
        }
        if (fp) fclose(fp);
    }
    f(m32_arg(cpu, 0), count, host, lengths ? (const int32_t *)m32_h(lengths) : NULL);
    free(host);
    RET(0);
}
static int sp_glShaderSource(struct OcerzVM *vm, OcerzCPU *cpu) { (void)vm; return shader_source(cpu, "glShaderSource"); }
static int sp_glShaderSourceARB(struct OcerzVM *vm, OcerzCPU *cpu) { (void)vm; return shader_source(cpu, "glShaderSourceARB"); }

/* CGLSetCurrentContext, CGLLockContext, CGLUnlockContext(ctx): Batman's IndirectX brackets every GL call with them
 * (~85% of its render thread's crossings, ~1M a second); straight to the host function, without m32_cross's generic
 * marshalling.  The context is a handle (m32_host). */
#define CGL_CTX_CALL(name)                                                                                       \
    static int sp_##name(struct OcerzVM *vm, OcerzCPU *cpu)                                                    \
    {                                                                                                          \
        static int (*f)(void *);                                                                               \
        if (!f)                                                                                                \
            f = (int (*)(void *))ocerz_bridge_host_symbol(GL_LIB, #name);                                      \
        RET(f ? f(m32_host(m32_arg(cpu, 0))) : 10000);   /* kCGLBadAttribute */                                \
    }
CGL_CTX_CALL(CGLSetCurrentContext)
CGL_CTX_CALL(CGLLockContext)
CGL_CTX_CALL(CGLUnlockContext)

/* glutInit(int *argcp, char **argv): GLUT reads the whole argument vector and takes its own options out of it, and the
 * guest's vector holds 4-byte pointers; crossed, GLUT read argv[0] alone right.  The host gets a vector of its own, and
 * the guest's count and vector come back without what GLUT took. */
static int sp_glutInit(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    static void (*init)(int *, char **);
    if (!init)
        init = (void (*)(int *, char **))ocerz_bridge_host_symbol("/System/Library/Frameworks/GLUT.framework/Versions/A/GLUT",
                                                                  "glutInit");
    uint32_t pargc = m32_arg(cpu, 0), argv = m32_arg(cpu, 1);
    int argc = pargc ? (int32_t)m32_rd(pargc) : 0, was = argc;
    if (argc < 0 || argc > 4096 || !argv)
        argc = was = 0;
    char **hv = calloc((size_t)argc + 1, sizeof *hv);
    for (int i = 0; hv && i < argc; i++)
        hv[i] = m32_rd(argv + 4 * (uint32_t)i) ? m32_h(m32_rd(argv + 4 * (uint32_t)i)) : NULL;
    if (init && hv)
        init(&argc, hv);
    for (int i = 0; hv && i < argc && i < was; i++)
        m32_wr(argv + 4 * (uint32_t)i, m32_handle(hv[i]));
    if (hv && argc < was)
        m32_wr(argv + 4 * (uint32_t)argc, 0);
    if (pargc && hv)
        m32_wr(pargc, (uint32_t)argc);
    free(hv);
    m32_ret(cpu, 0, 0, 0);
    return OCERZ_STEP_OK;
}

const M32SpecialEntry m32_gl_specials[] = {
    { "_glutInit", sp_glutInit },
    { "_CGLSetCurrentContext", sp_CGLSetCurrentContext }, { "_CGLLockContext", sp_CGLLockContext },
    { "_CGLUnlockContext", sp_CGLUnlockContext },
    { "_CGLSetParameter", sp_CGLSetParameter },
    { "_glShaderSource", sp_glShaderSource }, { "_glShaderSourceARB", sp_glShaderSourceARB },
    { "_glMapBuffer", sp_glMapBuffer }, { "_glMapBufferARB", sp_glMapBuffer },
    { "_glMapBufferRange", sp_glMapBufferRange },
    { "_glFlushMappedBufferRange", sp_glFlushMappedBufferRange },
    { "_glFlushMappedBufferRangeAPPLE", sp_glFlushMappedBufferRangeAPPLE },
    { "_glUnmapBuffer", sp_glUnmapBuffer }, { "_glUnmapBufferARB", sp_glUnmapBuffer },
    { "_glBufferData", sp_glBufferData }, { "_glBufferDataARB", sp_glBufferData },
    { "_glBufferSubData", sp_glBufferSubData }, { "_glBufferSubDataARB", sp_glBufferSubData },
    { "_glDeleteBuffers", sp_glDeleteBuffers }, { "_glDeleteBuffersARB", sp_glDeleteBuffers },
    { NULL, NULL }
};
