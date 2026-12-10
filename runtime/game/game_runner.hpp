#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../core/logger.hpp"

struct ANativeWindow;

namespace machlator::game {

struct RunnerConfig {
    // Which game profile to use (GameProfile::id() or its bundle id, game_profile.hpp); empty or unknown = none, the
    // game then runs on the core alone and app_bundle_dir / exe_path must be given.
    std::string profile_id;
    // CFBundleIdentifier of the game's .app, as the launcher read it from Info.plist; what the game is told its bundle
    // id is unless the profile names another one (GameProfile::reported_bundle_id).
    std::string bundle_id;
    // The game folder: the game's working directory and the root its files are looked up in.
    std::string game_root;
    // The .app bundle and its executable; empty = the profile's names inside game_root.
    std::string app_bundle_dir;
    std::string exe_path;
    // The runtime's own folder for this game: HOME, TMPDIR, shader caches, served config copies.
    std::string data_dir;
    std::string log_file_path;
    ANativeWindow* window = nullptr;
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t run_loop_max_ms = 0;
    uint32_t alarm_seconds = 0;
    bool redirect_stdio_to_log = false;
    LogLevel min_log_level = LogLevel::Info;
    // Shader diagnostics. Empty dump dir => "<log dir>/<log name>_shaders" when a log file is set.
    std::string shader_dump_dir;
    // Dump AIR of every fallback shader + fullscreen debug VS for fallback swapchain draws.
    bool shader_debug = false;
    // Build the recorded PSO library into the pipeline cache and return without starting the game
    // (launcher button "compile PSO"). A normal launch runs the same warm-up for whatever is missing.
    bool pso_warmup_only = false;
    // Launcher switch: build missing recorded PSOs before a normal launch (off = start the game at once; the
    // game then compiles what it needs on its render thread).
    bool pso_warmup = true;
    // Launcher switch: GPU profiling, driver shader statistics, ir3 dumps (MetalDebugOptions::perf_diagnostics).
    bool perf_diagnostics = false;  // launcher Debug tab (2026-12-08: off unless asked)
    // Launcher switch (Debug tab): forensic GPU breadcrumbs for DEVICE_LOST hunting, every run while it is on
    // (MetalDebugOptions::gpu_breadcrumbs). It replaced the marker file machlator_gpu_breadcrumbs.
    bool gpu_breadcrumbs = false;
    // Launcher switch (Debug tab, 2026-12-08): splitting of large indexed draws (indexed_draw_split.hpp, Mesa issue
    // 17166). 0 = Auto (the runtime decides by the GPU and driver), 1 = Off, 2 = On (chunks with a barrier between
    // them) on any GPU and driver. Same values as MetalDebugOptions::split_indexed_draws; it replaced the retired
    // marker file machlator_split_indexed_draws, so a player on the Qualcomm driver can turn it on.
    uint32_t split_indexed_draws = 0;
    // Game setting "Disable Discord SDK" (on by default): a bundled libdiscord_partner_sdk.dylib is replaced by the
    // runtime's offline stub (frameworks/discord_stub.hpp); off = the game's own library is mapped.
    bool discord_stub = true;

    // Custom Vulkan driver (launcher "Drivers" section). Empty driver_lib = system driver.
    std::string vk_driver_dir;
    std::string vk_driver_lib;
    // Mesa Turnip TU_DEBUG flags (comma separated), exported before the driver loads. Ignored by
    // non-Mesa drivers.
    std::string tu_debug;
    // Turnip TU_AUTOTUNE_ALGO (sysmem vs GMEM choice per render pass): bandwidth | profiled | profiled_imm |
    // prefer_sysmem | prefer_gmem; empty = driver default (bandwidth). Ignored by non-Mesa drivers.
    std::string tu_autotune_algo;
    // Mesa ir3 compiler IR3_SHADER_DEBUG flags (e.g. "nopreamble"); empty = unset. Turnip only. A non-empty value
    // also selects its own VkPipelineCache file, so binaries compiled without the flag are not reused.
    std::string ir3_shader_debug;
    // Adreno GPU Turbo (KGSL): gfx::vk::kGpuTurboOff / kGpuTurboMaxClock / kGpuTurboKeepAwake (gpu_turbo.hpp).
    int gpu_turbo = 0;
    // Frame generation (graphics/framegen): the player's own Lossless.dll for LSFG (empty = frame generation is
    // unavailable in this run), the launcher's values (the in-game panel changes them later) and the display's refresh
    // rate.
    std::string lsfg_dll;
    uint32_t frame_gen = 0;          // 0 = off, 2 = x2, 3 = x3
    uint32_t fg_flow_percent = 50;   // LSFG: resolution of the motion field, 25..100
    bool fg_performance = true;      // LSFG's performance chain (false = quality)
    float display_hz = 60.0f;
    // A/B switches of the runtime audit, phase 2 (launcher debug mode, "Runtime A/B"; docs/runtime-audit.md). Bits
    // match MachlatorJni.AB_* / EXP_* in the launcher. kAb*: a set bit brings back the old code path of one change.
    static constexpr uint32_t kAbLegacyRecordingLock = 1u;     // MetalDebugOptions::legacy_recording_lock
    static constexpr uint32_t kAbLegacyDarwinSync = 2u;        // darwin::set_legacy_sync (semaphores, os_unfair_lock)
    static constexpr uint32_t kAbLegacyRecordPaths = 4u;       // MetalDebugOptions::legacy_record_paths (R3-R6, R10)
    static constexpr uint32_t kAbLegacyRwlock = 8u;            // MetalDebugOptions::legacy_rwlock (R1 step 5)
    static constexpr uint32_t kAbLegacyObjc = 16u;             // objc::set_legacy_paths (O4, O10)
    static constexpr uint32_t kAbLegacyAdpfMeasure = 32u;      // perf_hint::set_legacy_measure (V2)
    static constexpr uint32_t kAbLegacyRuntimeThreads = 64u;   // darwin::set_runtime_thread_policy(false) (D4a)
    static constexpr uint32_t kAbLegacySpatialAudio = 128u;    // audio: 36-channel spatial output (O2)
    static constexpr uint32_t kAbLegacyVkDispatch = 256u;      // gfx::vk::set_device_dispatch(false) (R11)
    // Phase 3 (memory).
    static constexpr uint32_t kAbLegacyPrivateMapped = 512u;   // MetalDebugOptions::legacy_private_mapped (M2)
    static constexpr uint32_t kAbLegacyAllocation = 1024u;     // VkContext::set_suballocation(false): dedicated + P10 (M1/M3)
    // 0.1.271 (DXVK / vkd3d-proton review): pipelines named by shader module identifier (old = always from SPIR-V).
    static constexpr uint32_t kAbLegacyModuleIds = 0x800u;     // VkContext::set_module_identifiers_requested(false)
    // kExp*: experiments of the thread policy matrix (D4b, D2, D4c), off by default; a set bit turns one on.
    static constexpr uint32_t kExpBigCoreAffinity = 0x1000u;   // darwin::set_big_core_affinity
    static constexpr uint32_t kExpStagedYield = 0x2000u;       // darwin::set_staged_yield
    // 0.1.272: [[buffer(0..7)]] constant buffers read as push-descriptor UBOs, Qualcomm proprietary driver only.
    // Qualcomm's driver only: constant buffers read through their device address, not push-descriptor UBOs
    // (VkContext::set_ubo_cbuffers_requested(false)). The bit was kExpQcomUboCbuffers (UBOs on) until 0.1.279; since
    // then UBOs are the default and the bit turns them off (A/B, RE Village G-buffer on the system driver, 0.2.64).
    static constexpr uint32_t kExpNoUboCbuffers = 0x4000u;
    static constexpr uint32_t kExpBcDecode = 0x8000u;          // retired in 0.1.282 (decode only when the driver lacks BC): ignored
    static constexpr uint32_t kExpNoRobustImage = 0x100000u;   // VkContext::set_robust_image_off(true)
    static constexpr uint32_t kExpRam8Gb = 0x200000u;          // 8 GB phone: GPU memory balloon + 8 GB budgets
    static constexpr uint32_t kExpSyncFullBlit = 0x400000u;    // MetalDebugOptions sync_test: full barriers at blits + render pass begin
    static constexpr uint32_t kExpZeroNewTextures = 0x800000u; // every new color texture cleared (clear_new_textures)
    // 0.1.76, texture garbage hunt (Lies of P / Stray): launcher Debug switches.
    static constexpr uint32_t kExpTopMipOnly = 0x1000000u;     // MetalDebugOptions::top_mip_only
    static constexpr uint32_t kExpBlackCubes = 0x2000000u;     // MetalDebugOptions::black_cubes
    static constexpr uint32_t kExpBarriersAll = 0x4000000u;    // sync_test: full barriers at all four sites (dispatches too)
    static constexpr uint32_t kExpSlotQuarantine = 0x8000000u; // MetalDebugOptions::slot_quarantine = 300 presents
    static constexpr uint32_t kExpObjcLifecycle = 0x10000000u; // 0.1.77: guest -dealloc / .cxx_* + UE frame pools (test)
    // Adreno 830 DEVICE_LOST hunt (from CyPort 0.1.296-0.1.297): launcher Debug switches.
    static constexpr uint32_t kExpRobustBuffer = 0x20000000u;  // VkContext::set_robust_buffer_on(true)
    static constexpr uint32_t kExpDrawBounds = 0x40000000u;    // MetalDebugOptions::draw_bounds_check
    static constexpr uint32_t kExpCpuCountShift = 16u;       // bits 16-19: darwin::set_reported_cpu_count, 0 = system
    static constexpr uint32_t kExpCpuCountMask = 0xFu << kExpCpuCountShift;
    static constexpr uint32_t exp_cpu_count(uint32_t flags) { return (flags & kExpCpuCountMask) >> kExpCpuCountShift; }
    // 2026-12-08: MTLDevice supportsFamily: Apple8 / Apple9 = yes while ray query is on (was the marker file
    // machlator_rt_family; Control's ray tracing menu).
    static constexpr uint32_t kExpRtGpuFamily = 0x80000000u;   // gfx::metal::set_rt_gpu_family(true)
    // What the launcher's Debug tab still offers (2026-12-08 clean-up, the user's request): the old-code-path A/B
    // switches (kAbLegacy*), the thread policy experiments, robustImageAccess off, the object life cycle test and the
    // texture garbage hunt switches (top mip, black cubes, slot quarantine) are retired. Bits of retired switches that
    // an older launcher saved are dropped here (jni_bridge), so they cannot stay on unseen.
    static constexpr uint32_t kAbKnown = kExpRam8Gb | kExpCpuCountMask | kExpSyncFullBlit | kExpZeroNewTextures |
                                         kExpBarriersAll | kExpRobustBuffer | kExpDrawBounds | kExpRtGpuFamily |
                                         kExpNoUboCbuffers;
    uint32_t ab_flags = 0;
};

// Launches a macOS ARM64 game (Mach-O) inside the runtime, with the game profile cfg.profile_id names when there is
// one. Installs crash signal handlers that dump registers and a Mach-O backtrace to the log file. Returns the game's
// main() result, or 1 when it could not be started.
int run_game(const RunnerConfig& cfg);

// Arguments the launcher adds after machlator_game_args.txt for the next run_game: what the game's store gives a game
// it starts (Epic: -AUTH_PASSWORD=<one-time code> -AUTH_TYPE=exchangecode -epicapp=...). Taken once; logged with the
// values of -AUTH_PASSWORD hidden.
void set_store_args(std::vector<std::string> args);

// What the bundle's launch script (launcher.sh / Launch.sh) asks for, read by the launcher as data (never run): its
// arguments (before the store's), environment variables and working folder ("" = the game root). Next start only.
void set_launch_script(std::vector<std::string> args, std::vector<std::pair<std::string, std::string>> env,
                       std::string cwd);

}  // namespace machlator::game
