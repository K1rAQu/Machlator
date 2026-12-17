// runtime/graphics/metal/spirv_undef.hpp: undefined operands of a shader's calculations become zero.
#include "graphics/metal/spirv_undef.hpp"

#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <vector>

using machlator::gfx::metal::zero_undef_operands;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

struct Module {
    std::vector<uint32_t> w{0x07230203u, 0x00010600u, 0, 100, 0};
    size_t op(uint32_t code, std::initializer_list<uint32_t> operands) {
        const size_t at = w.size();
        w.push_back(static_cast<uint32_t>((operands.size() + 1) << 16) | code);
        w.insert(w.end(), operands.begin(), operands.end());
        return at;
    }
};
constexpr uint32_t kFloat = 10, kVec3 = 11, kStruct = 12, kPtr = 13, kVoid = 14, kFnType = 15;
// Ids 20 and up: constants, 40 and up: function body.
Module prologue() {
    Module m;
    m.op(17, {1});                 // OpCapability Shader
    m.op(22, {kFloat, 32});        // OpTypeFloat
    m.op(23, {kVec3, kFloat, 3});  // OpTypeVector
    m.op(30, {kStruct, kFloat});   // OpTypeStruct
    m.op(32, {kPtr, 7, kFloat});   // OpTypePointer Function
    m.op(19, {kVoid});
    m.op(33, {kFnType, kVoid});
    return m;
}
void begin(Module& m) {
    m.op(54, {kVoid, 40, 0, kFnType});
    m.op(248, {41});
}
void end(Module& m) {
    m.op(253, {});
    m.op(56, {});
}
constexpr uint32_t kUndef = (3u << 16) | 1u, kNull = (3u << 16) | 46u;
}  // namespace

int main(int argc, char** argv) {
    if (argc == 3) {  // a module from a file, for a driver's own compiler: <in.spv> <out.spv>
        std::ifstream in(argv[1], std::ios::binary);
        const std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<uint32_t> w(b.size() / 4);
        for (size_t i = 0; i < w.size() * 4; ++i) reinterpret_cast<char*>(w.data())[i] = b[i];
        const uint32_t n = zero_undef_operands(w);
        std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
        std::printf("%u undefined operand value(s) set to zero\n", n);
        return 0;
    }
    {
        // The tonemapper: FClamp(undef, -1, 1), then the result goes into the colour.
        Module m = prologue();
        const size_t u = m.op(1, {kFloat, 20});
        const size_t other = m.op(1, {kVec3, 21});
        m.op(43, {kFloat, 22, 0xbf800000u});
        begin(m);
        m.op(12, {kFloat, 42, 1, 43, 20, 22, 22});  // OpExtInst FClamp
        m.op(82, {kVec3, 43, 42, 21, 0});           // OpCompositeInsert into an undefined vector
        end(m);
        const size_t size = m.w.size();
        check(zero_undef_operands(m.w) == 1, "an undefined operand of fast_clamp is replaced");
        check(m.w[u] == kNull && m.w[u + 1] == kFloat && m.w[u + 2] == 20, "by the zero of its type, same id");
        check(m.w[other] == kUndef, "a vector that is only filled lane by lane stays undefined");
        check(m.w.size() == size, "the module keeps its size");
        check(zero_undef_operands(m.w) == 0, "a second pass finds nothing");
    }
    {
        Module m = prologue();
        const size_t f = m.op(1, {kFloat, 20});
        const size_t v = m.op(1, {kVec3, 21});
        begin(m);
        m.op(129, {kFloat, 42, 20, 20});  // OpFAdd
        m.op(133, {kVec3, 43, 44, 21});   // OpFMul, the second operand
        end(m);
        check(zero_undef_operands(m.w) == 2 && m.w[f] == kNull && m.w[v] == kNull, "arithmetic, scalars and vectors");
    }
    {
        // A lane nobody reads, a select, a store, a phi, a return: nothing to change.
        Module m = prologue();
        const size_t u = m.op(1, {kFloat, 20});
        const size_t s = m.op(1, {kStruct, 21});
        m.op(43, {kFloat, 22, 0x3f800000u});
        m.op(44, {kVec3, 23, 22, 20, 20});  // OpConstantComposite <1, undef, undef>
        begin(m);
        m.op(133, {kVec3, 42, 43, 23});
        m.op(169, {kFloat, 44, 45, 20, 22});
        m.op(62, {46, 20});
        m.op(245, {kFloat, 47, 20, 41, 22, 48});
        m.op(62, {49, 21});
        end(m);
        check(zero_undef_operands(m.w) == 0 && m.w[u] == kUndef && m.w[s] == kUndef, "moving a value around changes nothing");
    }
    {
        // Numbers that are not ids: the extended instruction's number equals the undefined value's id.
        Module m = prologue();
        const size_t u = m.op(1, {kFloat, 43});
        begin(m);
        m.op(12, {kFloat, 50, 1, 43, 51, 52, 53});
        end(m);
        check(zero_undef_operands(m.w) == 0 && m.w[u] == kUndef, "an instruction number is not taken for a value");
    }
    {
        Module m = prologue();
        const size_t p = m.op(1, {kPtr, 20});
        begin(m);
        const size_t in = m.op(1, {kFloat, 42});
        m.op(124, {kFloat, 43, 20});
        m.op(129, {kFloat, 44, 42, 42});
        end(m);
        check(zero_undef_operands(m.w) == 0 && m.w[p] == kUndef && m.w[in] == kUndef,
              "pointers and values inside a function are left alone (a constant cannot stand there)");
    }
    {
        Module m = prologue();
        m.op(1, {kFloat, 20});
        begin(m);
        m.op(129, {kFloat, 42, 20, 20});
        m.w.push_back(9u << 16 | 129u);  // cut off
        const std::vector<uint32_t> before = m.w;
        check(zero_undef_operands(m.w) == 0 && m.w == before, "a damaged module is left alone");
        std::vector<uint32_t> empty, junk{1, 2, 3, 4, 5, 6};
        check(zero_undef_operands(empty) == 0 && zero_undef_operands(junk) == 0, "nothing and not SPIR-V");
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}