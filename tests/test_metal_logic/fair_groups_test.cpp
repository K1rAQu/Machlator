// Tests of runtime/graphics/metal/metal_runtime_fair_groups.hpp (a mark taken out of a module and nothing else) and of
// air_block_graph.hpp: the loops of random functions against their definition, worked out the long way.

#include "graphics/metal/air_block_graph.hpp"
#include "graphics/metal/metal_runtime_fair_groups.hpp"

#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <vector>

using namespace machlator::gfx::metal;

namespace {

int g_failed = 0, g_checks = 0;
void check(bool ok, int line) {
    ++g_checks;
    if (ok) return;
    if (g_failed++ < 20) std::printf("FAIL line %d\n", line);
}
#define CHECK(x) check((x), __LINE__)

using Words = std::vector<uint32_t>;

void op(Words& w, uint32_t code, const Words& operands) {
    w.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | code);
    w.insert(w.end(), operands.begin(), operands.end());
}

Words named(uint32_t id, const char* name) {
    Words w((std::strlen(name) + 4) / 4 + 1, 0);
    w[0] = id;
    std::memcpy(&w[1], name, std::strlen(name));
    return w;
}

// A module's beginning; `mark` 0: no mark, 1: the mark, 2: another instruction of that set, 3: 15 of another set.
Words module_with(int mark) {
    Words w{0x07230203u, 0x00010600u, 0, 40, 0};
    op(w, 17, {1});
    op(w, 11, named(1, "GLSL.std.450"));
    if (mark != 0) op(w, 11, named(9, mark == 3 ? "NonSemantic.Shader.DebugInfo.100" : "NonSemantic.dxil-spirv.quirks"));
    op(w, 14, {5348, 1});
    op(w, 19, {2});
    if (mark != 0) op(w, 12, {2, 10, 9, mark == 2 ? 14u : 15u});
    op(w, 21, {3, 32, 0});
    op(w, 54, {2, 4, 0, 5});
    op(w, 12, {3, 11, 1, 15, 12});  // in a function: GLSL's own number 15
    op(w, 56, {});
    return w;
}

void marks() {
    namespace fg = fair_groups;
    CHECK(!fg::too_many(32) && !fg::too_many(512) && fg::too_many(513) && fg::too_many(1024));
    for (const int without : {0, 2, 3}) {
        Words w = module_with(without);
        const Words before = w;
        CHECK(!fg::drop_mark(w) && w == before);
    }
    Words w = module_with(1);
    const size_t size = w.size();
    CHECK(fg::drop_mark(w) && w.size() == size - 5);
    // What is left is the module without the instruction; the name of the set stays.
    Words want = module_with(0), set;
    op(set, 11, named(9, "NonSemantic.dxil-spirv.quirks"));
    Words glsl;
    op(glsl, 11, named(1, "GLSL.std.450"));
    want.insert(want.begin() + static_cast<std::ptrdiff_t>(5 + 2 + glsl.size()), set.begin(), set.end());
    CHECK(w == want);
    CHECK(!fg::drop_mark(w));
    for (size_t cut = 0; cut < size; ++cut) {  // a module that ends too soon: no harm
        Words part = module_with(1);
        part.resize(cut);
        fg::drop_mark(part);
    }
    Words endless = module_with(1);
    endless[5] = 0;  // an instruction of no words
    CHECK(!fg::drop_mark(endless));
}

struct Graph {
    uint32_t n;
    std::vector<std::vector<uint32_t>> to;
};

air::AirModule module_of(const Graph& g) {
    air::AirModule m;
    m.num_bbs = g.n;
    for (uint32_t b = 0; b < g.n; ++b) {
        air::AirInst in;
        in.bb_idx = b;
        in.val_idx = ~0u;
        if (g.to[b].empty()) {
            in.rec_code = 10;
        } else if (g.to[b].size() <= 2) {
            in.rec_code = 11;
            for (const uint32_t t : g.to[b]) in.args.push_back(t);
            if (g.to[b].size() == 2) in.args.push_back(0);
        } else {
            in.rec_code = 12;
            in.args.push_back(0);
            in.args.push_back(g.to[b][0]);
            for (size_t k = 1; k < g.to[b].size(); ++k) in.switch_cases.push_back({k, g.to[b][k]});
        }
        m.insts.push_back(in);
    }
    return m;
}

// The blocks reached from `from` without entering `without`.
std::vector<bool> reached(const Graph& g, uint32_t from, uint32_t without) {
    std::vector<bool> seen(g.n, false);
    if (from == without) return seen;
    std::vector<uint32_t> work{from};
    seen[from] = true;
    while (!work.empty()) {
        const uint32_t b = work.back();
        work.pop_back();
        for (const uint32_t t : g.to[b]) {
            if (t != without && !seen[t]) {
                seen[t] = true;
                work.push_back(t);
            }
        }
    }
    return seen;
}

void loops_of(const Graph& g) {
    const air::AirModule m = module_of(g);
    const air::BlockGraph graph(m);
    const std::vector<bool> lives = reached(g, 0, ~0u);
    std::vector<std::vector<bool>> around(g.n);  // by header: the blocks of its loop, empty = none
    Graph rest = g;
    for (uint32_t h = 0; h < g.n; ++h) {
        const std::vector<bool> past = reached(g, 0, h);
        for (uint32_t b = 0; b < g.n; ++b) {
            if (!lives[h] || !lives[b] || past[b]) continue;  // h is not on every way to b
            for (const uint32_t t : g.to[b]) {
                if (t != h) continue;
                if (around[h].empty()) around[h].assign(g.n, false);
                around[h][h] = around[h][b] = true;
                for (uint32_t x = 0; x < g.n; ++x) {
                    if (x != h && lives[x] && b != h && reached(g, x, h)[b]) around[h][x] = true;
                }
                std::erase(rest.to[b], h);
            }
        }
    }
    bool orderly = true;  // without the ways back there is no circle left
    for (uint32_t b = 0; b < g.n; ++b) {
        for (const uint32_t t : rest.to[b]) orderly = orderly && (!lives[b] || !reached(rest, t, ~0u)[b]);
    }
    CHECK(graph.orderly() == orderly);
    size_t count = 0;
    for (const auto& l : around) count += !l.empty();
    CHECK(graph.loops() == count);
    if (!orderly) {
        CHECK(!graph.same_turn(0, 0));
        return;
    }
    for (uint32_t a = 0; a < g.n; ++a) {
        for (uint32_t b = 0; b < g.n; ++b) {
            if (!lives[a] || !lives[b]) continue;
            bool same = true;
            for (const auto& l : around) same = same && (l.empty() || !l[a] || l[b]);
            CHECK(graph.same_turn(a, b) == same);
        }
    }
}

void random_loops() {
    std::mt19937 dice(31);
    const auto roll = [&](uint32_t n) { return static_cast<uint32_t>(dice() % n); };
    for (int turn = 0; turn < 6000; ++turn) {
        Graph g{2 + roll(9), {}};
        g.to.resize(g.n);
        for (uint32_t b = 0; b < g.n; ++b) {
            const uint32_t ways = roll(8) == 0 ? 0 : roll(8) == 0 ? 3 : 1 + roll(2);
            for (uint32_t k = 0; k < ways; ++k) {
                // Mostly onwards, as compilers lay blocks out. The entry block has no way to it.
                const uint32_t t = roll(3) != 0 && b + 1 < g.n ? b + 1 + roll(g.n - b - 1) : 1 + roll(g.n - 1);
                bool there = false;
                for (const uint32_t x : g.to[b]) there = there || x == t;
                if (!there) g.to[b].push_back(t);
            }
        }
        loops_of(g);
    }
}

}  // namespace

int main() {
    marks();
    random_loops();
    std::printf("fair_groups: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
