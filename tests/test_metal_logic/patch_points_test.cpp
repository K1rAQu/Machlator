// metal_runtime_patch_points.hpp: the number of control points a drawPatches names, against the function's.
#include "graphics/metal/metal_runtime_patch_points.hpp"

#include <cstdio>

using namespace machlator::gfx::metal;

static int g_bad = 0;
#define EXPECT(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++g_bad; } } while (0)

int main() {
    TessPipelineConfig cfg;
    cfg.domain = 2;
    cfg.cps = 4;
    // A function that reads nothing of its control points: the cone of a light, declared with one of them, assumed to have four.
    EXPECT(!tess_reads_points(cfg));
    for (const uint64_t named : {0, 1, 4, 32}) {
        for (const bool indices : {false, true}) {
            const PatchPoints p = patch_points(cfg, named, indices);
            EXPECT(p.ok && p.points == 4 && !p.indexed);
        }
    }
    // One that takes only attributes of the whole patch: the same.
    TessPatchAttributes of_patch(2);
    of_patch[0].location = 3;
    of_patch[1].location = 31;
    cfg.patch = &of_patch;
    cfg.input_mask = 1u << 3 | 1u << 31;
    EXPECT(!tess_reads_points(cfg));
    EXPECT(patch_points(cfg, 1, true).ok);
    // With a field of the control points the number has to be right, and the indices count.
    cfg.input_mask |= 1u;
    EXPECT(tess_reads_points(cfg));
    EXPECT(!patch_points(cfg, 1, false).ok && !patch_points(cfg, 3, true).ok);
    EXPECT(patch_points(cfg, 4, false).ok && !patch_points(cfg, 4, false).indexed && patch_points(cfg, 4, true).indexed);
    cfg.patch = nullptr;
    cfg.input_mask = 1u << 5;
    EXPECT(patch_points(cfg, 4, false).ok && !patch_points(cfg, 16, false).ok);
    std::printf(g_bad ? "%d checks failed\n" : "patch points: ok\n", g_bad);
    return g_bad != 0;
}
