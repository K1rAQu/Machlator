// The "game" of the libc++ bridge test: ordinary C++ built against libc++ headers set up as Apple's are (namespace __1,
// alternate string layout, Darwin's mbstate_t and ctype bits; see run_libcxx_test.py). Everything these headers leave
// undefined is an import that only the bridge answers.
#include <any>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <locale>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

static_assert(sizeof(std::string) == 24 && sizeof(std::wstring) == 24);
static_assert(sizeof(std::mbstate_t) == 128);
static_assert(sizeof(std::streampos) == 136);
static_assert(std::ctype_base::space == 0x4000 && sizeof(std::ctype_base::mask) == 4);

namespace {

int g_failed = 0;
int g_checks = 0;

#define CHECK(x)                                          \
    do {                                                  \
        ++g_checks;                                       \
        if (!(x)) {                                       \
            ++g_failed;                                   \
            printf("  FAILED line %d: %s\n", __LINE__, #x); \
        }                                                 \
    } while (0)

// Keeps the compiler from evaluating a string at compile time or keeping it in registers.
template <typename T>
T& opaque(T& v) {
    asm volatile("" : : "r"(&v) : "memory");
    return v;
}

void test_wstring() {
    std::wstring s;
    for (int i = 0; i < 1000; ++i) opaque(s).push_back(static_cast<wchar_t>(L'a' + i % 26));
    CHECK(s.size() == 1000 && s[0] == L'a' && s[999] == static_cast<wchar_t>(L'a' + 999 % 26));
    CHECK(opaque(s).find(L'c') == 2);
    CHECK(opaque(s).find(L'c', 3) == 28);
    CHECK(opaque(s).rfind(L'a') == 988);
    CHECK(opaque(s).find(L'#') == std::wstring::npos);

    std::wstring t = L"abcd";  // four characters: still in the object
    CHECK(opaque(t).size() == 4 && t == L"abcd");
    opaque(t).append(L"efgh");
    CHECK(t == L"abcdefgh");
    opaque(t).append(3, L'!');
    CHECK(t == L"abcdefgh!!!");
    opaque(t).insert(0, L">>");
    CHECK(t == L">>abcdefgh!!!");
    opaque(t).insert(2, 2, L'-');
    CHECK(t == L">>--abcdefgh!!!");
    opaque(t).insert(t.begin() + 1, L'|');
    CHECK(t == L">|>--abcdefgh!!!");
    opaque(t).erase(0, 5);
    CHECK(t == L"abcdefgh!!!");
    opaque(t).replace(1, 2, L"[a longer piece than before, so it grows]");
    CHECK(t == L"a[a longer piece than before, so it grows]defgh!!!");
    opaque(t).replace(1, 41, L"x");
    CHECK(t == L"axdefgh!!!");
    opaque(t).append(t);  // the source is the string itself, and the buffer moves
    CHECK(t == L"axdefgh!!!axdefgh!!!");
    opaque(t).insert(1, t.c_str());
    CHECK(t.size() == 40 && t.substr(0, 4) == L"aaxd");
    t = t.c_str() + 30;  // assignment from its own tail
    CHECK(t.size() == 10);
    t = L'z';
    CHECK(t == L"z");
    std::wstring u(t, 0, 1), v(t);
    CHECK(u == v && v.compare(L"z") == 0 && v.compare(L"y") > 0 && v.compare(L"zz") < 0);
    v = s;
    CHECK(v == s && v.substr(10, 5) == s.substr(10, 5));
    v.resize(3);
    CHECK(opaque(v).size() == 3);
    v.resize(6, L'.');
    CHECK(v == L"abc...");
    bool thrown = false;
    try {
        (void)opaque(v).at(6);
    } catch (const std::out_of_range&) {
        thrown = true;
    }
    CHECK(thrown);

    CHECK(std::to_wstring(-42) == L"-42" && std::to_wstring(18446744073709551615ull) == L"18446744073709551615");
    CHECK(std::to_wstring(1.5f) == L"1.500000");
    size_t used = 0;
    CHECK(std::stoi(std::wstring(L"123abc"), &used) == 123 && used == 3);
    CHECK(std::stof(std::wstring(L"2.5")) == 2.5f);
    CHECK(std::stoull(std::wstring(L"ffffffffffffffff"), nullptr, 16) == 18446744073709551615ull);
    thrown = false;
    try {
        std::stoi(std::wstring(L"none"));
    } catch (const std::invalid_argument&) {
        thrown = true;
    }
    CHECK(thrown);
}

void test_regex() {
    const std::wregex w(L"^(\\w+)\\s*=\\s*([[:digit:]]+)$");  // what ended the game: use_facet<collate<wchar_t>>
    std::wsmatch wm;
    const std::wstring line = L"stash_tab  = 1204";
    CHECK(std::regex_match(line, wm, w));
    CHECK(wm.size() == 3 && wm[1].str() == L"stash_tab" && wm[2].str() == L"1204");
    CHECK(!std::regex_match(std::wstring(L"stash tab = 12"), w));

    const std::regex c("(\\d+)\\.(\\d+)\\.(\\d+)([[:alpha:]]*)");
    std::smatch m;
    const std::string version = "Path 3.28.0c";
    CHECK(std::regex_search(version, m, c));
    CHECK(m.size() == 5 && m[1].str() == "3" && m[2].str() == "28" && m[4].str() == "c");
    CHECK(std::regex_match(std::string("HeLLo"), std::regex("hello", std::regex::icase)));
    CHECK(std::regex_replace(std::string("a  b \t c"), std::regex("\\s+"), "_") == "a_b_c");
    const std::wregex dots(L"a.c");
    CHECK(std::regex_match(std::wstring(L"abc"), dots) && !std::regex_match(std::wstring(L"a\nc"), dots));
    CHECK(std::regex_match(std::string("-"), std::regex("[[.hyphen.]]")));
    CHECK(std::regex_match(std::string("e"), std::regex("[[=e=]]")));
    CHECK(std::regex_match(std::string("m"), std::regex("[k-p]", std::regex::collate)));
}

void test_narrow_streams() {
    std::istringstream in("first  second\tthird 42 0.5");
    std::string a, b, c;
    int n = 0;
    double d = 0;
    in >> a >> b >> c >> n >> d;
    CHECK(a == "first" && b == "second" && c == "third" && n == 42 && d == 0.5);
    std::ostringstream out;
    out << "v" << 7 << ' ' << std::hex << 255 << ' ' << std::setw(4) << std::setfill('0') << 10;
    CHECK(out.str() == "v7 ff 000a");
}

void test_wide_streams() {
    std::wostringstream out;
    out << L"a " << 12 << L' ' << 2.5 << L' ' << true << L' ' << 7u << L' ' << 9ll;
    CHECK(out.str() == L"a 12 2.5 1 7 9");
    out << std::endl;
    CHECK(out.str().back() == L'\n');

    std::wstringstream io(L"alpha beta 17 3.25\nnext line");
    std::wstring a, b, rest;
    int n = 0;
    float f = 0;
    io >> a >> b >> n >> f;
    CHECK(a == L"alpha" && b == L"beta" && n == 17 && f == 3.25f);
    CHECK(io.peek() == L'\n');
    io.ignore(1);
    std::getline(io, rest);
    CHECK(rest == L"next line" && io.eof());
    io.clear();
    io.seekg(6);  // the game's own basic_stringbuf<wchar_t>::seekpos, with Darwin's fpos
    CHECK(io.tellg() == std::streampos(6));
    io >> a;
    CHECK(a == L"beta");
    io.seekg(-4, std::ios::end);
    wchar_t tail[5] = {};
    io.read(tail, 4);
    CHECK(io.gcount() == 4 && std::wstring(tail) == L"line");
    io.seekg(1000);
    CHECK(io.fail());
    std::wstringstream copy;
    copy << io.rdbuf();
    std::wistringstream words(L"  one,two");
    words >> std::ws;
    CHECK(words.get() == L'o');
    std::wstring hex;
    std::wistringstream(L"ff") >> std::hex >> n;
    CHECK(n == 255);
}

// A stream buffer of the game under a char stream: seekg / tellg reach its overrides.
struct MemoryBuf : std::streambuf {
    MemoryBuf(char* p, size_t n) { setg(p, p, p + n); }
    pos_type seekoff(off_type off, std::ios_base::seekdir way, std::ios_base::openmode) override {
        char* base = way == std::ios_base::beg ? eback() : way == std::ios_base::cur ? gptr() : egptr();
        if (base + off < eback() || base + off > egptr()) return pos_type(off_type(-1));
        setg(eback(), base + off, egptr());
        return pos_type(gptr() - eback());
    }
    pos_type seekpos(pos_type p, std::ios_base::openmode m) override { return seekoff(off_type(p), std::ios_base::beg, m); }
};

void test_custom_buffer() {
    char text[] = "0123456789";
    MemoryBuf buf(text, 10);
    std::istream in(&buf);
    in.seekg(0, std::ios::end);
    CHECK(in.tellg() == std::streampos(10));
    in.seekg(4);
    CHECK(in.get() == '4' && in.tellg() == std::streampos(5));
    in.seekg(99);
    CHECK(in.fail());
}

void test_locale() {
    const auto& ct = std::use_facet<std::ctype<char>>(std::locale());
    CHECK(ct.is(std::ctype_base::space, ' ') && !ct.is(std::ctype_base::space, 'a'));
    CHECK(ct.is(std::ctype_base::alnum, '7') && ct.is(std::ctype_base::upper, 'Q') && ct.toupper('q') == 'Q');
    const auto& cw = std::use_facet<std::ctype<wchar_t>>(std::locale());
    CHECK(cw.is(std::ctype_base::digit, L'5') && !cw.is(std::ctype_base::digit, L'x') && cw.widen('k') == L'k');
    std::ctype_base::mask m[2] = {};
    const wchar_t pair[] = L"A ";
    cw.is(pair, pair + 2, m);
    CHECK((m[0] & std::ctype_base::upper) && (m[1] & std::ctype_base::space) && !(m[1] & std::ctype_base::upper));
    const auto& np = std::use_facet<std::numpunct<char>>(std::locale());
    CHECK(np.truename() == "true" && np.falsename() == "false" && np.grouping().empty() && np.decimal_point() == '.');
    const auto& nw = std::use_facet<std::numpunct<wchar_t>>(std::locale());
    CHECK(nw.truename() == L"true" && nw.thousands_sep() == L',');
    const std::string key = "some key that is too long for the inline buffer";
    const auto& co = std::use_facet<std::collate<char>>(std::locale());
    CHECK(co.transform(key.data(), key.data() + key.size()) == key);
    const char ab[] = "ab";
    CHECK(co.compare(ab, ab + 1, ab + 1, ab + 2) < 0);
    CHECK(std::isalpha(L'z', std::locale()) && std::tolower(L'Z', std::locale()) == L'z');

    const std::locale german("de_DE.UTF-8");  // a Mac has it, Android does not
    CHECK(std::use_facet<std::ctype<wchar_t>>(german).is(std::ctype_base::alpha, L'a'));
    bool refused = false;
    try {
        std::locale bad("no such locale");
    } catch (const std::runtime_error&) {
        refused = true;
    }
    CHECK(refused);
    // A facet the game got back from the locale goes into a new one.
    const std::locale mixed = std::locale().combine<std::ctype<char>>(german);
    std::istringstream in("x y");
    in.imbue(mixed);
    std::string a, b;
    in >> a >> b;
    CHECK(a == "x" && b == "y");

    std::tm tm{};
    std::wistringstream date(L"2026-12-14");
    date >> std::get_time(&tm, L"%Y-%m-%d");
    CHECK(!date.fail() && tm.tm_year == 126 && tm.tm_mon == 11 && tm.tm_mday == 14);
}

void test_errors() {
    try {
        throw std::system_error(std::error_code(2, std::generic_category()), std::string("opening a file"));
    } catch (const std::exception& e) {
        CHECK(std::string(e.what()).find("opening a file") == 0);
    }
    bool caught = false;
    try {
        throw std::overflow_error("too much");
    } catch (const std::runtime_error& e) {
        caught = std::string(e.what()) == "too much";
    }
    CHECK(caught && std::uncaught_exceptions() == 0);
    caught = false;
    std::any any = 5;
    try {
        (void)std::any_cast<std::string>(opaque(any));
    } catch (const std::bad_any_cast&) {
        caught = true;
    }
    CHECK(caught);
}

void test_files(const char* dir) {
    const std::filesystem::path p = std::filesystem::path(dir) / "Content.ggpk.part";
    CHECK(p.extension() == ".part" && std::filesystem::path("/a/.hidden").extension().empty());
    const auto space = std::filesystem::space(dir);
    CHECK(space.capacity > 0 && space.available <= space.capacity);
    const auto t = std::filesystem::last_write_time(dir);
    const auto now = std::filesystem::file_time_type::clock::now();
    CHECK(t <= now && now - t < std::chrono::hours(24 * 365));
}

}  // namespace

extern "C" int guest_main(const char* dir) {
    struct {
        const char* name;
        void (*fn)();
    } const tests[] = {{"wstring", &test_wstring},           {"regex", &test_regex},
                       {"char streams", &test_narrow_streams}, {"wide streams", &test_wide_streams},
                       {"own buffer", &test_custom_buffer},  {"locale", &test_locale},
                       {"errors", &test_errors}};
    for (const auto& t : tests) {
        const int before = g_failed;
        try {
            t.fn();
        } catch (const std::exception& e) {
            ++g_failed;
            printf("  exception: %s\n", e.what());
        }
        printf("%s: %s\n", t.name, g_failed == before ? "ok" : "FAILED");
    }
    test_files(dir);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
