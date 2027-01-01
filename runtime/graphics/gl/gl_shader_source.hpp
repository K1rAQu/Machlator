#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// GLSL that Apple's compiler takes and Mesa's does not. A shader's output declared with a value,
//     out vec4 v[2] = vec4[2](vec4(0.0), vec4(0.0));
// is refused by Mesa ("cannot initialize vertex shader output"), and the game then draws nothing with that program. The
// value goes to the start of main() instead, which is when a global's value is given anyway.
//     #version 410 core
//     out vec4 vControlPoint[][3];
// is refused too: arrays of arrays came with GLSL 4.30, and a Mac, whose OpenGL ends at 4.1, takes them all the same.
// Tessellation shaders are full of them, one array for the patch's points and one for what each has. Mesa has an
// extension for it, which the source then asks for.
// Used by gl_entry.cpp and tests/test_gl_frames; no OpenGL in here.
namespace machlator::gfx::gl {

namespace shader_source_detail {

struct Edit {
    size_t at = 0, length = 0;  // what goes
    std::string text;           // what comes instead
};

inline bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// The source with comments and preprocessor lines as spaces (line ends stay), so that every position is the source's.
inline std::string code_only(std::string_view s) {
    std::string out(s);
    const auto blank = [&](size_t from, size_t to) {
        for (size_t i = from; i < to && i < out.size(); ++i) {
            if (out[i] != '\n') out[i] = ' ';
        }
    };
    bool line_start = true;
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const size_t end = s.find("*/", i + 2);
            const size_t stop = end == std::string_view::npos ? s.size() : end + 2;
            blank(i, stop);
            i = stop;
            continue;
        }
        const bool comment = c == '/' && i + 1 < s.size() && s[i + 1] == '/';
        if (comment || (c == '#' && line_start)) {
            size_t end = i;
            while (end < s.size() && (s[end] != '\n' || (end > 0 && s[end - 1] == '\\'))) ++end;
            blank(i, end);
            i = end;
            continue;
        }
        if (c == '\n') line_start = true;
        else if (c != ' ' && c != '\t' && c != '\r') line_start = false;
        ++i;
    }
    return out;
}

// A statement outside every function, [from, to) without its ';': one that declares outputs with values adds the edits
// that take the values away and says in `assign` what main() has to do.
inline void read_declaration(const std::string& code, size_t from, size_t to, std::vector<Edit>& edits,
                             std::string& assign) {
    int depth = 0;
    bool output = false;
    size_t name_from = 0, name_to = 0;  // the last word outside brackets: before '=', the name that is declared
    size_t value_from = 0, equals = 0;
    const auto end_of_one = [&](size_t end) {
        if (value_from) {
            assign += code.substr(name_from, name_to - name_from) + " = " + code.substr(value_from, end - value_from) + "; ";
            edits.push_back({equals, end - equals, {}});
        }
        value_from = 0;
    };
    for (size_t i = from; i < to; ++i) {
        const char c = code[i];
        if (c == '(' || c == '[' || c == '{') {
            // A block ("out Name { ... }") has no values, and a function's "out" parameters are no outputs.
            if (c == '{' || (c == '(' && output && !value_from)) return;
            ++depth;
        } else if (c == ')' || c == ']') {
            --depth;
        } else if (depth == 0 && !value_from && is_word(c)) {
            name_from = i;
            while (i < to && is_word(code[i])) ++i;
            name_to = i--;
            if (code.compare(name_from, name_to - name_from, "out") == 0) output = true;
        } else if (depth == 0 && !value_from && c == '=') {
            if (!output) return;
            equals = i;
            value_from = i + 1;
        } else if (depth == 0 && c == ',' && output) {
            end_of_one(i);
        }
    }
    end_of_one(to);
}

}  // namespace shader_source_detail

// The source with the values of its outputs given in main(), or an empty string where nothing has to change.
inline std::string outputs_set_in_main(std::string_view source) {
    using namespace shader_source_detail;
    if (source.find("out") == std::string_view::npos) return {};
    const std::string code = code_only(source);
    std::vector<Edit> edits;
    std::vector<size_t> mains;  // just after main()'s '{'
    std::string defines;        // what each declaration left to do, as macros: one inside an #if that is off leaves none
    int braces = 0, parens = 0, count = 0;
    size_t start = 0;  // of the statement
    for (size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        if (c == '(') ++parens;
        if (c == ')') --parens;
        if (c == '{') {
            if (braces++ == 0) {
                size_t w = start;
                while (w < i && !(code.compare(w, 4, "main") == 0 && (w == 0 || !is_word(code[w - 1])) &&
                                  !is_word(code[w + 4]))) ++w;
                if (w < i && code.find('=', start) >= i) mains.push_back(i + 1);
            }
            continue;
        }
        if (c == '}') {
            // Also the end of a block that a ';' or a name still follows: that rest declares no value.
            if (--braces == 0) start = i + 1;
            continue;
        }
        if (c != ';' || braces != 0 || parens != 0) continue;
        std::string assign;
        read_declaration(code, start, i, edits, assign);
        if (!assign.empty()) {
            for (char& ch : assign) {
                if (ch == '\n' || ch == '\r') ch = ' ';
            }
            const std::string n = std::to_string(count++);
            edits.push_back({i + 1, 0, "\n#define mlr_set_out_" + n + " " + assign + "\n"});
            defines += "\n#ifdef mlr_set_out_" + n + "\nmlr_set_out_" + n + "\n#endif\n";
        }
        start = i + 1;
    }
    if (count == 0 || mains.empty()) return {};  // without main() here the host's own message stands
    for (const size_t at : mains) edits.push_back({at, 0, defines});

    std::string out;
    out.reserve(source.size() + edits.size() * 64 + defines.size());
    size_t done = 0;
    for (const Edit& e : edits) {
        if (e.at < done) return {};  // a main() above a declaration: the host's own message stands here too
        out.append(source.substr(done, e.at - done));
        out += e.text;
        done = e.at + e.length;
    }
    out.append(source.substr(done));
    return out;
}

// The source with the extension for arrays of arrays asked for, or an empty string where it has none (or asks by itself).
// An element of a matrix in an array, m[1][2], looks the same and gets the line as well: it changes nothing there.
inline std::string arrays_of_arrays_allowed(std::string_view source) {
    using namespace shader_source_detail;
    if (source.find(']') == std::string_view::npos || source.find("arrays_of_arrays") != std::string_view::npos) return {};
    // #version comes first in a source, after nothing but spaces and comments; the line goes behind it.
    size_t at = 0;
    for (;;) {
        at = source.find_first_not_of(" \t\r\n", at);
        if (at == std::string_view::npos) return {};
        if (source.compare(at, 2, "//") == 0) at = source.find('\n', at);
        else if (source.compare(at, 2, "/*") == 0) at = source.find("*/", at + 2);
        else break;
        if (at == std::string_view::npos) return {};
        at += source[at] == '*' ? 2 : 0;
    }
    if (source[at] != '#') return {};
    at = source.find_first_not_of(" \t", at + 1);
    if (at == std::string_view::npos || source.compare(at, 7, "version") != 0) return {};
    at = source.find_first_not_of(" \t", at + 7);
    int version = 0;
    for (; at < source.size() && source[at] >= '0' && source[at] <= '9' && version < 1000; ++at) version = version * 10 + source[at] - '0';
    at = source.find('\n', at);
    if (version >= 430 || at == std::string_view::npos) return {};

    // a[2][3], and vec4[3] a[2]: after a ']', perhaps a name, then a '['.
    const std::string code = code_only(source);
    for (size_t i = code.find(']'); i != std::string::npos; i = code.find(']', i + 1)) {
        size_t n = code.find_first_not_of(" \t\r\n", i + 1);
        while (n != std::string::npos && n < code.size() && is_word(code[n])) ++n;
        if (n != std::string::npos) n = code.find_first_not_of(" \t\r\n", n);
        if (n == std::string::npos || code[n] != '[') continue;
        std::string out(source.substr(0, at + 1));
        out += "#extension GL_ARB_arrays_of_arrays : enable\n";
        out.append(source.substr(at + 1));
        return out;
    }
    return {};
}

}  // namespace machlator::gfx::gl
