#pragma once

#include <string>

#include "../../loader/symbol_resolver.hpp"
#include "../vulkan/vk_context.hpp"

// OpenGL for Mac games: the host's GL (Mesa through EGL) behind CGL and the AppKit OpenGL classes, frames presented
// through the window's Vulkan swapchain like a Metal game's.
//
// Linux: the system's GL. Android has no desktop GL of its own: the APK carries Mesa's Zink (libEGL_mesa.so, OpenGL over
// the Vulkan driver the runtime loaded; github.com/K1rAQu/Machlator-Zink builds it). Frames reach the screen as dma-buf
// swapchain images where the driver can export them (VkContext::dma_buf_export), as linear ones elsewhere
// (gl_frames.hpp).
namespace machlator::gfx::gl {

// MACHLATOR_GL_PROBE=1: makes a 4.1 core and a compatibility context once and logs what the GL says it is, for a
// first check without an OpenGL game. On the calling thread.
void probe_opengl();

// Registers OpenGL.framework's CGL functions and the AppKit OpenGL classes. EGL's display is made with the first
// context: a game that never draws with OpenGL pays at most for loading libEGL.
void register_opengl_framework(loader::SymbolResolver& resolver, vk::VkContext* vk_ctx);

// The calling thread's context as the game sees it (a CGLContextObj), and CGLSetCurrentContext without its error code.
void* current_context() noexcept;
// Which contexts share their textures with it: the same address for all of them, null without a current one. And a name for a
// texture of the runtime's own in it, one the game will not use.
const void* current_share_group() noexcept;
uint32_t new_texture_name();
bool make_context_current(void* context);
// CGLLockContext and CGLUnlockContext, for an engine whose turns with a context are made in one call each.
int lock_context(void* context);
int unlock_context(void* context);

// For darwin::set_before_sleep: a thread about to sleep hands over what it asked of an OpenGL context that other threads
// use or may be about to use.
void before_sleep() noexcept;
// For darwin::set_if_wanted: the context this thread keeps after the program has left it goes to the thread that waits for it.
void if_wanted() noexcept;

// A program that makes its context on the main thread, leaves it current there and has all its drawing done by a thread of its own,
// which makes the same context current (Unreal Engine 3 on a Mac): `drawn_apart` says whether that thread is at work now. While it is,
// it has the context itself, with the vertex arrays and the state the main thread has made, and the main thread has a helper that shares
// the objects. When it has ended the main thread takes the context back. Without this the second thread is the one with the helper.
// To be set before the first context is made; it is asked often and on any thread.
void set_drawn_apart(bool (*drawn_apart)() noexcept);

// After a shader was compiled or a program linked: in a context that has shown no frame yet the driver has done it when this
// returns. Another thread may ask for the result through a context of its own next, as games that load on several do.
void settle() noexcept;

// A gl* function a game imports from OpenGL.framework (or its libGL.dylib) or looks up with dlsym (`lib_base` empty):
// its host entry point, or a thunk where the Apple and Linux calling conventions differ. nullptr for a name macOS does
// not export, one the host GL does not implement, or another library (SymbolResolver::set_lazy_provider).
void* resolve_gl_import(const std::string& lib_base, const std::string& sym);

}  // namespace machlator::gfx::gl
