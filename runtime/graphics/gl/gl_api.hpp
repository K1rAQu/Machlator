#pragma once

#include <string>

#include "../../loader/symbol_resolver.hpp"
#include "../vulkan/vk_context.hpp"

// OpenGL for Mac games: the host's GL (Mesa through EGL) behind CGL and the AppKit OpenGL classes, frames presented
// through the window's Vulkan swapchain like a Metal game's.
//
// For now only in the Linux build (the Steam compatibility tool). The Android app builds this but Android has no
// desktop GL, so a game there gets no OpenGL. An Android port needs one (Mesa's Zink, say) and changes egl_library and
// init_egl (the library and its display) and the frame path: make_presenter takes the swapchain images as dma-bufs,
// which VkContext::init leaves off on Android.
namespace machlator::gfx::gl {

// Registers OpenGL.framework's CGL functions and the AppKit OpenGL classes. EGL's display is made with the first
// context: a game that never draws with OpenGL pays at most for loading libEGL.
void register_opengl_framework(loader::SymbolResolver& resolver, vk::VkContext* vk_ctx);

// A gl* function a game imports from OpenGL.framework (or its libGL.dylib) or looks up with dlsym (`lib_base` empty):
// its host entry point, or a thunk where the Apple and Linux calling conventions differ. nullptr for a name macOS does
// not export, one the host GL does not implement, or another library (SymbolResolver::set_lazy_provider).
void* resolve_gl_import(const std::string& lib_base, const std::string& sym);

}  // namespace machlator::gfx::gl
