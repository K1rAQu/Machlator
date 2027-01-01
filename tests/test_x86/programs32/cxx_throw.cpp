// Exceptions and run-time type information of a 32-bit C++ program: through its own frames, out of its library, and out of
// functions the runtime called, over the runtime's frames.
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>
#include <pthread.h>
#include "start.h"

extern "C" {
long bench_call_back(long (*fn)(long, void*), long n, void* arg);
long bench_call_back_held(long (*fn)(long, void*), long n, void* arg, int* left);  // *left counts a destructor of its own
}
#define NOINLINE __attribute__((noinline))

static std::string g_left;  // the objects destroyed, in order
struct Guard {
    char name;
    explicit Guard(char n) : name(n) {}
    ~Guard() { g_left += name; }
};

NOINLINE static int deep(int n, int a, int b, int c, double d)
{
    Guard g(char('a' + n));
    volatile int here[5] = {n, a, b, c, int(d)};
    if (n == 0) throw 42;
    const int below = deep(n - 1, a + 1, b * 3, c ^ n, d + 0.5);
    return below + here[1] * here[2] + here[3] + here[4];
}

NOINLINE static int roomy(int a, int n)
{
    Guard g('r');
    volatile char room[3000];  // a page and more would call for a probe of the stack
    room[n] = char(a);
    return deep(2, a, room[n], 7, 2.5) + room[n];
}

static void frames()
{
    int caught = 0, a = 3, b = 5, c = 7;
    for (int i = 0; i < 3; ++i) {
        g_left.clear();
        try {
            a += deep(4, i, b, c, 1.5);
        } catch (const char*) {
            caught = -100;
        } catch (int e) {
            caught += e + a + b * i + c;
        }
    }
    check(caught == 3 * 52 + 15 && g_left == "abcde", "through five frames, with their destructors and the catcher's variables");

    g_left.clear();
    caught = 0;
    try {
        a = roomy(b, 2500);
    } catch (int e) {
        caught = e;
    }
    check(caught == 42 && g_left == "abcr" && a == 3, "and through one with a large frame");

    struct Part {
        ~Part() { g_left += 'p'; }
    };
    struct Whole {
        Guard first;
        Part second;
        Whole() : first('f') { throw std::string("not made"); }
        ~Whole() { g_left += '!'; }
    };
    g_left.clear();
    std::string what;
    try {
        Whole w;
    } catch (std::string& s) {
        what = s;
    }
    check(g_left == "pf" && what == "not made", "a constructor that fails");
}

static std::string g_said;
struct Loud {
    ~Loud() { g_said += std::uncaught_exception() ? 'u' : 'n'; }
};
NOINLINE static void again()
{
    try {
        Loud l;
        throw std::out_of_range("first");
    } catch (std::logic_error& e) {
        g_said += e.what();
        Loud l;
        try {
            throw 5L;
        } catch (long) {
            g_said += "+inner";
        }
        throw;
    }
}
static void nested()
{
    g_said.clear();
    try {
        again();
    } catch (std::exception& e) {
        g_said += std::string("+") + e.what() + "+" + (typeid(e) == typeid(std::out_of_range) ? "same" : typeid(e).name());
    }
    check(g_said == "ufirst+innern+first+same" || g_said == "ufirst+inneru+first+same", "thrown again");
    if (g_failed) printf("     %s\n", g_said.c_str());
    int all = 0;
    try {
        try {
            throw 1.5;
        } catch (...) {
            ++all;
            throw 'c';
        }
    } catch (double) {
        all = 100;
    } catch (char c) {
        all += c;
    }
    check(all == 1 + 'c', "another one in its place");
}

// --- types
struct Shape {
    virtual ~Shape() {}
    virtual int sides() const { return 0; }
};
struct Named {
    int pad;
    std::string name;
    Named() : pad(1), name("named") {}
    virtual ~Named() {}
};
struct Square : Shape, Named {
    int sides() const { return 4; }
};
struct Base {
    int v;
    Base() : v(9) {}
    virtual ~Base() {}
};
struct Left : virtual Base {};
struct Right : virtual Base {
    int r;
};
struct Both : Left, Right {};
struct Alone {
    virtual ~Alone() {}
};

static void types()
{
    Square square;
    Shape* const s = &square;
    Named* const n = dynamic_cast<Named*>(s);
    check(n == static_cast<Named*>(&square) && n->name == "named" && dynamic_cast<Alone*>(s) == 0, "dynamic_cast across");
    check(dynamic_cast<void*>(n) == static_cast<void*>(&square) && dynamic_cast<Square*>(n)->sides() == 4, "and to the whole object");
    check(typeid(*s) == typeid(Square) && typeid(*s) != typeid(Shape) && std::string(typeid(Square).name()).find("Square") != std::string::npos,
          "typeid");
    Both both;
    Base* const b = &both;
    check(dynamic_cast<Right*>(b) == static_cast<Right*>(&both) && dynamic_cast<Left*>(dynamic_cast<Right*>(b)) == static_cast<Left*>(&both),
          "a virtual base");
    int caught = 0;
    try {
        dynamic_cast<Alone&>(*s).~Alone();
    } catch (std::bad_cast& e) {
        caught = e.what() != 0;
    }
    check(caught, "std::bad_cast");
    try {
        throw square;
    } catch (Named& e) {
        caught = e.pad + int(e.name.size());
    }
    check(caught == 6, "caught as its second base");
    try {
        throw &both;
    } catch (Base* e) {
        caught = e->v;
    }
    check(caught == 9, "a pointer to a derived object");
}

static void library()
{
    std::string what;
    std::vector<int> v(3);
    try {
        v.at(7) = 1;
    } catch (std::out_of_range& e) {
        what = "vector";
    }
    check(what == "vector", "std::out_of_range of a vector");
    try {
        std::string("short").substr(9);
    } catch (std::exception& e) {
        what = e.what();
    }
    check(what.find("basic_string") != std::string::npos, "and of a string, thrown in the library");
    std::istringstream in("word");
    in.exceptions(std::ios::failbit | std::ios::badbit);  // the libc++ of that time keeps a failure to itself without the second
    int n = 0;
    what.clear();
    try {
        in >> n;
    } catch (std::exception& e) {  // a stream's failure has two faces in the library of GCC
        what = e.what();
    }
    check(!what.empty() && in.fail(), "a stream that may throw");
    try {
        what = "none";
        volatile size_t much = 0xf0000000u;
        char* p = static_cast<char*>(operator new(much));
        p[0] = 1;
    } catch (std::bad_alloc& e) {
        what = "bad_alloc";
    }
    check(what == "bad_alloc", "std::bad_alloc");
}

// --- over the runtime's frames
struct Task {
    int depth, at;
    std::string log;
};
static long stops(long i, void* p)
{
    Task* const t = static_cast<Task*>(p);
    Guard g('s');
    if (i == t->at) throw std::runtime_error("stop");
    return i;
}
static long goes_deeper(long i, void* p)
{
    Task* const t = static_cast<Task*>(p);
    Guard g(char('0' + t->depth));
    if (t->depth == 0) throw std::string("bottom");
    --t->depth;
    int left = 0;
    const long r = bench_call_back_held(goes_deeper, 1, p, &left);
    return r + left;
}
static long keeps(long i, void*)
{
    try {
        if (i & 1) throw i;
    } catch (long e) {
        return e * 10;
    }
    return 0;
}
static long passes_on(long i, void* p)
{
    try {
        return bench_call_back(stops, 5, p);
    } catch (std::runtime_error&) {
        static_cast<Task*>(p)->log += "seen,";
        throw;
    }
}
static int fails(const void* a, const void* b)
{
    if (*static_cast<const int*>(a) == 77 || *static_cast<const int*>(b) == 77) throw 77;
    return *static_cast<const int*>(a) - *static_cast<const int*>(b);
}

static void callbacks()
{
    check(bench_call_back(keeps, 6, 0) == 90, "thrown and caught inside of a callback");
    Task t = {0, 3, ""};
    int left = 0, good = 0, a = 11, b = 13;
    for (int i = 0; i < 200; ++i) {
        g_left.clear();
        left = 0;
        try {
            a += int(bench_call_back_held(stops, 5, &t, &left));
        } catch (std::runtime_error& e) {
            good += std::string(e.what()) == "stop" && g_left == "ssss" && left == 1 && a == 11 && b == 13;
        }
    }
    check(good == 200, "out of a callback, two hundred times; the runtime's destructor ran");
    g_left.clear();
    t.depth = 5;
    std::string got;
    try {
        goes_deeper(0, &t);
    } catch (std::string& s) {
        got = s;
    }
    check(got == "bottom" && g_left == "012345", "through five callbacks inside of each other");
    int n = 0;
    try {
        bench_call_back(passes_on, 1, &t);
    } catch (std::exception& e) {
        n = t.log == "seen,";
    }
    check(n, "caught between two callbacks and thrown again");
    int numbers[64];
    for (int i = 0; i < 64; ++i) numbers[i] = (i * 37) % 100;
    numbers[40] = 77;
    try {
        n = 0;
        qsort(numbers, 64, sizeof(int), fails);
    } catch (int e) {
        n = e;
    }
    check(n == 77, "out of qsort");
    check(bench_call_back(keeps, 6, 0) == 90 && std::string("after").size() == 5, "and the program goes on");
}

static void* thread(void* p)
{
    int* const n = static_cast<int*>(p);
    for (int i = 0; i < 100; ++i) {
        try {
            deep(3, i, 2, 3, 4);
        } catch (int e) {
            *n += e;
        }
    }
    return p;
}

#if __cplusplus < 201103L
static void unexpected() { throw 3; }
static void promises() throw(int) { throw "a text"; }
static void specifications()
{
    std::set_unexpected(unexpected);
    int n = 0;
    try {
        promises();
    } catch (int e) {
        n = e;
    }
    check(n == 3, "a function's list of exceptions");
}
#else
static void specifications() {}
#endif

static void last()
{
    try {
        throw;
    } catch (std::runtime_error& e) {
        check(std::string(e.what()) == "nobody", "std::terminate for an exception nobody catches");
    }
    exit(done());
}
static long nobody(long, void*) { throw std::runtime_error("nobody"); }

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    frames();
    nested();
    types();
    library();
    callbacks();
    specifications();
    pthread_t threads[4];
    int sums[4] = {0};
    g_left.reserve(4096);
    for (int i = 0; i < 1; ++i) pthread_create(&threads[i], 0, thread, &sums[i]);
    for (int i = 0; i < 1; ++i) pthread_join(threads[i], 0);
    check(sums[0] == 4200, "in another thread");
    std::set_terminate(last);
    bench_call_back(nobody, 1, 0);
    check(0, "not reached");
    return done();
}
