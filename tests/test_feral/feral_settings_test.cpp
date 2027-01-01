// The settings file of a game Feral Interactive brought to the Mac (runtime/engines/feral/feral_settings.hpp): what the
// runtime writes into it before the game's first start and later. The texts are made up here. And what is read and changed in
// the memory of Deus Ex: Mankind Divided (glacier_resources.hpp, glacier_sweep.hpp), and how the turns with the OpenGL context
// are known (feral_turns.hpp).
#include <cstdio>

#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engines/feral/feral_settings.hpp"
#include "engines/feral/feral_turns.hpp"
#include "engines/feral/glacier_resources.hpp"
#include "engines/feral/glacier_sweep.hpp"

using namespace machlator::engines::feral;

static int g_failed = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    g_failed += !ok;
}
static bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
static size_t count(const std::string& text, const std::string& part) {
    size_t n = 0;
    for (size_t at = 0; (at = text.find(part, at)) != std::string::npos; at += part.size()) ++n;
    return n;
}

// The two functions of a turn, made up here from the places feral_turns.hpp looks for.
static void put(std::vector<uint8_t>& code, std::initializer_list<uint8_t> bytes, long number = -1) {
    code.insert(code.end(), bytes);
    for (int i = 0; number >= 0 && i < 4; ++i) code.push_back(static_cast<uint8_t>(number >> (8 * i)));
}
static std::vector<uint8_t> take_code(long ready, long context, long depth, long depth_after) {
    std::vector<uint8_t> c;
    put(c, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb});
    put(c, {0x48, 0x83, 0xbb}, ready);
    put(c, {0x00, 0x74, 0x40});
    put(c, {0x48, 0x8b, 0xbb}, context);
    put(c, {0xe8}, 0x1234);
    put(c, {0x41, 0x89, 0xc6});
    put(c, {0x8b, 0x8b}, depth);
    put(c, {0xff, 0xc1, 0x89, 0x8b}, depth_after);
    c.resize(80, 0x90);
    return c;
}
static std::vector<uint8_t> leave_code(long ready, long context, long depth) {
    std::vector<uint8_t> c;
    put(c, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb});
    put(c, {0x48, 0x83, 0xbb}, ready);
    put(c, {0x00, 0x74, 0x40});
    put(c, {0xff, 0x8b}, depth);
    put(c, {0x41, 0x0f, 0x95, 0xc6});
    put(c, {0x48, 0x8b, 0xbb}, context);
    put(c, {0xe8}, 0x1234);
    c.resize(80, 0x90);
    return c;
}
static void check_turns() {
    const TurnFields want{0x1200, 0x1210, 0x1218};
    const auto take = take_code(0x1200, 0x1210, 0x1218, 0x1218), leave = leave_code(0x1200, 0x1210, 0x1218);
    check(fields_of_take(take.data(), take.size()) == want, "the function that takes the context, by its fields");
    check(fields_of_leave(leave.data(), leave.size()) == want, "the one that leaves it");
    check(!fields_of_take(leave.data(), leave.size()) && !fields_of_leave(take.data(), take.size()), "neither is taken for the other");
    const auto odd = take_code(0x1200, 0x1210, 0x1218, 0x1220);
    check(!fields_of_take(odd.data(), odd.size()), "a count read here and written there is something else");
    bool cut = true;
    for (size_t n = 0; n < 49; ++n) cut = cut && !fields_of_take(take.data(), n);
    for (size_t n = 0; n < 38; ++n) cut = cut && !fields_of_leave(leave.data(), n);
    check(cut, "nothing is read behind the end");

    int context = 0, object = 0, other = 0;
    void *before[8] = {}, *now[8] = {};
    before[1] = now[1] = &other;
    now[3] = &context, now[6] = &object;
    TurnKeys keys;
    check(keys.taken(before, now, 8, &context, &object) && keys.context == 3 && keys.object == 6, "the two values of the thread a turn sets");
    now[1] = &object;
    check(!keys.taken(before, now, 8, &context, &object) && !keys.known(), "a value that was there before: not known");
    now[1] = &other, now[4] = &other;
    check(!keys.taken(before, now, 8, &context, &object), "a third value: not known");
    now[4] = &object;
    check(!keys.taken(before, now, 8, &context, &object), "the object in two places: not known");
    now[4] = now[6] = nullptr;
    check(!keys.taken(before, now, 8, &context, &object), "only one of them: not known");
}

// Code made up here with the places the repair looks for, `gap` bytes of nops between the count and the loops' ends.
static std::vector<uint8_t> sweep_code(size_t gap) {
    std::vector<uint8_t> code(16, 0x90);
    const auto put = [&](std::initializer_list<int> bytes) {
        for (int b : bytes) code.push_back(static_cast<uint8_t>(b));
    };
    put({0x41, 0xbe, 0x13, 0, 0, 0});
    const size_t outer = code.size();
    code.insert(code.end(), gap, 0x90);
    const auto jump_back = [&] {
        const int32_t by = static_cast<int32_t>(outer) - static_cast<int32_t>(code.size() + 5);
        put({0xe9, by & 255, by >> 8 & 255, by >> 16 & 255, by >> 24 & 255});
    };
    put({0xf7, 0xdb, 0x41, 0x89, 0xde});
    jump_back();
    put({0x41, 0xff, 0xce});
    jump_back();
    put({0x31, 0xc0, 0x48, 0x81, 0xc4, 0x88, 0, 0, 0, 0xc3});
    return code;
}

static void the_sweep_ends() {
    std::vector<uint8_t> code = sweep_code(0x200);
    const size_t ends = 16 + 6 + 0x200;
    const auto loop = find_sweep_loop(code.data(), code.size());
    check(loop && loop->count == 18 && loop->second_end == ends && loop->first_end == ends + 10, "the loop of the sweep is found");
    if (loop) {
        const std::vector<uint8_t> was = code;
        bound_sweep_loop(code.data(), *loop);
        const auto lands = [&](size_t at) { return code[at] == 0xeb && at + 2 + code[at + 1] == ends + 18; };
        check(lands(loop->second_end) && lands(loop->first_end), "both of its ends go to the answer \"they do not meet\"");
        check(code[18] == 0x7f && code[19] == 0 && code[16] == 0x41, "it may take 128 rounds");
        size_t changed = 0;
        for (size_t i = 0; i < code.size(); ++i) changed += code[i] != was[i];
        check(changed == 5 && !find_sweep_loop(code.data(), code.size()), "nothing else is changed, and nothing twice");
    }
    std::vector<uint8_t> two = sweep_code(0x200), other = two;
    two.insert(two.end(), other.begin(), other.end());
    check(!find_sweep_loop(two.data(), two.size()), "two such loops: neither is touched");
    other[18] = 0x14;
    check(!find_sweep_loop(other.data(), other.size()), "another count: not this loop");
    other = sweep_code(0x200);
    other[ends + 6] ^= 1;
    check(!find_sweep_loop(other.data(), other.size()), "the two jumps go to different places: not this loop");
    other = sweep_code(0x200);
    bool cut_is_refused = true;
    for (size_t n = 0; n < ends + 23; ++n) cut_is_refused &= !find_sweep_loop(other.data(), n);
    check(cut_is_refused && find_sweep_loop(other.data(), ends + 23), "code that ends in the middle of it");
    other = sweep_code(0x800);
    check(!find_sweep_loop(other.data(), other.size()), "a count too far away: not this loop");
}

// Resources laid out as Glacier's lie in memory: the scene needs a and b, both need c, which did not load; b needs nothing where d
// should be.
static void resources_that_failed() {
    struct Ref {
        uint32_t to[2], more[2], flags;
    };
    struct Resource {
        uint64_t first, number;
        uint8_t state, flags[3];
        char type[4];
        uint64_t last_use, counts;
        const Ref* refs;
        uint32_t n, room;
    };
    static_assert(sizeof(Ref) == 0x14 && sizeof(Resource) == 0x38);
    const auto to = [](const Resource* r) {
        Ref x{};
        std::memcpy(x.to, &r, sizeof(r));
        x.flags = 0x80000000;
        return x;
    };
    static Resource c{0, 0xC, 3, {}, {'T', 'X', 'E', 'T'}, 0, 0, nullptr, 0, 0}, good{0, 0xD, 4, {}, {'E', 'T', 'A', 'M'}, 0, 0, nullptr, 0, 0};
    static Resource waiting{0, 0xE, 1, {}, {'M', 'I', 'R', 'P'}, 0, 0, nullptr, 0, 0};
    static const Ref of_a[] = {to(&good), to(&c)}, of_b[] = {to(&c), to(nullptr)}, of_e[] = {to(&good), to(nullptr), to(&waiting)};
    static Resource a{0, 0xA, 3, {}, {'P', 'M', 'E', 'T'}, 0, 0, of_a, 2, 2}, b{0, 0xB, 3, {}, {'P', 'M', 'E', 'T'}, 0, 0, of_b, 2, 2};
    static Resource e{0, 0xF, 3, {}, {'U', 'L', 'B', 'T'}, 0, 0, of_e, 3, 3};
    static const Ref of_scene[] = {to(&a), to(&b), to(&good), to(&e)};
    static Resource scene{0, 1, 3, {}, {'P', 'M', 'E', 'T'}, 0, 0, of_scene, 4, 4};
    const auto read = [](void* into, uint64_t from, size_t n) {
        std::memcpy(into, reinterpret_cast<const void*>(from), n);
        return true;
    };
    const auto at = [](const Resource& r) { return reinterpret_cast<uint64_t>(&r); };
    const std::vector<std::string> l = failed_glacier_resources(read, {at(scene)});
    check(l.size() == 3 && l[0] == "of 5 looked at failed: TBLU 1, TEMP 3, TEXT 1; the first to fail: TBLU 1, TEXT 1", "what failed below a scene");
    check(l.size() == 3 && has(l[1], "TBLU 000000000000000f, needed by TEMP 0000000000000001, 3 references; not loaded: [1: nothing, flags 80000000]") &&
              has(l[1], "[2: PRIM 000000000000000e in state 1]"), "a resource that lacks one it needs");
    check(l.size() == 3 && l[2] == "TEXT 000000000000000c, needed by TEMP 000000000000000a, 0 references", "a resource that failed by itself, once");
    const std::vector<std::string> none{"of 0 looked at failed: none; the first to fail: none"};
    check(failed_glacier_resources([](void*, uint64_t, size_t) { return false; }, {at(scene)}) == none && failed_glacier_resources(read, {0x33}) == none,
          "nothing to read there");

    // The whole table, and a scene no library has: a resource without a type.
    static Resource lost{0, 0x77, 3, {}, {}, 0, 0, nullptr, 0, 0}, library{0, 0x99, 4, {}, {'B', 'I', 'L', 'H'}, 0, 0, nullptr, 0, 0};
    struct Same {
        int32_t size, count;
        const void* where;
    };
    struct Two {
        uint8_t taken[2];
        uint8_t at[16];
    };
    static Two of_one{{0, 1}, {}}, of_two{{1, 1}, {}};
    const Resource* p[] = {&lost, &c, &library};
    std::memcpy(of_one.at + 8, &p[0], 8);
    std::memcpy(of_two.at, &p[1], 16);
    static Same one{2, 1, &of_one}, two{2, 2, &of_two};
    static uint8_t places[4 + 4 * 16] = {1, 0, 0, 3};
    const Same* s[] = {&one, &two};
    std::memcpy(places + 4 + 8, &s[0], 8);
    std::memcpy(places + 4 + 3 * 16 + 8, &s[1], 8);
    static struct {
        int32_t begin, size, count, pad;
        const void* where;
    } table{0, 4, 2, 0, places};
    const std::vector<uint64_t> all = all_glacier_resources(read, reinterpret_cast<uint64_t>(&table));
    check(all.size() == 3 && all[0] == at(lost) && all[1] == at(c) && all[2] == at(library), "every resource in the table");
    table.size = 3;
    check(all_glacier_resources(read, reinterpret_cast<uint64_t>(&table)).empty(), "a size that is none");
    table.size = 4;

    static char path[200] = "assembly:/scenes/some/place.entity";
    static uint64_t asked[12] = {0x22, 0, 0x77};
    const char* const text = path;
    std::memcpy(&asked[1], &text, 8);
    static const void* params[3] = {nullptr, nullptr, asked};
    static uint64_t of_library[30] = {};
    of_library[0xe8 / 8] = at(library);
    static struct {
        const void* where;
        uint32_t count;
        int32_t room;
    } libraries{of_library, 1, -1};
    constexpr uint64_t kSlide = 0x5000;
    static uint64_t command[12] = {0x1052e5138 + kSlide, reinterpret_cast<uint64_t>(params)};
    command[11] = at(lost);
    const auto placed = [&](void* into, uint64_t from, size_t n) {  // two objects at the addresses they have in the game
        if (from >= 0x10701f718 + kSlide && from < 0x10701f718 + kSlide + sizeof(table)) {
            std::memcpy(into, reinterpret_cast<const uint8_t*>(&table) + (from - 0x10701f718 - kSlide), n);
        } else if (from >= 0x10701fe48 + kSlide && from < 0x10701fe48 + kSlide + sizeof(libraries)) {
            std::memcpy(into, reinterpret_cast<const uint8_t*>(&libraries) + (from - 0x10701fe48 - kSlide), n);
        } else {
            std::memcpy(into, reinterpret_cast<const void*>(from), n);
        }
        return true;
    };
    const std::vector<std::string> d = scene_that_failed(placed, reinterpret_cast<uint64_t>(command));
    check(d.size() == 6 && d[0] == "ZPreloadResourceSceneCommand, its resource (in no library) 0000000000000077 in state 3, 0 references", "the scene's own resource");
    check(d.size() == 6 && d[1].starts_with("asked for: 22 'assembly:/scenes/some/place.entity' 77 0"), "what it was asked for");
    check(d.size() == 6 && d[2] == "1 libraries: HLIB 0000000000000099", "the libraries there are");
    check(d.size() == 6 && d[3] == "of 3 looked at failed: (in no library) 1, TEXT 1; the first to fail: (in no library) 1, TEXT 1", "all that failed");
    command[0] = 0x123456;
    const std::vector<std::string> other = scene_that_failed(placed, reinterpret_cast<uint64_t>(command));
    check(other.size() == 4 && other[0].starts_with("an object of another kind") && other[3] == "(in no library) 0000000000000077, 0 references",
          "a scene of a kind not known: what is below it");
}

// A program made up here: the class every game's comes from, then the game's own, with a near and a far jump.
static void names_of_a_game() {
    std::vector<uint8_t> code(8, 0x90);
    std::vector<std::pair<size_t, std::string>> names;
    const auto answers = [&](const char* question, bool far, const char* name) {
        put(code, {0x55, 0x48, 0x89, 0xe5, 0x81, 0xfe, uint8_t(question[3]), uint8_t(question[2]), uint8_t(question[1]), uint8_t(question[0])});
        if (far) put(code, {0x0f, 0x85, 1, 1, 0, 0});
        else put(code, {0x75, 0x20});
        put(code, {0x48, 0x8d, 0x05, 0, 0, 0, 0});
        names.push_back({code.size(), name});
        put(code, {0x5d, 0xc3});
    };
    answers("cnam", true, "Company Name");
    answers("pnam", true, "Product Name");
    answers("cnam", false, "Some & Maker");
    answers("pnam", true, "Some Game");
    answers("cnam", true, "Somebody Else");
    for (const auto& [at, name] : names) {
        const auto by = static_cast<uint32_t>(code.size() - at);
        std::memcpy(code.data() + at - 4, &by, 4);
        code.insert(code.end(), name.begin(), name.end());
        code.push_back(0);
    }
    const std::string_view program(reinterpret_cast<const char*>(code.data()), code.size());
    check(name_in_program(program, "cnam") == "Some & Maker" && name_in_program(program, "pnam") == "Some Game", "who made a game, and its name");
    check(name_in_program(program, "orpr").empty() && name_in_program({}, "cnam").empty(), "a question it does not know");
    bool cut = true;
    for (size_t n = 0; n < names[2].first + 2; ++n) cut = cut && name_in_program(program.substr(0, n), "cnam").empty();
    check(cut, "nothing is read behind the end of a program");
}

// The game's place in a file that is there already.
static void places_in_a_file() {
    const std::string wrong = [] {
        std::string t;
        without_options_window(t, setup_of(t, "Somebody Else", "Some Game"), 1920, 1080);
        return t;
    }();
    std::string t = wrong;
    const size_t setup = setup_of(t, "Some & Maker", "Some Game");
    check(setup != std::string::npos && count(t, "\"Setup\"") == 2 && has(t, "<key name=\"Some &amp; Maker\">"), "another maker's key beside the first");
    check(without_options_window(t, setup, 1280, 720) && count(t, "\"ScreenW\"") == 2 && has(t, ">1280<") && has(t, ">1920<"),
          "its values do not touch the other's");
    check(count(t, "<key ") == 8 && count(t, "</key>") == 8, "every key is closed");
    const std::string whole = t;
    check(setup_of(t, "Some & Maker", "Some Game") == setup && t == whole, "found the next time");
    check(setup_of(t, "Somebody Else", "Some Game") > setup && t == whole, "and so is the other");

    std::string flat = "<registry><key name=\"HKEY_CURRENT_USER\"><key name=\"Software\"/></key></registry>";
    const size_t in = setup_of(flat, "M", "G");
    check(in != std::string::npos && set_number(flat, in, "First", 1) && count(flat, "<key ") == 5 && count(flat, "</key>") == 5, "keys without lines, one empty");
    std::string deep = "<registry>\n    <key name=\"HKEY_LOCAL_MACHINE\">\n        <key name=\"Software\">\n        </key>\n    </key>\n</registry>\n";
    check(setup_of(deep, "M", "G") != std::string::npos && count(deep, "\"Software\"") == 2, "a key of that name elsewhere is not the one");
    std::string inner = "<registry>\n<key name=\"Setup\">\n<key name=\"More\">\n<value name=\"First\" type=\"integer\">7</value>\n</key>\n"
                        "<value name=\"First\" type=\"integer\">3</value>\n</key>\n</registry>\n";
    check(set_number(inner, inner.find("Setup\">") + 7, "First", 1) && has(inner, ">7<") && has(inner, ">1<") && !has(inner, ">3<"),
          "a value of a key inside is left alone");
    std::string no = "something else";
    check(setup_of(no, "M", "G") == std::string::npos && no == "something else", "a file of another kind stays as it is");
    std::string open = "<registry>\n<key name=\"HKEY_CURRENT_USER\">\n</registry>\n";
    const std::string was = open;
    check(setup_of(open, "M", "G") == std::string::npos && open == was, "and so does one with a key that never ends");
}

int main() {
    resources_that_failed();
    the_sweep_ends();
    names_of_a_game();
    places_in_a_file();
    std::string t;
    const size_t setup = setup_of(t, "Some Maker", "Some Game");
    check(t.starts_with("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<registry>\n") && t.ends_with("</registry>\n"), "a file for a game without one");
    check(count(t, "<key ") == 5 && count(t, "</key>") == 5, "its keys closed");
    check(has(t, "                    <key name=\"Setup\">\n                    </key>\n"), "the last of them empty");
    check(t.find("\"Some Maker\"") < t.find("\"Some Game\""), "the game inside its maker's key");

    check(set_number(t, setup, "First", 1) && set_number(t, setup, "Second", 0), "two values put in");
    check(has(t, "<key name=\"Setup\">\n                        <value name=\"Second\" type=\"integer\">0</value>\n"
                 "                        <value name=\"First\" type=\"integer\">1</value>\n                    </key>"),
          "each on a line of its own, set in as the game does");
    const std::string before = t;
    check(set_number(t, setup, "First", 1) && t == before, "the same value again changes nothing");
    check(set_number(t, setup, "First", 25) && has(t, "\"First\" type=\"integer\">25</value>") && count(t, "\"First\"") == 1, "another value takes its place");

    std::string other = "<registry>\n    <key name=\"Setup\">\n    </key>\n    <key name=\"More\">\n"
                        "        <value name=\"First\" type=\"integer\">7</value>\n    </key>\n</registry>\n";
    check(set_number(other, other.find("Setup\">") + 7, "First", 1) && has(other, ">7</value>") && has(other, "\"First\" type=\"integer\">1</value>"),
          "a value of the same name in another key is left alone");
    std::string none = "<registry>\n</registry>\n";
    check(!set_number(none, std::string::npos, "First", 1) && none == "<registry>\n</registry>\n", "no place for a value: the file stays as it is");
    std::string broken = "<key name=\"Setup\"><value name=\"First\" type=\"integer\">1";
    const std::string was = broken;
    check(!set_number(broken, broken.find("Setup\">") + 7, "First", 2) && broken == was, "and so does a broken one");

    std::string size;
    check(setup_of(size, "Some Maker", "Some Game") == setup && set_number(size, setup, "ScreenW", 1600) &&
              set_number(size, setup, "ScreenH", 900) && set_number(size, setup, "Volume", 7) && without_options_window(size, setup, 1920, 1080),
          "the options window's part");
    check(has(size, "\"GameOptionsDialogShown\" type=\"integer\">1<") && has(size, "\"GameOptionsDialogShouldShow\" type=\"integer\">0<"),
          "the window stays away");
    check(has(size, "\"ScreenW\" type=\"integer\">1920<") && has(size, "\"ScreenH\" type=\"integer\">1080<") && count(size, "\"ScreenW\"") == 1,
          "the picture has the screen's size");
    check(has(size, "\"Volume\" type=\"integer\">7<"), "the player's other settings stay");
    const std::string again = size;
    check(without_options_window(size, setup, 1920, 1080) && size == again, "nothing to write the next time");
    check(without_options_window(size, setup, 0, 0) && size == again, "no size known: the old one stays");
    check(!without_options_window(none, std::string::npos, 1920, 1080), "no such key: nothing is done");
    check_turns();
    std::printf("%s\n", g_failed ? "failed" : "all passed");
    return g_failed != 0;
}
