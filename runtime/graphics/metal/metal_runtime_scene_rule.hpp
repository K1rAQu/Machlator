// Which picture counts as "the scene without the interface" (Auto-HUDLess of the FSR 3.1 frame generation). No Vulkan here,
// so tests/test_metal_logic runs it on a PC; metal_runtime_mtlfx_fsrfg.inl uses it.
//
// A render pass that loads the drawable's contents may be the start of the interface, drawn over the finished scene: the
// scene is copied out right before it. But engines also draw the scene itself with a pass that loads (RE Engine's
// ScreenOutputPS: one triangle over the whole drawable, its only pass with draws; the interface is in the picture already).
// What lies in the texture before such a pass is an old picture: the one shown when this swapchain image was last used, up
// to seven frames ago. Until 0.4.20 it was taken for the scene, and the generated frame became the current one shown twice
// with the edges of the old one in it, seen as a ghost jumping back when the camera stopped (RE Village, log 153752;
// Cyberpunk 2077, log 155131: seven drawables, each with one pass a frame, all of them loading).
//
// So the frame that the drawable holds a picture of is followed through its passes. `frame` numbers are those of the depth /
// motion snapshots, 0 = none of this frame. A drawable starts with 0 when the game gets it.
#pragma once

#include <cstdint>

namespace machlator::gfx::metal::scene_rule {

// After a render pass into the texture, `newest` being the frame whose upscaler pass was encoded last.
constexpr uint64_t after_pass(uint64_t held, bool loaded, uint32_t draws, uint64_t newest) {
    if (draws == 0) return loaded ? held : 0;  // cleared, or left undefined: nothing of the frame is in it
    return newest;
}

// After something was copied into it.
constexpr uint64_t after_copy(uint64_t newest) { return newest; }

// Before a pass that loads the texture: the frame whose scene may be copied out of it, 0 = do not. A picture from before
// the newest upscaler pass is something else drawn early, not the scene.
constexpr uint64_t scene_in(uint64_t held, uint64_t newest) { return held == newest ? held : 0; }

}  // namespace machlator::gfx::metal::scene_rule