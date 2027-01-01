// The C library's functions that take a locale, dates as text, and the ones a Mac has and a phone answers without: extended
// attributes, message catalogues, fstab. A dispatch source's own functions get its context.
#include "bench.h"

typedef struct { char opaque[128]; } mbstate_t;
typedef int wchar_t_;
typedef __builtin_va_list va_list;
typedef struct tm { int sec, min, hour, mday, mon, year, wday, yday, isdst; long gmtoff; char* zone; } tm;
void* newlocale(int, const char*, void*);
int freelocale(void*);
int mbtowc_l(wchar_t_*, const char*, size_t, void*);
int wctomb_l(char*, wchar_t_, void*);
size_t mbrlen_l(const char*, size_t, mbstate_t*, void*);
size_t mbrtowc_l(wchar_t_*, const char*, size_t, mbstate_t*, void*);
size_t wcrtomb_l(char*, wchar_t_, mbstate_t*, void*);
size_t mbsrtowcs_l(wchar_t_*, const char**, size_t, mbstate_t*, void*);
size_t mbsnrtowcs_l(wchar_t_*, const char**, size_t, size_t, mbstate_t*, void*);
size_t wcsnrtombs_l(char*, const wchar_t_**, size_t, size_t, mbstate_t*, void*);
int btowc_l(int, void*);
int wctob_l(int, void*);
int strcoll_l(const char*, const char*, void*);
int wcscoll_l(const wchar_t_*, const wchar_t_*, void*);
size_t wcsxfrm_l(wchar_t_*, const wchar_t_*, size_t, void*);
size_t strftime_l(char*, size_t, const char*, const tm*, void*);
int __maskrune_l(int, unsigned long, void*);
int ___tolower_l(int, void*);
int ___toupper_l(int, void*);
int ___mb_cur_max_l(void*);
char** localeconv_l(void*);
int sscanf_l(const char*, void*, const char*, ...);
int asprintf_l(char**, void*, const char*, ...);
int vasprintf_l(char**, void*, const char*, va_list);
int vsscanf_l(const char*, void*, const char*, va_list);
int vswprintf_l(wchar_t_*, size_t, void*, const wchar_t_*, va_list);
char* asctime_r(const tm*, char*);
char* ctime_r(const long*, char*);
char* strptime(const char*, const char*, tm*);
char* ctermid(char*);
char* initstate(unsigned, char*, size_t);
char* setstate(const char*);
long random(void);
void* copyfile_state_alloc(void);
int copyfile_state_free(void*);
void* catopen(const char*, int);
char* catgets(void*, int, int, const char*);
int catclose(void*);
int setfsent(void);
void* getfsent(void);
ssize_t listxattr(const char*, char*, size_t, int);
ssize_t fgetxattr(int, const char*, void*, size_t, uint32_t, int);
int* __error(void);
int getpid(void);
int open(const char*, int, ...);
int close(int);
int unlink(const char*);
int lchmod(const char*, unsigned short);

static int wide(wchar_t_* to, size_t n, void* l, const wchar_t_* format, ...)
{
    va_list a;
    __builtin_va_start(a, format);
    const int r = vswprintf_l(to, n, l, format, a);
    __builtin_va_end(a);
    return r;
}
static int text(char** to, void* l, const char* format, ...)
{
    va_list a;
    __builtin_va_start(a, format);
    const int r = vasprintf_l(to, l, format, a);
    __builtin_va_end(a);
    return r;
}
static int scan(const char* from, void* l, const char* format, ...)
{
    va_list a;
    __builtin_va_start(a, format);
    const int r = vsscanf_l(from, l, format, a);
    __builtin_va_end(a);
    return r;
}

static void letters(void* l)
{
    static const char kText[] = "a\xc3\xa9\xe2\x82\xacz";  // a, e with an accent, the euro sign, z
    wchar_t_ w = 0;
    check(mbtowc_l(&w, kText + 1, 4, l) == 2 && w == 0xe9, "mbtowc_l");
    char out[16] = {0};
    check(wctomb_l(out, 0x20ac, l) == 3 && !memcmp(out, kText + 3, 3), "wctomb_l");
    mbstate_t state;
    memset(&state, 0, sizeof state);
    check(mbrlen_l(kText + 3, 5, &state, l) == 3, "mbrlen_l");
    check(mbrtowc_l(&w, kText + 3, 1, &state, l) == (size_t)-2 && mbrtowc_l(&w, kText + 4, 2, &state, l) == 2 && w == 0x20ac,
          "mbrtowc_l goes on in the middle of a letter");
    memset(&state, 0, sizeof state);
    check(wcrtomb_l(out, 0xe9, &state, l) == 2 && !memcmp(out, kText + 1, 2), "wcrtomb_l");
    wchar_t_ all[8] = {0};
    const char* from = kText;
    check(mbsrtowcs_l(all, &from, 8, &state, l) == 4 && !from && all[2] == 0x20ac && all[3] == 'z', "mbsrtowcs_l");
    from = kText;
    memset(all, 0, sizeof all);
    check(mbsnrtowcs_l(all, &from, 3, 8, &state, l) == 2 && all[1] == 0xe9 && !all[2], "mbsnrtowcs_l reads no further than told");
    const wchar_t_ euro[] = {0x20ac, 'x', 0};
    const wchar_t_* wide_from = euro;
    check(wcsnrtombs_l(out, &wide_from, 2, sizeof out, &state, l) == 4 && out[3] == 'x', "wcsnrtombs_l");
    check(btowc_l('q', l) == 'q' && wctob_l('q', l) == 'q' && wctob_l(0x20ac, l) == -1, "btowc_l and wctob_l");
    check(___tolower_l('Q', l) == 'q' && ___toupper_l('q', l) == 'Q' && ___tolower_l('1', l) == '1', "tolower_l and toupper_l");
    check(__maskrune_l('Q', 0x100, l) && !__maskrune_l('7', 0x100, l) && __maskrune_l('7', 0x400, l) && !__maskrune_l(0x20ac, 0x100, l),
          "the classes of letters");
    check(___mb_cur_max_l(l) >= 4, "a letter is up to four bytes");
    char** const conv = localeconv_l(l);
    check(conv && !strcmp(conv[0], "."), "localeconv_l: the decimal point");
}

static void order(void* l)
{
    const wchar_t_ a[] = {'a', 'b', 0}, b[] = {'a', 'c', 0};
    check(strcoll_l("ab", "ac", l) < 0 && strcoll_l("b", "a", l) > 0 && !strcoll_l("x", "x", l), "strcoll_l");
    check(wcscoll_l(a, b, l) < 0 && wcscoll_l(b, a, l) > 0, "wcscoll_l");
    wchar_t_ key_a[8], key_b[8];
    check(wcsxfrm_l(key_a, a, 8, l) < 8 && wcsxfrm_l(key_b, b, 8, l) < 8 && key_a[0] == key_b[0] && key_a[1] < key_b[1], "wcsxfrm_l");
}

static void formats(void* l)
{
    int n = 0;
    double d = 0;
    char word[16] = {0};
    check(sscanf_l("17 2.5 end", l, "%d %lf %15s", &n, &d, word) == 3 && n == 17 && d == 2.5 && !strcmp(word, "end"), "sscanf_l");
    n = 0;
    check(scan("0x1f,9", l, "%x,%lf", &n, &d) == 2 && n == 31 && d == 9, "vsscanf_l");
    char* s = NULL;
    check(asprintf_l(&s, l, "%s %d %.2f %c", "one", 2, 3.0, '4') == 12 && !strcmp(s, "one 2 3.00 4"), "asprintf_l");
    free(s);
    s = NULL;
    check(text(&s, l, "%lld/%s", 1ll << 40, "x") == 15 && !strcmp(s, "1099511627776/x"), "vasprintf_l");
    free(s);
    const wchar_t_ format[] = {'%', 'd', '-', '%', '.', '1', 'f', 0};
    wchar_t_ to[16] = {0};
    check(wide(to, 16, l, format, 42, 1.5) == 6 && to[0] == '4' && to[2] == '-' && to[5] == '5' && !to[6], "vswprintf_l");
}

static void dates(void* l)
{
    tm t;
    memset(&t, 0, sizeof t);
    const char* const rest = strptime("2026-12-31 23:59:58 more", "%Y-%m-%d %H:%M:%S", &t);
    check(rest && !strcmp(rest, " more") && t.year == 126 && t.mon == 11 && t.mday == 31 && t.hour == 23 && t.sec == 58, "strptime");
    char to[64];
    check(strftime_l(to, sizeof to, "%d.%m.%Y %H:%M", &t, l) == 16 && !strcmp(to, "31.12.2026 23:59"), "strftime_l");
    t.wday = 4;
    check(asctime_r(&t, to) == to && !strcmp(to, "Thu Dec 31 23:59:58 2026\n"), "asctime_r");
    const long day = 86400 * 2;
    check(ctime_r(&day, to) == to && strlen(to) == 25 && to[24] == '\n', "ctime_r");
}

static void only_a_mac_has(void)
{
    char state[128], other[128];
    char* const before = initstate(5, state, sizeof state);
    const long first = random();
    initstate(5, other, sizeof other);
    check(random() == first, "initstate: the same numbers from the same seed");
    check(before && setstate(before) == other, "setstate gives the state before it back");
    void* const copying = copyfile_state_alloc();
    check(copying && copyfile_state_free(copying) == 0, "copyfile's state");
    void* const none = catopen("messages", 0);
    check(none == (void*)-1 && *__error() == 2 && !strcmp(catgets(none, 1, 1, "own text"), "own text") && catclose(none) == -1,
          "no catalogue of messages: the program's own text");
    check(!setfsent() && !getfsent(), "no fstab");
    char name[64];
    check(ctermid(name) == name && !strcmp(name, "/dev/tty"), "ctermid");
    snprintf(name, sizeof name, "/tmp/bench_locales_%d", getpid());  // the variants run side by side
    const int fd = open(name, 0x0201, 0644);  // O_WRONLY | O_CREAT
    check(fd >= 0 && listxattr(name, NULL, 0, 0) == 0, "a file has no extended attributes");
    check(fgetxattr(fd, "com.apple.test", NULL, 0, 0, 0) == -1 && *__error() == 93, "ENOATTR for one of them");
    check(lchmod(name, 0600) == 0, "lchmod");
    close(fd);
    unlink(name);
    check(listxattr(name, NULL, 0, 0) == -1 && *__error() == 2, "a file that is not there");
}

extern char _dispatch_source_type_timer;
void* dispatch_get_global_queue(long, unsigned long);
void* dispatch_source_create(const void*, uintptr_t, unsigned long, void*);
void dispatch_source_set_timer(void*, uint64_t, uint64_t, uint64_t);
void dispatch_source_set_event_handler_f(void*, void (*)(void*));
void dispatch_source_set_cancel_handler_f(void*, void (*)(void*));
void dispatch_source_cancel(void*);
void dispatch_set_context(void*, void*);
void dispatch_resume(void*);
void dispatch_release(void*);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_signal(void*);
long dispatch_semaphore_wait(void*, uint64_t);
uint64_t dispatch_time(uint64_t, int64_t);
static struct Told { void *due, *over; int times; } g_told;
static void on_due(void* p)
{
    struct Told* const t = p;
    if (t == &g_told && !t->times++) dispatch_semaphore_signal(t->due);
}
static void on_over(void* p)
{
    if (p == &g_told) dispatch_semaphore_signal(g_told.over);
}
static void sources(void)
{
    g_told.due = dispatch_semaphore_create(0);
    g_told.over = dispatch_semaphore_create(0);
    void* const s = dispatch_source_create(&_dispatch_source_type_timer, 0, 0, dispatch_get_global_queue(0, 0));
    dispatch_set_context(s, &g_told);
    dispatch_source_set_event_handler_f(s, on_due);
    dispatch_source_set_cancel_handler_f(s, on_over);
    dispatch_source_set_timer(s, dispatch_time(0, 1000000), 1000000, 0);
    dispatch_resume(s);
    check(dispatch_semaphore_wait(g_told.due, dispatch_time(0, 5000000000)) == 0, "a source's function gets its context");
    dispatch_source_cancel(s);
    check(dispatch_semaphore_wait(g_told.over, dispatch_time(0, 5000000000)) == 0, "and so does the one that is told of its end");
    dispatch_release(s);
}

int main(void)
{
    void* const l = newlocale(0x3f, "C", NULL);
    check(l != NULL, "newlocale");
    letters(l);
    letters(NULL);
    order(l);
    order(NULL);
    formats(l);
    dates(l);
    dates(NULL);
    only_a_mac_has();
    sources();
    freelocale(l);
    return finish();
}
