// The C++ library of a 32-bit program: static initialisers, strings, containers, streams, files, numbers.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "start.h"

// --- before main
static std::string g_order;
struct Early {
    explicit Early(const char* name) { g_order += name; }
};
static Early g_first("1"), g_second("2");
static const std::vector<std::string> g_words(3, "early");
static std::map<std::string, int>& counts()
{
    static std::map<std::string, int> s_counts;  // made on the first call, under __cxa_guard_acquire
    return s_counts;
}

// --- a program's own allocator, which the library has to use as well
#if __cplusplus >= 201103L
#define MAY_FAIL
#else
#define MAY_FAIL throw(std::bad_alloc)
#endif
static int g_news, g_deletes;
void* operator new(size_t n) MAY_FAIL
{
    ++g_news;
    return malloc(n ? n : 1);
}
void operator delete(void* p) throw()
{
    if (p) ++g_deletes;
    free(p);
}
void* operator new[](size_t n) MAY_FAIL { return operator new(n); }
void operator delete[](void* p) throw() { operator delete(p); }

static void strings()
{
    std::string s = "Mac OS X";
    s += " 10.6";
    s.insert(3, "intosh");
    check(s == "Macintosh OS X 10.6" && s.size() == 19, "a string is put together");
    check(s.find("OS") == 10 && s.rfind('.') == 17 && s.find("Windows") == std::string::npos, "and searched");
    std::string t = s.substr(10, 4), empty, copy = empty;
    s.replace(0, 9, "Mac");
    check(t == "OS X" && s == "Mac OS X 10.6" && copy.empty(), "parts, a replacement, the empty string");
    std::string big(100000, 'x');
    big[99999] = 'y';
    std::string shared = big;
    shared[0] = 'z';
    check(big[0] == 'x' && shared[0] == 'z' && shared.size() == 100000 && shared > big, "copies are their own");
    std::wstring w = L"wide \x0416";
    w += L'!';
    check(w.size() == 7 && w[5] == 0x416 && w.compare(L"wide") > 0, "wide strings");
    for (int i = 0; i < 1000; ++i) {
        std::string a, b(a), c;
        c = b;
        c.clear();
        std::string().swap(c);
    }
    check(1, "a thousand empty strings come and go");
}

struct Less {
    bool operator()(const std::string& a, const std::string& b) const { return a.size() < b.size() || (a.size() == b.size() && a < b); }
};

static void containers()
{
    std::vector<int> v;
    for (int i = 0; i < 1000; ++i) v.push_back((i * 7919) % 1000);
    std::sort(v.begin(), v.end());
    check(v[0] == 0 && v[999] == 999 && std::accumulate(v.begin(), v.end(), 0) == 499500, "a vector sorted and added up");
    v.erase(std::remove_if(v.begin(), v.end(), std::bind2nd(std::greater<int>(), 9)), v.end());
    check(v.size() == 10 && std::binary_search(v.begin(), v.end(), 7), "and shortened");
    std::map<std::string, int> m;
    const char* const text[] = {"one", "two", "three", "two", "one", "two"};
    for (int i = 0; i < 6; ++i) ++m[text[i]];
    check(m.size() == 3 && m["two"] == 3 && m.begin()->first == "one" && m.find("four") == m.end(), "a map");
    std::set<std::string, Less> s(text, text + 6);
    check(s.size() == 3 && *s.rbegin() == "three", "a set with an order of its own");
    std::list<int> l(v.begin(), v.end());
    l.reverse();
    l.sort();
    l.unique();
    l.splice(l.begin(), l, --l.end());
    check(l.size() == 10 && l.front() == 9 && l.back() == 8, "a list");
    std::deque<double> d;
    for (int i = 0; i < 300; ++i) i & 1 ? d.push_back(i) : d.push_front(i);
    check(d.size() == 300 && d.front() == 298 && d.back() == 299 && d[150] == 1, "a deque");
    std::vector<bool> bits(77);
    bits[76] = true;
    check(std::count(bits.begin(), bits.end(), true) == 1 && bits[76], "a vector of bits");
    counts()["here"] = 5;
    check(counts()["here"] == 5 && counts().size() == 1, "a static made on its first use");
}

static void streams()
{
    std::ostringstream o;
    o << "i " << -5 << " u " << 4000000000u << " x " << std::hex << std::showbase << 255 << std::dec << " l " << 1234567890123LL << " b "
      << std::boolalpha << true << " c " << 'c' << " f " << 2.5f << " d " << std::setprecision(12) << 0.1 << " e " << std::scientific
      << std::setprecision(3) << 12345.678 << " w " << std::setw(6) << std::setfill('*') << 42;
    check(o.str() == "i -5 u 4000000000 x 0xff l 1234567890123 b true c c f 2.5 d 0.1 e 1.235e+04 w ****42", "a stream writes every kind");
    if (g_failed) printf("     %s\n", o.str().c_str());
    std::istringstream in("12 -7 3.25 word 0x1f 1e3 rest of the line\nnext");
    int a, b, x;
    double c, e;
    std::string word, line;
    in >> a >> b >> c >> word >> std::hex >> x >> e;
    std::getline(in, line);
    check(a == 12 && b == -7 && c == 3.25 && word == "word" && x == 31 && e == 1000, "and reads them");
    check(line == " rest of the line" && in.good(), "the rest of a line");
    in >> word;
    check(word == "next" && in.eof() && !(in >> a) && in.fail(), "the end of the stream");
    std::stringstream both;
    both << 1 << ' ' << 2 << ' ' << 3;
    std::vector<int> n((std::istream_iterator<int>(both)), std::istream_iterator<int>());
    check(n.size() == 3 && n[2] == 3, "iterators over a stream");
    std::wostringstream wide;
    wide << L"w" << 12 << L' ' << 1.5;
    check(wide.str() == L"w12 1.5", "a wide stream");
    std::cout << "ok   the program's output" << std::endl;
    std::cerr << "";
#ifdef __GLIBCXX__
    std::ostringstream bad;
    bad << (const char*)0;
    check(bad.bad(), "a null string spoils its stream");
#endif
}

static void files()
{
    const char* const name = "cxx_text.tmp";
    {
        std::ofstream out(name);
        check(out.is_open() && out.good(), "a file for writing");
        out << "first line\n" << 42 << ' ' << 1.5 << "\n";
        for (int i = 0; i < 3000; ++i) out << i << '\n';
    }
    {
        std::ifstream in(name);
        std::string line;
        int n;
        double d;
        std::getline(in, line);
        in >> n >> d;
        check(line == "first line" && n == 42 && d == 1.5, "and read again");
        int sum = 0, count = 0;
        while (in >> n) sum += n, ++count;
        check(count == 3000 && sum == 4498500 && in.eof(), "three thousand lines of it");
        in.clear();
        in.seekg(0, std::ios::end);
        const long size = in.tellg();
        in.seekg(6);
        in >> line;
        check(size == 11 + 7 + 13890 && line == "line", "places in the file");
    }
    {
        std::fstream f(name, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
        const unsigned words[4] = {1, 2, 0xffffffff, 0x0a0d0a00};
        f.write((const char*)words, sizeof words);
        f.seekg(0);
        unsigned back[4] = {0};
        f.read((char*)back, sizeof back);
        check(f.gcount() == 16 && memcmp(words, back, 16) == 0, "bytes in both directions");
        f.seekp(4);
        f.put('A');
        f.seekg(4);
        check(f.get() == 'A', "one byte changed");
    }
    std::ifstream none("there is no such file");
    check(!none && !none.is_open(), "a file that is not there");
    remove(name);
}

static void numbers()
{
    check(isalpha('q') && !isalpha('5') && isspace('\t') && toupper('z') == 'Z' && isxdigit('f') && !isupper('a'), "kinds of characters");
    std::string s = "MiXeD";
    std::transform(s.begin(), s.end(), s.begin(), (int (*)(int))tolower);
    check(s == "mixed", "a string in lower case");
    check(std::sqrt(2.0f) > 1.414f && std::abs(-2.5) == 2.5 && std::pow(2.0, 10) == 1024, "the overloaded functions of <cmath>");
    check(std::numeric_limits<long>::max() == 2147483647 && std::numeric_limits<long double>::digits == 64, "the limits of i386");
}

int main(int argc, char** argv)
{
    check(g_order == "12" && g_words.size() == 3 && g_words[2] == "early", "what is made before main");
    const int before = g_news - g_deletes;
    strings();
    containers();
    streams();
    files();
    numbers();
    check(g_news > 40 && g_news - g_deletes - before < 40, "the program's own operator new and delete");
    if (g_failed) printf("     %d made, %d kept\n", g_news, g_news - g_deletes - before);
    return done();
}
