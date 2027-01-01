// Values that every running lane of a SIMD-group has alike, in kernels.
//
// `simd_shuffle(x, lane)` with a lane that may differ from one thread to the next is a loop in Turnip: a turn for each distance
// between a thread and the lane it reads. When a whole SIMD-group reads its first running lane, that is a turn for each thread,
// 32 to 64 of them, though all want one and the same value. Shaders that come from GLSL or HLSL through SPIRV-Cross and work out
// the lane themselves (from the mask of running lanes: count the zeros, turn the bits round, guard against an empty mask) looked
// just like that. Resident Evil Requiem's work queues do it twice in each look at a counter (2026-12-31).
//
// "Alike" is: made of constants, of what the game bound, of constant memory at such addresses and of what an operation over the
// whole group answers, by arithmetic; or chosen between two such values by a branch that goes the same way for the group. And
// made in the same turn of every loop around it: lanes that left a loop at different turns bring different values along.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "air_block_graph.hpp"

namespace machlator::gfx::metal::air {

class GroupSame {
public:
    explicit GroupSame(const AirModule& mod) : mod_(mod), graph_(mod), known_(mod.values.size(), kUnknown) {}

    // The lanes of a group that run block `at` together all have the same value `v` there.
    bool holds(uint32_t v, uint32_t at) { return graph_.orderly() && reaches(v, at) && same(v, 0); }

private:
    enum : uint8_t { kUnknown, kSame, kNotKnownToBe, kAsked };

    static bool starts(const std::string& s, std::string_view with) { return s.compare(0, with.size(), with) == 0; }

    bool reaches(uint32_t v, uint32_t at) const {
        const AirInst* d = graph_.def(v);
        return d == nullptr || graph_.same_turn(d->bb_idx, at);
    }

    // The memory a pointer points into, 2 = constant. A GEP's value carries the type of its elements: its base is asked.
    bool constant_memory(uint32_t v) const {
        for (int step = 0; step < 64 && v < mod_.values.size(); ++step) {
            const AirInst* d = graph_.def(v);
            if (d != nullptr && d->rec_code == 43 /* GEP */ && !d->args.empty()) {
                v = d->args[0];
                continue;
            }
            const AirValue& value = mod_.values[v];
            if (value.kind == AirValue::Global) return value.addrspace == 2;  // its type is that of what it holds
            const uint32_t t = value.type_id;
            return t < mod_.types.size() && mod_.types[t].kind == AirType::Pointer && mod_.types[t].addrspace == 2;
        }
        return false;
    }

    bool operand(uint32_t v, uint32_t at, int depth) { return reaches(v, at) && same(v, depth + 1); }

    bool operands(const AirInst& in, size_t count, int depth) {
        for (size_t k = 0; k < count; ++k) {
            if (!operand(in.args[k], in.bb_idx, depth)) return false;
        }
        return count != 0;
    }

    // Two ways from one block to this one, each straight or through a block of its own, and a branch all lanes take alike.
    bool chosen_alike(const AirInst& phi, int depth) {
        const uint32_t at = phi.bb_idx;
        if (at >= graph_.size() || graph_.preds(at).size() != 2) return false;
        uint32_t from = BlockGraph::kNone;
        for (const uint32_t p : graph_.preds(at)) {
            const bool own = graph_.succs(p).size() == 1;
            if (own && graph_.preds(p).size() != 1) return false;
            const uint32_t top = own ? graph_.preds(p)[0] : p;
            if (from != BlockGraph::kNone && top != from) return false;
            from = top;
        }
        const uint32_t cond = graph_.condition(from);
        if (cond == BlockGraph::kNone || graph_.succs(from).size() != 2) return false;
        return graph_.same_turn(from, at) && operand(cond, from, depth);
    }

    bool same(uint32_t v, int depth) {
        if (v >= known_.size() || depth > 48) return false;
        if (known_[v] != kUnknown) return known_[v] == kSame;  // asked for on the way to itself: a loop's own value, not known
        known_[v] = kAsked;
        const bool ok = look(v, depth);
        known_[v] = ok ? kSame : kNotKnownToBe;
        return ok;
    }

    bool look(uint32_t v, int depth) {
        const AirValue& value = mod_.values[v];
        if (value.kind == AirValue::Const || value.kind == AirValue::Global) return true;
        if (value.kind == AirValue::Param) {
            const AirType* t = value.type_id < mod_.types.size() ? &mod_.types[value.type_id] : nullptr;
            return t != nullptr && t->kind == AirType::Pointer && (t->addrspace == 1 || t->addrspace == 2);
        }
        const AirInst* d = graph_.def(v);
        if (d == nullptr) return false;
        const AirInst& in = *d;
        switch (in.rec_code) {
            case 2:   // BINOP
            case 3:   // CAST
            case 6:   // EXTRACTELT
            case 7:   // INSERTELT
            case 8:   // SHUFFLEVEC
            case 9:   // CMP
            case 26:  // EXTRACTVAL
            case 27:  // INSERTVAL
            case 28:  // CMP2
            case 29:  // VSELECT
            case 43:  // GEP
            case 58:  // FREEZE
                return operands(in, in.args.size(), depth);
            case 20:  // LOAD
                return !in.args.empty() && constant_memory(in.args[0]) && operand(in.args[0], in.bb_idx, depth);
            case 16: {  // PHI
                for (const auto& way : in.phi_incoming) {
                    if (way.first < 0 || !operand(static_cast<uint32_t>(way.first), in.bb_idx, depth)) return false;
                }
                return in.phi_incoming.size() == 2 && chosen_alike(in, depth);
            }
            case 34:  // CALL
                return answer(in, graph_.callee(&in), depth);
            default:
                return false;
        }
    }

    bool answer(const AirInst& in, const std::string& name, int depth) {
        // One answer for the group, whatever each lane brings.
        for (const std::string_view whole : {"air.simd_ballot.", "air.simd_active_threads_mask.", "air.simd_or.", "air.simd_and.",
                                             "air.simd_xor.", "air.simd_max.", "air.simd_min.", "air.simd_sum.",
                                             "air.simd_broadcast_first"}) {
            if (starts(name, whole)) return true;
        }
        if (name == "air.simd_any" || name == "air.simd_all" || name == "air.is_function_constant_defined") return true;
        // One lane for all to read from.
        if (starts(name, "air.simd_shuffle.") && in.args.size() >= 2) return operand(in.args[1], in.bb_idx, depth);
        for (const std::string_view plain : {"air.clz.", "air.ctz.", "air.popcount.", "air.reverse_bits.", "air.min.", "air.max.",
                                             "air.abs.", "air.clamp.", "air.convert.", "air.extract_bits.", "llvm.ctlz.",
                                             "llvm.cttz.", "llvm.ctpop.", "llvm.bitreverse.", "llvm.umin.", "llvm.umax.",
                                             "llvm.smin.", "llvm.smax."}) {
            if (starts(name, plain)) return operands(in, in.args.size(), depth);
        }
        return false;
    }

    const AirModule& mod_;
    BlockGraph graph_;
    std::vector<uint8_t> known_;  // by value
};

}  // namespace machlator::gfx::metal::air
