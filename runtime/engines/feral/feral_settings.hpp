#pragma once

// The settings file of a game Feral Interactive brought to the Mac: Windows' registry as text, keys inside keys (see
// feral_port.cpp). Text in, text out: tested on the PC (tests/test_feral/run_feral_settings_test.py).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace machlator::engines::feral {

// ---- The two names under which a game keeps its settings, HKEY_CURRENT_USER\Software\<maker>\<game>\Setup. The maker is
// whoever wrote the game for Windows, and nothing outside the program says who that is: a function of its own answers a
// four-letter question, 'cnam' for the maker's name and 'pnam' for the game's.
//      cmp esi, 'cnam' ; jne ... ; lea rax, [rip + name] ; pop rbp ; ret
// The class it comes from has such a function too, with the answer "Company Name".
inline std::string name_in_program(std::string_view program, const char (&question)[5]) {
    const char compare[] = {'\x81', '\xfe', question[3], question[2], question[1], question[0]};
    const auto bytes = [&](size_t at, std::string_view want) { return program.substr(std::min(at, program.size()), want.size()) == want; };
    for (size_t at = 0; (at = program.find(std::string_view(compare, sizeof compare), at)) != std::string_view::npos; ++at) {
        size_t next = at + sizeof compare;
        next += bytes(next, "\x0f\x85") ? 6 : bytes(next, "\x75") ? 2 : 0;
        if (!bytes(next, "\x48\x8d\x05") || !bytes(next + 7, "\x5d\xc3")) continue;
        int32_t by = 0;
        std::memcpy(&by, program.data() + next + 3, 4);
        const int64_t from = static_cast<int64_t>(next) + 7 + by;
        if (from < 0 || from >= static_cast<int64_t>(program.size())) continue;
        const std::string_view rest = program.substr(static_cast<size_t>(from), 100);
        const std::string_view name = rest.substr(0, rest.find('\0'));
        bool plain = !name.empty() && name.size() < rest.size();
        for (const char c : name) plain = plain && static_cast<unsigned char>(c) >= 0x20;
        if (plain && name != "Company Name" && name != "Product Name") return std::string(name);
    }
    return {};
}

// ---- keys. What a key holds lies between its opening and its closing mark.
struct Inside {
    size_t from = std::string::npos, to = std::string::npos;
    explicit operator bool() const { return from != std::string::npos; }
};
constexpr std::string_view kOpen = "<key name=\"", kClose = "</key>";

// Where the key that begins to hold at `from` ends; npos in a broken file.
inline size_t end_of_key(std::string_view text, size_t from) {
    for (int depth = 0;;) {
        const size_t open = text.find("<key ", from), close = text.find(kClose, from);
        if (close == std::string_view::npos) return close;
        if (open < close) {
            const size_t mark = text.find('>', open);
            if (mark == std::string_view::npos) return mark;
            if (text[mark - 1] != '/') ++depth;
            from = mark + 1;
        } else {
            if (depth-- == 0) return close;
            from = close + kClose.size();
        }
    }
}

inline std::string marked(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

// The key `name` directly in another one; made as its first when it is not there.
inline Inside key_in(std::string& text, Inside in, std::string_view name) {
    const std::string want = std::string(kOpen) + marked(name) + '"';
    for (size_t at = in.from; (at = text.find("<key ", at)) < in.to;) {
        const size_t mark = text.find('>', at);
        if (mark == std::string::npos || mark > in.to) return {};
        const bool empty = text[mark - 1] == '/';
        const size_t end = empty ? mark : end_of_key(text, mark + 1);
        if (end == std::string::npos) return {};
        if (text.compare(at, want.size(), want) == 0) {
            if (!empty) return {mark + 1, end};
            text.replace(mark - 1, 2, std::string(">") + std::string(kClose));
            return {mark, mark};
        }
        at = end + 1;
    }
    const size_t line = text.rfind('\n', in.from - 1) + 1;  // 0 when it is the first line
    const std::string pad = std::string(text, line, std::min(text.find_first_not_of(" \t", line), text.size()) - line) + "    ";
    const std::string open = "\n" + pad + want + ">", close = "\n" + pad + std::string(kClose);
    text.insert(in.from, open + close);
    return {in.from + open.size(), in.from + open.size() + close.size() - kClose.size()};
}

// Where the game's "Setup" begins to hold its values; the way to it is made where there is none. An empty text becomes a file.
// npos: the text is none of these files, and stays as it is.
inline size_t setup_of(std::string& text, std::string_view maker, std::string_view game) {
    std::string out = text.empty() ? "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<registry>\n</registry>\n" : text;
    constexpr std::string_view kRegistry = "<registry>";
    const size_t begin = out.find(kRegistry), end = out.rfind("</registry>");
    if (begin == std::string::npos || end == std::string::npos || begin > end) return std::string::npos;
    Inside at{begin + kRegistry.size(), end};
    for (const std::string_view key : {std::string_view("HKEY_CURRENT_USER"), std::string_view("Software"), maker, game, std::string_view("Setup")}) {
        at = key_in(out, at, key);
        if (!at) return std::string::npos;
    }
    text = std::move(out);
    return at.from;
}

// Gives the whole number `name` of the key whose values begin at `setup` this value: put in when it is not there. False in a
// broken file, which stays as it is.
inline bool set_number(std::string& text, size_t setup, std::string_view name, int value) {
    const size_t end = setup <= text.size() ? end_of_key(text, setup) : std::string::npos;
    if (end == std::string::npos) return false;
    const std::string number = std::to_string(value);
    const std::string mark = "<value name=\"" + marked(name) + "\"";
    for (size_t at = setup; (at = std::min(text.find(mark, at), text.size())) < end; at += mark.size()) {
        if (end_of_key(text, at) != end) continue;  // a value of a key inside
        const size_t from = text.find('>', at), to = text.find("</value>", at);
        if (from >= to || to == std::string::npos) return false;
        text.replace(from + 1, to - from - 1, number);
        return true;
    }
    const size_t line = text.rfind('\n', setup - 1) + 1;  // 0 when it is the first line
    const std::string pad(text, line, text.find_first_not_of(" \t", line) - line);
    text.insert(setup, "\n" + pad + "    " + mark + " type=\"integer\">" + number + "</value>");
    return true;
}

// What the options window would have left behind (feral_port.cpp): not to be shown again, and the size of the picture. It is
// the screen's, the one display mode there is here. The games' own first choice is 1600x900, "or nearest good match", which
// the window finds and keeps. With a size no mode has, Sleeping Dogs takes the nearest and starts its graphics anew at the
// first frame, in the middle of loading, before the menus it tells of that are made: a crash.
inline bool without_options_window(std::string& text, size_t setup, int width, int height) {
    if (!set_number(text, setup, "GameOptionsDialogShown", 1) || !set_number(text, setup, "GameOptionsDialogShouldShow", 0)) return false;
    return width <= 0 || height <= 0 || (set_number(text, setup, "ScreenW", width) && set_number(text, setup, "ScreenH", height));
}

}  // namespace machlator::engines::feral
