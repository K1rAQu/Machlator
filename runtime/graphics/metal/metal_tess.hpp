// Metal tessellation on Vulkan: the generated stages around a post-tessellation vertex function.
//
// Metal runs tessellation as compute (the game's hull kernel writes control points and per-patch factors into
// buffers) followed by drawPatches with a render PSO whose vertex function is a post-tessellation vertex
// function ([[patch(triangle|quad, N)]]). The translator lowers that function to a TessellationEvaluation module
// (air_lower_interface.cpp: one Input array of N vec4 per control-point field). The runtime puts two generated
// stages in front of it:
//   - a pass-through vertex stage: the control-point fields the vertex descriptor fetches (step function
//     PerPatchControlPoint = per vertex, vertex index = patch * N + control point) to the same Locations, plus
//     the draw-relative instance index;
//   - a control stage: copies the control points and has invocation 0 read the patch's factors from the factor
//     buffer (MTLTessellationFactorsHalf: triangle 3 edges + 1 inside, quad 4 + 2, as halves), at
//     base + (patchStart + PrimitiveId) * size (per-patch step) + instance * instanceStride (per-instance step).
// Partition mode and winding are pipeline state: execution modes of the control stage.
#pragma once

#include <cstdint>
#include <vector>

namespace machlator::gfx::metal {

// MLR_MENDS_BEGIN
// An attribute of the whole patch (step function PerPatch): the control stage reads it from the vertex stage's buffer, at
// (patchStart + PrimitiveId) * stride + offset, and hands it on as a per-patch output. Vulkan's vertex input has no such step.
// The buffers' addresses come from the StageArgs table, slots 0..7 too, which shaders take from the push constants.
struct TessPatchAttribute {
    uint8_t location = 0;
    uint8_t buffer = 0;      // [[buffer]] slot of the vertex stage, 0..30
    uint8_t components = 0;  // of the format; 0 = the vertex descriptor does not describe it: zeros
    uint8_t kind = 0;        // the format's encoding, as metal_shaders.hpp kStageInSpecBase has it: 0..2 32-bit float / uint /
                             // sint, 3..6 8-bit unorm / snorm / uint / sint, 7..11 16-bit unorm / snorm / uint / sint / half
    uint8_t packed = 0;      // kStageInPackedShift: 1 unsigned 10-10-10-2, 2 signed 10-10-10-2, 3 BGRA
    bool constant = false;   // step function Constant: every patch reads the first element
    uint32_t offset = 0, stride = 0;
};
using TessPatchAttributes = std::vector<TessPatchAttribute>;

// MLR_MENDS_END
struct TessPipelineConfig {
    uint32_t domain = 1;       // 1 = triangle, 2 = quad
    uint32_t cps = 3;          // control points per patch
    uint32_t partition = 0;    // MTLTessellationPartitionMode: 0 pow2, 1 integer, 2 fractional odd, 3 fractional even
    uint32_t winding = 0;      // MTLWinding: 0 clockwise, 1 counter-clockwise
    uint32_t factor_step = 1;  // MTLTessellationFactorStepFunction: bit 0 per patch, bit 1 per instance
    uint32_t max_factor = 16;  // maxTessellationFactor (Metal default 16)
    uint32_t input_mask = 0;   // control-point field Locations (MlrMTLFunction::vertex_input_mask of the TES)
    uint32_t int_mask = 0;     // ... integer fields
    uint32_t sint_mask = 0;    // ... signed integer fields
    // MLR_MENDS_BEGIN
    const TessPatchAttributes* patch = nullptr;  // null: none. Their Locations are in the three masks; lives as long as the process
    // MLR_MENDS_END
};

// The factor buffer of a drawPatches: the vertex stage's StageArgs at kTessParamsOffset (its grid_size words,
// unused by render stages) hold { u32 address lo, u32 address hi, u32 patchStart, u32 instanceStride }.
constexpr uint32_t kTessParamsOffset = 576;

// Location that carries the instance index from the vertex to the control stage (a free one, from 31 down).
uint32_t tess_instance_location(const TessPipelineConfig& cfg);
std::vector<uint32_t> build_tess_vertex_spirv(const TessPipelineConfig& cfg);
std::vector<uint32_t> build_tess_control_spirv(const TessPipelineConfig& cfg);

}  // namespace machlator::gfx::metal
