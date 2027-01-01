/*
 * Machlator: Steam for 32-bit Mac programs.
 *
 * A 32-bit game brings Valve's i386 libsteam_api.dylib, which opens steamclient.dylib, asks its CreateInterface for an
 * interface by version ("SteamUser016") and calls the virtual methods of what it gets. Valve has no 32-bit client for
 * Macs any more; what answers here is the runtime's steamclient.dylib (runtime/frameworks/steam_bridge.cpp: Valve's own
 * Android client, signed in as the player). The idea and the shape of the seam - a handle for a client that has no i386
 * half, objects of guest memory whose methods are traps - are upstream's (AArchX, src/m32_steam.c); the crossing is
 * written anew, from a table of our own making (tools/steam_interfaces.py, which explains its letters).
 *
 * An interface the program holds is 8 bytes of guest memory: the address of a table of traps, one for each method of
 * the version, and its number here. A trap finds the method by its id, the host's object by that number, and the host's
 * function in the object's table at the time of the call: the runtime replaces some of them (add-ons, the gamepad's type).
 *
 * What the client returns by address (names, a server's record) is copied into guest memory, one copy for each address
 * of the client's, written over when the client has something else there: the program sees what it would on a Mac.
 * Objects the program gives the client to be called back (ISteamMatchmaking...Response) get a host object each.
 *
 * Nothing here answers for Steam: whether the player owns a game is the client's word alone.
 */
#include "ocerz/m32_host.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ocerz/m32.h"
#include "ocerz/interp.h"
#include "ocerz/vm.h"

typedef struct Version { const char *name, *words; } Version;
static const Version k_versions[] = {
#include "mlr_steam_table.inc"
};
#define NVERSIONS (int)(sizeof k_versions / sizeof k_versions[0])

typedef struct Method { const Version *of; const char *word; int slot, said; } Method;
typedef struct Object { void *host; const Version *of; uint32_t guest; } Object;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;   /* the tables below; nothing of the client's is called under it */
static Method *g_methods[M32_ID_LIMIT];                      /* by trap id */
static uint32_t g_tables[sizeof k_versions / sizeof k_versions[0]];
#define MAX_OBJECTS 1024
static Object g_objects[MAX_OBJECTS];
static uint32_t g_nobjects;

static int steam_log(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("OCERZ_M32LOG") && strstr(getenv("OCERZ_M32LOG"), "steam");
    return on;
}

/* ---- what the client returns by address ------------------------------------------------------------------------------ */

typedef struct Copy { const void *host; uint32_t guest, room; } Copy;
static pthread_mutex_t g_copy_lock = PTHREAD_MUTEX_INITIALIZER;
static Copy *g_copies;
static uint32_t g_ncopies, g_copy_cap;

static Copy *copy_place(Copy *table, uint32_t cap, const void *host)
{
    uint32_t i = (uint32_t)(((uint64_t)(uintptr_t)host * 0x9e3779b97f4a7c15ull) >> 32);
    while (table[i & (cap - 1)].host && table[i & (cap - 1)].host != host)
        i++;
    return &table[i & (cap - 1)];
}

static uint32_t guest_copy(const void *host, uint32_t size)
{
    if (!host)
        return 0;
    if (m32_in_window(host))
        return m32_g(host);
    ocerz_lock(&g_copy_lock);
    if ((g_ncopies + 1) * 2 > g_copy_cap) {
        uint32_t cap = g_copy_cap ? g_copy_cap * 2 : 256;
        Copy *bigger = calloc(cap, sizeof *bigger);
        for (uint32_t i = 0; i < g_copy_cap; i++)
            if (g_copies[i].host)
                *copy_place(bigger, cap, g_copies[i].host) = g_copies[i];
        free(g_copies);
        g_copies = bigger;
        g_copy_cap = cap;
    }
    Copy *c = copy_place(g_copies, g_copy_cap, host);
    if (!c->host) {
        *c = (Copy){ host, 0, 0 };
        g_ncopies++;
    }
    if (c->room < size) {   /* the old one is left: the program may still hold its address */
        uint32_t room = c->room * 2 > size ? c->room * 2 : size;
        room = (room + 31) & ~31u;
        uint32_t g = m32_malloc(room);
        if (g)
            *c = (Copy){ host, g, room };
    }
    uint32_t g = c->room >= size ? c->guest : 0;
    if (g && memcmp(m32_h(g), host, size) != 0)
        memcpy(m32_h(g), host, size);
    ocerz_unlock(&g_copy_lock);
    return g;
}

static uint32_t guest_text(const char *host) { return guest_copy(host, host ? (uint32_t)strlen(host) + 1 : 0); }

/* ---- objects of the program's that the client calls back --------------------------------------------------------------- */

/* A class without data as both sides' compilers lay it out: the address of its methods' table, in the order of the
 * declaration. The program's `guest` is called with itself as the first argument. */
typedef struct Answer { const void *const *methods; uint32_t guest; struct Answer *next; } Answer;
#define SERVER_RECORD 372   /* gameserveritem_t */

static void call_back(const Answer *a, int method, const uint32_t *more, int n)
{
    OcerzVM *vm = ocerz_vm_process();
    uint32_t table = vm && !vm->exited ? m32_rd(a->guest) : 0, fn = table ? m32_rd(table + 4 * (uint32_t)method) : 0;
    uint32_t args[5] = { a->guest };
    for (int i = 0; i < n; i++)
        args[i + 1] = more[i];
    if (fn)
        m32_call(vm, fn, args, n + 1, NULL, NULL);
}
#define CALL_BACK(method, ...) do { uint32_t w_[] = { __VA_ARGS__ }; call_back(a, method, w_, (int)(sizeof w_ / 4)); } while (0)

static void plain0(const Answer *a) { call_back(a, 0, NULL, 0); }
static void plain1(const Answer *a) { call_back(a, 1, NULL, 0); }
static void plain2(const Answer *a) { call_back(a, 2, NULL, 0); }
/* a list of servers: the number of one, or how it ended; since SDK 1.06 with the request ahead of it */
static void list0(const Answer *a, int which) { CALL_BACK(0, (uint32_t)which); }
static void list1(const Answer *a, int which) { CALL_BACK(1, (uint32_t)which); }
static void list2(const Answer *a, int which) { CALL_BACK(2, (uint32_t)which); }
static void request0(const Answer *a, void *request, int which) { CALL_BACK(0, m32_handle(request), (uint32_t)which); }
static void request1(const Answer *a, void *request, int which) { CALL_BACK(1, m32_handle(request), (uint32_t)which); }
static void request2(const Answer *a, void *request, int which) { CALL_BACK(2, m32_handle(request), (uint32_t)which); }
static void ping0(const Answer *a, const void *server) { CALL_BACK(0, guest_copy(server, SERVER_RECORD)); }
static void player0(const Answer *a, const char *name, int score, float seconds)
{
    uint32_t bits;
    memcpy(&bits, &seconds, 4);
    CALL_BACK(0, guest_text(name), (uint32_t)score, bits);
}
static void rule0(const Answer *a, const char *rule, const char *value) { CALL_BACK(0, guest_text(rule), guest_text(value)); }

static const void *const k_answers[5][3] = {   /* the letters 1 to 5 */
    { (const void *)list0, (const void *)list1, (const void *)list2 },
    { (const void *)request0, (const void *)request1, (const void *)request2 },
    { (const void *)ping0, (const void *)plain1, NULL },
    { (const void *)player0, (const void *)plain1, (const void *)plain2 },
    { (const void *)rule0, (const void *)plain1, (const void *)plain2 },
};

static Answer *answer_for(char kind, uint32_t guest)
{
    static Answer *all;
    (void)plain0;
    if (!guest)
        return NULL;
    const void *const *methods = k_answers[kind - '1'];
    ocerz_lock(&g_lock);
    Answer *a = all;
    while (a && (a->guest != guest || a->methods != methods))
        a = a->next;
    if (!a && (a = malloc(sizeof *a))) {
        *a = (Answer){ methods, guest, all };
        all = a;
    }
    ocerz_unlock(&g_lock);
    return a;
}

/* ---- a method ------------------------------------------------------------------------------------------------------------- */

static uint32_t object_for(void *host, const char *version);

typedef struct Call {
    uint64_t x[8], v[8], stack[24];
    int nx, nv, ns;
    uint32_t at;   /* the next argument in the program's stack */
} Call;

static void put(Call *c, uint64_t value)
{
    if (c->nx < 8)
        c->x[c->nx++] = value;
    else if (c->ns < 24)
        c->stack[c->ns++] = value;
}
static void put_fp(Call *c, uint64_t bits)
{
    if (c->nv < 8)
        c->v[c->nv++] = bits;
    else if (c->ns < 24)
        c->stack[c->ns++] = bits;
}
static uint32_t take(Call *c)
{
    uint32_t w = m32_rd(c->at);
    c->at += 4;
    return w;
}
static uint64_t take64(Call *c)
{
    uint64_t low = take(c);
    return low | (uint64_t)take(c) << 32;
}

/* arguments that have to be taken apart; what they become lives until the call is over */
typedef struct Held { void *at[4]; int n; } Held;
static void *hold(Held *h, size_t size)
{
    void *p = h->n < 4 ? calloc(1, size ? size : 1) : NULL;
    if (p)
        h->at[h->n++] = p;
    return p;
}

/* SteamParamStringArray_t: {the address of the texts' addresses, how many} */
typedef struct Texts { const char **text; int32_t n; } Texts;
static const Texts *host_texts(Held *h, uint32_t guest)
{
    Texts *t = guest ? hold(h, sizeof *t) : NULL;
    if (!t)
        return NULL;
    uint32_t from = m32_rd(guest), n = m32_rd(guest + 4);
    if (!from || n > 4096 || !(t->text = hold(h, n * sizeof *t->text)))
        return t;
    t->n = (int32_t)n;
    for (uint32_t i = 0; i < n; i++)
        t->text[i] = m32_host(m32_rd(from + 4 * i));
    return t;
}

/* MatchMakingKeyValuePair_t **: one address, of all the pairs (512 bytes each) in a row */
static void **host_pairs(Held *h, uint32_t guest, uint32_t n)
{
    uint32_t first = guest && n && n <= 4096 ? m32_rd(guest) : 0;
    void **pairs = first ? hold(h, n * sizeof *pairs) : NULL;
    for (uint32_t i = 0; pairs && i < n; i++)
        pairs[i] = (uint8_t *)m32_h(first) + 512 * i;
    return pairs;
}

static int sp_method(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    Method *m = __atomic_load_n(&g_methods[cpu->rip - OCERZ_DYLDAPI_LO], __ATOMIC_ACQUIRE);
    const char *w = m->word;
    char result = *w++;
    uint32_t record = 0;
    if (result == 'D' || result == 'R')
        record = (uint32_t)strtoul(w, (char **)&w, 10);
    if (result == 'D' || result == 'R')
        w++;   /* ':' or the registers' kind; every record there is so far comes in general ones */
    /* i386 takes a record of 1, 2, 4 or 8 bytes from eax and edx; for another the program hands an address ahead of `this`,
     * which the method returns and takes off the stack */
    int by_address = result == 'R' && record != 1 && record != 2 && record != 4 && record != 8;
    Call c = { .at = (uint32_t)cpu->gpr[OCERZ_RSP] + 4 };
    uint32_t to = by_address ? take(&c) : 0, self = take(&c);
    uint32_t number = self ? m32_rd(self + 4) : MAX_OBJECTS;
    Object *o = number < __atomic_load_n(&g_nobjects, __ATOMIC_ACQUIRE) && g_objects[number].guest == self ? &g_objects[number] : NULL;
    if (!o || result == '-') {
        char what[96];
        snprintf(what, sizeof what, "%s, method %d", m->of->name, m->slot);
        m32_log_once(o ? "steam: not carried over, answering 0:" : "steam: called for an object that is not Steam's:", what);
        m32_ret(cpu, 0, 0, by_address ? 4 : 0);
        return OCERZ_STEP_OK;
    }
    put(&c, (uint64_t)(uintptr_t)o->host);
    Held held = { .n = 0 };
    uint32_t last_address = 0, text_to = 0;
    const char *text = NULL;
    for (; *w; w++) {
        switch (*w) {
        case 'b': put(&c, (uint64_t)(int64_t)(int8_t)take(&c)); break;
        case 'B': put(&c, (uint8_t)take(&c)); break;
        case 'h': put(&c, (uint64_t)(int64_t)(int16_t)take(&c)); break;
        case 'H': put(&c, (uint16_t)take(&c)); break;
        case 'i': put(&c, (uint64_t)(int64_t)(int32_t)take(&c)); break;
        case 'u': put(&c, take(&c)); break;
        case 'l': case 'L': put(&c, take64(&c)); break;
        case 'f': put_fp(&c, take(&c)); break;
        case 'd': put_fp(&c, take64(&c)); break;
        case 'p': put(&c, (uint64_t)(uintptr_t)m32_host(last_address = take(&c))); break;
        case 'A': {
            uint32_t pairs = take(&c);
            put(&c, (uint64_t)(uintptr_t)host_pairs(&held, pairs, m32_rd(c.at)));
            break;
        }
        case 'T': put(&c, (uint64_t)(uintptr_t)host_texts(&held, take(&c))); break;
        case 'Z': put(&c, (text_to = take(&c)) != 0 ? (uint64_t)(uintptr_t)&text : 0); break;
        default: put(&c, (uint64_t)(uintptr_t)answer_for(*w, take(&c))); break;
        }
    }
    char version[96] = "";
    if (result == 'I' && last_address)
        snprintf(version, sizeof version, "%s", (const char *)m32_h(last_address));
    uint64_t x[8] = { 0 }, v[8] = { 0 };
    uint8_t bytes[64] __attribute__((aligned(16))) = { 0 };
    void *exception = NULL;
    const void *fn = (*(void *const *const *)o->host)[m->slot];
    m32_call_native_catching(fn, c.x, c.v, c.stack, (uint64_t)(c.ns + 1) / 2 * 16, result == 'R' && record > 16 ? bytes : NULL, x, v,
                             &exception);
    for (int i = 0; i < held.n; i++)
        free(held.at[i]);
    if (text_to)
        m32_wr(text_to, guest_text(text));
    uint64_t got = x[0];
    switch (result) {
    case 'v': m32_ret(cpu, 0, 0, 0); break;
    case 'B': m32_ret(cpu, (uint8_t)got, 0, 0); break;
    case 'b': m32_ret(cpu, (uint32_t)(int32_t)(int8_t)got, 0, 0); break;
    case 'H': m32_ret(cpu, (uint16_t)got, 0, 0); break;
    case 'h': m32_ret(cpu, (uint32_t)(int32_t)(int16_t)got, 0, 0); break;
    case 'l': case 'L': m32_ret64(cpu, got); break;
    case 'f': {
        float f;
        memcpy(&f, &v[0], 4);
        m32_ret_st0(cpu, f);
        break;
    }
    case 'd': {
        double d;
        memcpy(&d, &v[0], 8);
        m32_ret_st0(cpu, d);
        break;
    }
    case 'p': m32_ret(cpu, (uint32_t)(got = m32_handle((void *)(uintptr_t)got)), 0, 0); break;
    case 'S': m32_ret(cpu, (uint32_t)(got = guest_text((const char *)(uintptr_t)got)), 0, 0); break;
    case 'I': m32_ret(cpu, (uint32_t)(got = object_for((void *)(uintptr_t)got, version)), 0, 0); break;
    case 'D': m32_ret(cpu, (uint32_t)(got = guest_copy((const void *)(uintptr_t)got, record)), 0, 0); break;
    case 'R':
        if (record <= 16)
            memcpy(bytes, x, record);
        if (by_address) {
            if (to)
                memcpy(m32_h(to), bytes, record < sizeof bytes ? record : sizeof bytes);
            m32_ret(cpu, to, 0, 4);
        } else {
            memcpy(&got, bytes, 8);
            m32_ret64(cpu, got);
        }
        break;
    default: m32_ret(cpu, (uint32_t)got, 0, 0); break;   /* i, u */
    }
    if (!m->said && steam_log()) {
        m->said = 1;
        fprintf(stderr, "ocerz: m32: steam: first call of %s, method %d (%s) -> %#llx\n", m->of->name, m->slot, m->word,
                (unsigned long long)got);
    }
    return OCERZ_STEP_OK;
}

/* ---- interfaces -------------------------------------------------------------------------------------------------------------- */

/* the table of traps for a version, made when it is first asked for; 0 when there is no room */
static uint32_t table_for_locked(const Version *of)
{
    uint32_t *known = &g_tables[of - k_versions];
    if (*known)
        return *known;
    int n = 1;
    for (const char *p = of->words; *p; p++)
        n += *p == ' ';
    char *words = strdup(of->words), *next = words;
    Method *methods = calloc((size_t)n, sizeof *methods);
    uint32_t table = m32_static_alloc(4 * (uint32_t)n, 4);
    if (!words || !methods || !table)
        return 0;
    for (int i = 0; i < n; i++) {
        char *word = next, *end = strchr(next, ' ');
        if (end) {
            *end = 0;
            next = end + 1;
        }
        methods[i] = (Method){ of, word, i, 0 };
        char name[96];
        snprintf(name, sizeof name, "%s[%d]", of->name, i);
        uint32_t trap = m32_export_special(name, sp_method);
        if (!trap)
            return 0;
        __atomic_store_n(&g_methods[trap - (uint32_t)OCERZ_DYLDAPI_LO], &methods[i], __ATOMIC_RELEASE);
        m32_wr(table + 4 * (uint32_t)i, trap);
    }
    return *known = table;
}

static uint32_t object_for(void *host, const char *version)
{
    if (!host)
        return 0;
    const Version *of = NULL;
    for (int i = 0; i < NVERSIONS && !of; i++)
        if (!strcmp(k_versions[i].name, version))
            of = &k_versions[i];
    if (!of) {
        m32_log_once("steam: an interface the table does not have, answering 0:", version);
        return 0;
    }
    ocerz_lock(&g_lock);
    uint32_t g = 0;
    for (uint32_t i = 0; i < g_nobjects && !g; i++)
        if (g_objects[i].host == host && g_objects[i].of == of)   /* one object may serve two versions */
            g = g_objects[i].guest;
    int made = !g;
    if (!g && g_nobjects < MAX_OBJECTS) {
        uint32_t table = table_for_locked(of);
        if (table && (g = m32_static_alloc(8, 4)) != 0) {
            m32_wr(g, table);
            m32_wr(g + 4, g_nobjects);
            g_objects[g_nobjects] = (Object){ host, of, g };
            __atomic_store_n(&g_nobjects, g_nobjects + 1, __ATOMIC_RELEASE);
        }
    }
    ocerz_unlock(&g_lock);
    if (made)
        m32_log_once(g ? "steam: the program has" : "steam: no room for", version);
    return g;
}

/* void *CreateInterface(const char *version, int *code) */
static int sp_create_interface(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    void *(*fn)(const char *, int *) = (void *(*)(const char *, int *))m32_rt_find("_CreateInterface");
    uint32_t name = m32_arg(cpu, 0), to = m32_arg(cpu, 1);
    char version[96];
    snprintf(version, sizeof version, "%s", name ? (const char *)m32_h(name) : "");
    int code = 0;
    uint32_t g = object_for(fn ? fn(version, &code) : NULL, version);
    if (to)
        m32_wr(to, (uint32_t)(g ? code : code ? code : 1));
    m32_ret(cpu, g, 0, 0);
    return OCERZ_STEP_OK;
}

/* bool Steam_BGetCallback(HSteamPipe, CallbackMsg_t *): {user, number, address of the record, its size}, 16 bytes in a 32-bit
 * program. The records themselves are packed to 4 bytes on both sides and hold no addresses, except those of the browser
 * (ISteamHTMLSurface, 4501 and on): these are not handed on. */
static int sp_get_callback(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    struct { int32_t user, number; uint8_t *record; int32_t size; } m = { 0 };
    static __thread uint32_t t_room, t_record;
    static uint8_t (*get)(int, void *);
    static uint8_t (*done)(int);
    if (!get) {
        done = (uint8_t (*)(int))m32_rt_find("_Steam_FreeLastCallback");
        get = (uint8_t (*)(int, void *))m32_rt_find("_Steam_BGetCallback");
    }
    int pipe = (int)m32_arg(cpu, 0);
    uint32_t to = m32_arg(cpu, 1);
    int got = get && get(pipe, &m);
    while (got && m.number > 4500 && m.number < 4600 && done) {
        m32_log_once("steam: a message of Steam's browser is not handed on", "");
        done(pipe);
        got = get(pipe, &m);
    }
    if (got && to) {
        uint32_t size = m.size > 0 && m.record ? (uint32_t)m.size : 0;
        if (size > t_room) {
            m32_free(t_record);
            t_room = size < 1024 ? 1024 : (size * 2 + 15) & ~15u;
            t_record = m32_malloc(t_room);
            if (!t_record)
                t_room = 0;
        }
        if (size && t_record)
            memcpy(m32_h(t_record), m.record, size);
        m32_wr(to, (uint32_t)m.user);
        m32_wr(to + 4, (uint32_t)m.number);
        m32_wr(to + 8, t_record);
        m32_wr(to + 12, t_record ? size : 0);
        if (steam_log())
            fprintf(stderr, "ocerz: m32: steam: callback %d, %u bytes\n", m.number, size);
    }
    m32_ret(cpu, got ? 1 : 0, 0, 0);
    return OCERZ_STEP_OK;
}

/* crash reports are not sent from here (Breakpad would take the runtime's signal handlers) */
static int sp_nothing(struct OcerzVM *vm, OcerzCPU *cpu)
{
    (void)vm;
    m32_ret(cpu, 0, 0, 0);
    return OCERZ_STEP_OK;
}

/* ---- the library ------------------------------------------------------------------------------------------------------------- */

static uint32_t g_library;

/* Asked before the path is looked up: the file is not there, the runtime stands in for it - in Steam mode only. */
uint32_t m32_steam_dlopen(const char *path)
{
    const char *leaf = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    if (strcmp(leaf, "steamclient.dylib") != 0 || !m32_rt_find("_CreateInterface"))
        return 0;
    ocerz_lock(&g_lock);
    if (!g_library && (g_library = m32_static_alloc(8, 4)) != 0)
        m32_wr(g_library, 0x4d525453u);   /* not the magic of a system library's handle */
    ocerz_unlock(&g_lock);
    m32_log_once("steam: the runtime's client stands in for", path);
    return g_library;
}

uint32_t m32_steam_dlsym(uint32_t handle, const char *symbol)
{
    if (!handle || handle != g_library)
        return 0;
    static const struct { const char *name; M32Special fn; const char *note; } k[] = {
        { "_CreateInterface", sp_create_interface, NULL },
        { "_Steam_BGetCallback", sp_get_callback, NULL },
        { "_Steam_FreeLastCallback", NULL, "B(i)" },
        { "_Steam_GetAPICallResult", NULL, "B(iLpiip)" },
        { "_Steam_ReleaseThreadLocalMemory", NULL, "v(B)" },
        { "_Steam_IsKnownInterface", NULL, "B(p)" },
        { "_Steam_NotifyMissingInterface", NULL, "v(ip)" },
    };
    static uint32_t made[sizeof k / sizeof k[0]], nothing;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (strcmp(symbol, k[i].name) != 0)
            continue;
        if (!k[i].fn)
            return m32_export_hostfn(m32_rt_find(k[i].name), k[i].note, k[i].note);
        if (!made[i])
            made[i] = m32_export_special(k[i].name + 1, k[i].fn);
        return made[i];
    }
    if (strstr(symbol, "MiniDump") || !strncmp(symbol, "_Breakpad_", 10)) {
        if (!nothing)
            nothing = m32_export_special("Steam's crash reports", sp_nothing);
        return nothing;
    }
    m32_log_once("steam: the client has no", symbol + 1);
    return 0;
}
