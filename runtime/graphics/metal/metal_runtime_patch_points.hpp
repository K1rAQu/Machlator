// How many control points a drawPatches gives each patch. Not in metal_tess.hpp: that file counts for the number of the shader
// translator (tools/translator_id.py).

#pragma once

#include <cstdint>

#include "metal_tess.hpp"

namespace machlator::gfx::metal {

// Does the function take anything from its control points? An attribute of the whole patch is none of them.
inline bool tess_reads_points(const TessPipelineConfig& cfg) {
    uint32_t fields = cfg.input_mask;
    if (cfg.patch) {
        for (const TessPatchAttribute& a : *cfg.patch) fields &= ~(1u << (a.location & 31u));
    }
    return fields != 0;
}

struct PatchPoints {
    bool ok = false;       // false: the draw names another number than the function was compiled for
    bool indexed = false;  // the buffer of control point indices is to be used
    uint32_t points = 0;   // vertices for a patch: what the pipeline was made with
};

// `named`: numberOfPatchControlPoints of the draw. A function without fields of control points does not say in its translated
// form how many it was declared with ([[patch(quad, 1)]]), shader_facts.hpp assumes as many as the patch has corners, and the
// pipeline is made with those. Such a function builds its geometry from the place in the patch and its own buffers, a cone of
// light from one point: whatever number the draw names, and whatever indices, no vertex stage reads them. Up to 0.6.97 those
// draws were dropped.
inline PatchPoints patch_points(const TessPipelineConfig& cfg, uint64_t named, bool has_indices) {
    if (!tess_reads_points(cfg)) return {true, false, cfg.cps};
    return {named == cfg.cps, has_indices, cfg.cps};
}

}  // namespace machlator::gfx::metal
