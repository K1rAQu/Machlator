// Loops in which a threadgroup waits for what another one does.
//
// A kernel that hands out work through a queue in a buffer looks at a counter again and again until the other threadgroups have
// brought it to zero. That ends only if the threadgroups it waits for get their turn on the processor meanwhile. Apple's and
// Nvidia's hardware sees to it. Adreno does not unless asked: a wave that waits by calculating may keep the wave with the work
// off for good. Resident Evil Requiem's menu stood in two such kernels, 128 threadgroups each, until the kernel's two seconds
// were over and the device was lost (Adreno 825, 2026-12-31).
//
// SPIR-V has no word for it. vkd3d-proton marks such shaders with an instruction that means nothing to a driver that does not
// know it, number 15 of "NonSemantic.dxil-spirv.quirks"; Turnip (Mesa 27, May 2026) then lets the waves take turns
// (COMPUTERRMODEEN). The same mark is used here.
//
// What counts as waiting: a loop left by a test of what an atomic operation in it answered, where the operation adds nothing of
// the threadgroup's own: a load, `| 0`, or a constant put in the place (a lock). A counter that goes up with each turn is work
// being taken, not waiting. A compare-exchange that is tried again because the value had changed is not either: another one got
// its way each time. Nor is a look taken once in so many turns, `(++turns & 1023) == 0 && stopped()`: a way out for an emergency,
// which nxnative's engine puts into every loop of its games.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "air_block_graph.hpp"

namespace machlator::gfx::metal::air {

inline constexpr char kFairGroupsSet[] = "NonSemantic.dxil-spirv.quirks";
inline constexpr uint32_t kFairGroupsMark = 15;

class WaitingLoops {
public:
    // Whether the kernel has such a loop.
    static bool in(const AirModule& mod) {
        bool any = false;  // most kernels have no atomic operation on a buffer at all
        for (const AirInst& i : mod.insts) {
            any = any || (i.rec_code == 34 /* CALL */ && i.callee_val_idx < mod.values.size() &&
                          starts(mod.values[i.callee_val_idx].name, kPrefix));
        }
        return any && WaitingLoops(mod).found();
    }

private:
    static constexpr std::string_view kPrefix = "air.atomic.global.";

    explicit WaitingLoops(const AirModule& mod) : mod_(mod), graph_(mod) {}

    static bool starts(const std::string& s, std::string_view with) { return s.compare(0, with.size(), with) == 0; }

    bool constant(uint32_t v, uint64_t& number) const {
        if (v >= mod_.values.size()) return false;
        const AirValue& c = mod_.values[v];
        if (c.kind != AirValue::Const || c.is_undef || c.ce_rec_code != 0 || !c.elems.empty()) return false;
        number = c.is_null ? 0 : c.u_val;
        return true;
    }

    // The answer of this call says what others did, and the call brings nothing of its own.
    bool looks(const AirInst& in) const {
        const std::string& name = graph_.callee(&in);
        if (!starts(name, kPrefix)) return false;
        const std::string op = name.substr(kPrefix.size(), name.find('.', kPrefix.size()) - kPrefix.size());
        if (op == "load") return true;
        if (op == "store" || op == "cmpxchg" || in.args.size() < 2) return false;
        uint64_t number = 0;
        if (!constant(in.args[1], number)) return false;
        return (op != "add" && op != "sub") || number == 0;
    }

    // Whether the way to this instruction is taken only when a count of the loop's turns has zeros at its end.
    bool seldom(const AirInst& in, size_t loop) const {
        uint32_t b = in.bb_idx;
        for (int step = 0; step < 8 && b < graph_.size() && graph_.preds(b).size() == 1; ++step) {
            b = graph_.preds(b)[0];
            const uint32_t c = graph_.condition(b);
            if (c == BlockGraph::kNone) continue;
            const AirInst* test = graph_.def(c);
            if (test == nullptr || (test->rec_code != 28 && test->rec_code != 9) /* CMP */ || test->args.size() < 2) return false;
            const AirInst* bits = graph_.def(test->args[0]);
            uint64_t number = 0, mask = 0;
            if (!constant(test->args[1], number) || bits == nullptr || bits->rec_code != 2 /* BINOP */ ||
                bits->op_kind != 10 /* and */ || bits->args.size() != 2 || !constant(bits->args[1], mask) || mask == 0) {
                return false;
            }
            const AirInst* turns = graph_.def(bits->args[0]);
            if (turns != nullptr && turns->rec_code == 2 && turns->op_kind == 0 /* add */ && turns->args.size() == 2 &&
                constant(turns->args[1], number)) {
                turns = graph_.def(turns->args[0]);
            }
            return turns != nullptr && turns->rec_code == 16 /* PHI */ && graph_.in_loop(loop, turns->bb_idx);
        }
        return false;
    }

    // Whether `v` is made from the answer of such a call inside loop `loop`.
    bool from_a_look(uint32_t v, size_t loop, std::vector<bool>& seen) const {
        std::vector<uint32_t> work{v};
        while (!work.empty()) {
            const uint32_t w = work.back();
            work.pop_back();
            if (w >= seen.size() || seen[w]) continue;
            seen[w] = true;
            const AirInst* d = graph_.def(w);
            if (d == nullptr || !graph_.in_loop(loop, d->bb_idx)) continue;
            if (d->rec_code == 16 /* PHI */) {
                for (const auto& way : d->phi_incoming) {
                    if (way.first >= 0) work.push_back(static_cast<uint32_t>(way.first));
                    // A constant from either side of a branch says what the branch was decided by.
                    if (way.second >= graph_.size()) continue;
                    if (const uint32_t c = graph_.condition(way.second); c != BlockGraph::kNone) work.push_back(c);
                    if (graph_.preds(way.second).size() == 1) {
                        const uint32_t c = graph_.condition(graph_.preds(way.second)[0]);
                        if (c != BlockGraph::kNone) work.push_back(c);
                    }
                }
                continue;
            }
            if (d->rec_code == 34 /* CALL */) {
                if (looks(*d) && !seldom(*d, loop)) return true;
                if (starts(graph_.callee(d), "air.atomic.")) continue;  // its answer is about the threadgroup's own part in it
            }
            if (d->rec_code == 20 /* LOAD */) continue;
            for (size_t k = 0; k < d->args.size(); ++k) {
                if (!d->names_block(k)) work.push_back(d->args[k]);
            }
        }
        return false;
    }

    bool found() const {
        for (size_t loop = 0; loop < graph_.loops(); ++loop) {
            for (uint32_t b = 0; b < graph_.size(); ++b) {
                if (!graph_.in_loop(loop, b) || graph_.condition(b) == BlockGraph::kNone) continue;
                bool leaves = false;
                for (const uint32_t s : graph_.succs(b)) leaves = leaves || !graph_.in_loop(loop, s);
                if (!leaves) continue;
                std::vector<bool> seen(mod_.values.size(), false);
                if (from_a_look(graph_.condition(b), loop, seen)) return true;
            }
        }
        return false;
    }

    const AirModule& mod_;
    BlockGraph graph_;
};

}  // namespace machlator::gfx::metal::air
