// The blocks of a decoded AIR function: who branches to whom, and which loops a block lies in. For the small analyses that ask
// about loops before the shader is written (air_group_same.hpp, air_waiting_loops.hpp).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "air_module.hpp"

namespace machlator::gfx::metal::air {

class BlockGraph {
public:
    static constexpr uint32_t kNone = ~0u;

    explicit BlockGraph(const AirModule& mod) : mod_(mod), blocks_(size_t{mod.num_bbs} + 1) {
        def_.assign(mod.values.size(), kNone);
        for (uint32_t i = 0; i < mod.insts.size(); ++i) {
            const AirInst& in = mod.insts[i];
            if (in.val_idx < def_.size()) def_[in.val_idx] = i;
            if (in.bb_idx >= blocks_.size()) continue;
            if (in.rec_code == 11 /* BR */ && !in.args.empty()) {
                blocks_[in.bb_idx].end = i;
                edge(in.bb_idx, in.args[0]);
                if (in.args.size() >= 3) edge(in.bb_idx, in.args[1]);
            } else if (in.rec_code == 12 /* SWITCH */ && in.args.size() >= 2) {
                blocks_[in.bb_idx].end = i;
                edge(in.bb_idx, in.args[1]);
                for (const auto& c : in.switch_cases) edge(in.bb_idx, c.second);
            }
        }
        find_loops();
    }

    // False: a jump into the middle of a loop, whose blocks no natural loop describes. Then nothing is said about loops.
    bool orderly() const { return orderly_; }
    size_t size() const { return blocks_.size(); }
    const std::vector<uint32_t>& preds(uint32_t b) const { return blocks_[b].preds; }
    const std::vector<uint32_t>& succs(uint32_t b) const { return blocks_[b].succs; }
    // The value a block's branch or switch decides by; kNone when it has one way out.
    uint32_t condition(uint32_t b) const {
        if (b >= blocks_.size() || blocks_[b].end == kNone) return kNone;
        const AirInst& in = mod_.insts[blocks_[b].end];
        if (in.rec_code == 12) return in.args[0];
        return in.args.size() >= 3 ? in.args[2] : kNone;
    }
    const AirInst* def(uint32_t v) const { return v < def_.size() && def_[v] != kNone ? &mod_.insts[def_[v]] : nullptr; }
    // The name of the function a call instruction calls; empty for anything else.
    const std::string& callee(const AirInst* in) const {
        static const std::string kNoName;
        return in != nullptr && in->rec_code == 34 && in->callee_val_idx < mod_.values.size() ? mod_.values[in->callee_val_idx].name
                                                                                            : kNoName;
    }

    size_t loops() const { return loops_.size(); }
    bool in_loop(size_t loop, uint32_t b) const { return b < blocks_.size() && loops_[loop][b]; }
    // Every loop around `a` is around `b` as well: what is made in `a` belongs to the turn `b` is in.
    bool same_turn(uint32_t a, uint32_t b) const {
        if (!orderly_) return false;
        for (const std::vector<bool>& l : loops_) {
            if (a < l.size() && l[a] && !(b < l.size() && l[b])) return false;
        }
        return true;
    }

private:
    struct Block {
        std::vector<uint32_t> preds, succs;
        uint32_t end = kNone;    // its branch or switch
        uint32_t order = kNone;  // place in the reverse post-order; kNone: never reached
        uint32_t idom = kNone;
    };

    void edge(uint32_t from, uint32_t to) {
        if (to >= blocks_.size()) return;
        for (const uint32_t s : blocks_[from].succs) {
            if (s == to) return;
        }
        blocks_[from].succs.push_back(to);
        blocks_[to].preds.push_back(from);
    }

    bool dominates(uint32_t a, uint32_t b) const {
        while (b != kNone && blocks_[b].order > blocks_[a].order) b = blocks_[b].idom;
        return a == b;
    }

    void find_loops() {
        if (mod_.num_bbs == 0) return;
        std::vector<uint32_t> post;
        std::vector<std::pair<uint32_t, size_t>> path{{0, 0}};
        std::vector<bool> seen(blocks_.size(), false);
        seen[0] = true;
        while (!path.empty()) {
            const uint32_t b = path.back().first;
            if (path.back().second < blocks_[b].succs.size()) {
                const uint32_t s = blocks_[b].succs[path.back().second++];
                if (!seen[s]) {
                    seen[s] = true;
                    path.push_back({s, 0});
                }
            } else {
                post.push_back(b);
                path.pop_back();
            }
        }
        const uint32_t n = static_cast<uint32_t>(post.size());
        for (uint32_t i = 0; i < n; ++i) blocks_[post[i]].order = n - 1 - i;
        blocks_[0].idom = kNone;
        for (bool changed = true; changed;) {
            changed = false;
            for (uint32_t i = n - 1; i-- > 0;) {  // reverse post-order, without the entry block
                const uint32_t b = post[i];
                uint32_t dom = kNone;
                for (uint32_t p : blocks_[b].preds) {
                    if (blocks_[p].order == kNone || (p != 0 && blocks_[p].idom == kNone)) continue;
                    if (dom == kNone) {
                        dom = p;
                        continue;
                    }
                    while (p != dom) {
                        while (blocks_[p].order > blocks_[dom].order) p = blocks_[p].idom;
                        while (blocks_[dom].order > blocks_[p].order) dom = blocks_[dom].idom;
                    }
                }
                if (dom != blocks_[b].idom) {
                    blocks_[b].idom = dom;
                    changed = true;
                }
            }
        }
        std::vector<uint32_t> header_loop(blocks_.size(), kNone);  // loops of one header are one loop
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t latch = post[i];
            for (const uint32_t header : blocks_[latch].succs) {
                if (blocks_[header].order > blocks_[latch].order) continue;
                if (!dominates(header, latch)) {
                    orderly_ = false;
                    continue;
                }
                if (header_loop[header] == kNone) {
                    header_loop[header] = static_cast<uint32_t>(loops_.size());
                    loops_.emplace_back(blocks_.size(), false);
                    loops_.back()[header] = true;
                }
                std::vector<bool>& body = loops_[header_loop[header]];
                std::vector<uint32_t> work;
                if (!body[latch]) {
                    body[latch] = true;
                    work.push_back(latch);
                }
                while (!work.empty()) {
                    const uint32_t b = work.back();
                    work.pop_back();
                    for (const uint32_t p : blocks_[b].preds) {
                        if (blocks_[p].order == kNone || body[p]) continue;
                        body[p] = true;
                        work.push_back(p);
                    }
                }
            }
        }
    }

    const AirModule& mod_;
    std::vector<Block> blocks_;
    std::vector<uint32_t> def_;  // value -> the instruction that makes it
    std::vector<std::vector<bool>> loops_;
    bool orderly_ = true;
};

}  // namespace machlator::gfx::metal::air
