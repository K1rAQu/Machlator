// Unreal Engine 3 in 32-bit Mac programs (Aspyr's ports and others with the engine's names still in the file): its two big threads.
//
// The game's thread gives the drawing to a rendering thread through a ring of commands. Two things are done for it here.
//
// - MACHLATOR_X86_ORDER=1 gives up the order in which one thread's stores are seen by another. Across the ring that ended the game
//   within seconds: the rendering thread saw that a command was there before the command itself, and called a function at 0. The
//   functions of the ring, its fences and the engine's queues of work keep their order in any case (x86::keep_order32).
// - Some ports add " -ONETHREAD" to their own command line (Borderlands: The Pre-Sequel, Hooks::BeforeWinMain), so the engine makes
//   no rendering thread: one core does the game's work and the drawing, 91 - 93 % busy at 34 - 38 frames a second with the GPU a third
//   busy; with the thread 54 - 55. MACHLATOR_RENDER_THREAD=1 (Debug > Runtime switches) makes that text empty. These ports give each
//   of their threads the one OpenGL context of the main thread, which the runtime then lets the drawing thread have
//   (gfx::gl::set_drawn_apart). Off by default: nobody knows why the thread was turned off.
//
// The 64-bit ports (Borderlands 2) turn no thread off.

#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "../../core/logger.hpp"
#include "../../graphics/gl/gl_api.hpp"
#include "../../x86/guest.hpp"

namespace machlator::engines::unreal {
namespace {
constexpr const char* kTag = "MLR_UNREAL";

// What the threads hand work to each other with, as the names begin in the program's own table.
constexpr const char* kHandOver[] = {
    "__ZN11FRingBuffer",  // and its AllocationContext
    "__ZNK11FRingBuffer",
    "__ZN19FRenderCommandFence",
    "__ZNK19FRenderCommandFence",
    "__Z19RenderingThreadMainv",
    "__ZN16FRenderingThread",
    "__Z22FlushRenderingCommandsv",
    "__Z19StopRenderingThreadv",
    "__Z20StartRenderingThreadv",
    "__ZN23FSuspendRenderingThread",
    "__ZN21FQueuedThreadPoolBase",
    "__ZN10FAsyncTask",
    "__ZN18FAsyncIOSystemBase",
};

// The engine's GIsThreadedRendering: 1 from before its rendering thread is made until that one is told to end.
const volatile std::uint32_t* g_threaded = nullptr;

void look_at_program() {
    g_threaded = static_cast<const volatile std::uint32_t*>(x86::program_symbol32("_GIsThreadedRendering"));
    if (!g_threaded) return;
    int kept = 0;
    for (const char* const name : kHandOver) kept += x86::keep_order32(name);
    MLR_LOGI(kTag, "Unreal Engine 3: %d functions that hand work from thread to thread keep the order of their loads and stores", kept);
    const char* const on = std::getenv("MACHLATOR_RENDER_THREAD");
    if (!on || std::strcmp(on, "0") == 0) return;
    const int texts = x86::blank_text32(" -ONETHREAD");
    if (texts) gfx::gl::set_drawn_apart(+[]() noexcept { return *g_threaded != 0; });
    MLR_LOGI(kTag, "MACHLATOR_RENDER_THREAD: %s", texts ? "the game does not turn its rendering thread off"
                                                        : "this game does not turn its rendering thread off by itself: nothing to do");
}

[[maybe_unused]] const bool g_registered = (x86::when_loaded32(&look_at_program), true);

}  // namespace
}  // namespace machlator::engines::unreal
