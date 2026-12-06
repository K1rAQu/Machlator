#include <android/native_window_jni.h>
#include <dirent.h>
#include <jni.h>
#include <sched.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/device_info.hpp"
#include "core/logger.hpp"
#include "frameworks/frameworks_core.hpp"
#include "game/game_profile.hpp"
#include "game/game_runner.hpp"
#include "graphics/framegen/lsfg_host.hpp"
#include "graphics/metal/metal_api.hpp"
#include "graphics/vulkan/gpu_turbo.hpp"
#include "graphics/vulkan/perf_hint.hpp"
#include "graphics/vulkan/vk_context.hpp"

namespace {

std::string jstring_to_std(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* utf = env->GetStringUTFChars(s, nullptr);
    if (!utf) return {};
    std::string out(utf);
    env->ReleaseStringUTFChars(s, utf);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeRunGame(
    JNIEnv* env,
    jclass /*clazz*/,
    jobject surface,
    jint width,
    jint height,
    jstring game_root,
    jstring data_dir,
    jstring log_path,
    jint alarm_seconds,
    jboolean debug_log,
    jboolean shader_debug,
    jboolean pso_warmup_only,
    jstring vk_driver_dir,
    jstring vk_driver_lib,
    jstring tu_debug,
    jint gpu_turbo,
    jboolean pso_warmup,
    jboolean perf_diagnostics,
    jstring tu_autotune_algo,
    jstring ir3_shader_debug,
    jstring lsfg_dll,
    jint frame_gen,
    jint fg_flow_percent,
    jboolean fg_performance,
    jfloat display_hz,
    jint ab_flags,
    jboolean gpu_breadcrumbs,
    jstring profile_id,
    jstring app_bundle_dir,
    jstring exe_path,
    jstring bundle_id) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;

    machlator::game::RunnerConfig cfg;
    cfg.profile_id = jstring_to_std(env, profile_id);
    cfg.app_bundle_dir = jstring_to_std(env, app_bundle_dir);
    cfg.exe_path = jstring_to_std(env, exe_path);
    cfg.bundle_id = jstring_to_std(env, bundle_id);
    cfg.game_root = jstring_to_std(env, game_root);
    cfg.data_dir = jstring_to_std(env, data_dir);
    cfg.log_file_path = jstring_to_std(env, log_path);
    cfg.window = window;
    cfg.width = width > 0 ? static_cast<uint32_t>(width) : 1920;
    cfg.height = height > 0 ? static_cast<uint32_t>(height) : 1080;
    cfg.alarm_seconds = alarm_seconds > 0 ? static_cast<uint32_t>(alarm_seconds) : 0;
    cfg.run_loop_max_ms = (cfg.alarm_seconds > 0) ? 3000 : 0;
    cfg.redirect_stdio_to_log = true;
    cfg.min_log_level = (debug_log == JNI_TRUE) ? machlator::LogLevel::Debug : machlator::LogLevel::Info;
    cfg.shader_debug = (shader_debug == JNI_TRUE);
    cfg.pso_warmup_only = (pso_warmup_only == JNI_TRUE);
    cfg.vk_driver_dir = jstring_to_std(env, vk_driver_dir);
    cfg.vk_driver_lib = jstring_to_std(env, vk_driver_lib);
    cfg.tu_debug = jstring_to_std(env, tu_debug);
    cfg.tu_autotune_algo = jstring_to_std(env, tu_autotune_algo);
    cfg.ir3_shader_debug = jstring_to_std(env, ir3_shader_debug);
    cfg.gpu_turbo = (gpu_turbo >= machlator::gfx::vk::kGpuTurboOff && gpu_turbo <= machlator::gfx::vk::kGpuTurboKeepAwake)
                        ? static_cast<int>(gpu_turbo)
                        : machlator::gfx::vk::kGpuTurboOff;
    cfg.pso_warmup = (pso_warmup == JNI_TRUE);
    cfg.perf_diagnostics = (perf_diagnostics == JNI_TRUE);
    cfg.gpu_breadcrumbs = (gpu_breadcrumbs == JNI_TRUE);
    cfg.lsfg_dll = jstring_to_std(env, lsfg_dll);
    cfg.frame_gen = (frame_gen == 2 || frame_gen == 3) ? static_cast<uint32_t>(frame_gen) : 0;
    cfg.fg_flow_percent = fg_flow_percent >= 25 && fg_flow_percent <= 100 ? static_cast<uint32_t>(fg_flow_percent) : 50;
    cfg.fg_performance = (fg_performance == JNI_TRUE);
    cfg.display_hz = display_hz;
    cfg.ab_flags = static_cast<uint32_t>(ab_flags) & machlator::game::RunnerConfig::kAbKnown;

    int ret = machlator::game::run_game(cfg);

    if (window) {
        ANativeWindow_release(window);
    }
    return static_cast<jint>(ret);
}

// The game library's question "is there a profile for this bundle?": the profile's id for a CFBundleIdentifier, ""
// when none is built in. Callable in the launcher process (nothing of the runtime is started).
extern "C" JNIEXPORT jstring JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeProfileForBundle(JNIEnv* env, jclass /*clazz*/, jstring bundle_id) {
    machlator::game::GameProfile* profile = machlator::game::find_profile(jstring_to_std(env, bundle_id));
    return env->NewStringUTF(profile ? profile->id() : "");
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetPerfStats(
    JNIEnv* env,
    jclass /*clazz*/,
    jlongArray out_stats) {
    const jsize n = out_stats ? env->GetArrayLength(out_stats) : 0;
    if (n < 4) return;
    machlator::gfx::metal::MetalPerfStats ps{};
    machlator::gfx::metal::get_perf_stats(ps);
    jlong vals[7] = {
        static_cast<jlong>(ps.fps_x10),
        static_cast<jlong>(ps.total_frames),
        static_cast<jlong>(ps.draws_per_sec),
        static_cast<jlong>(ps.gpu_busy_ns),        // [3] cumulative GPU busy time from timestamps, ns
        static_cast<jlong>(ps.generated_frames),   // [4] frames added by frame generation (cumulative)
        static_cast<jlong>(ps.gpu_fault_stubs),    // [5] shaders running as stubs after GPU faults
        static_cast<jlong>(ps.gpu_queue_busy_ns),  // [6] cumulative GPU busy time seen from the CPU, ns (always)
    };
    env->SetLongArrayRegion(out_stats, 0, n < 7 ? n : 7, vals);
}

// On-screen controller -> virtual GCController (runtime/frameworks). Sticks: -1..1 with +y up.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetGamepadState(
    JNIEnv* /*env*/,
    jclass /*clazz*/,
    jint buttons,
    jfloat lx,
    jfloat ly,
    jfloat rx,
    jfloat ry,
    jfloat lt,
    jfloat rt) {
    machlator::frameworks::VirtualGamepadState st;
    st.buttons = static_cast<uint32_t>(buttons);
    st.lx = lx;
    st.ly = ly;
    st.rx = rx;
    st.ry = ry;
    st.lt = lt;
    st.rt = rt;
    machlator::frameworks::set_virtual_gamepad_state(st);
}

// Touch scheme (TouchControlsView) -> AppKit mouse / keyboard events for the game's GameView (runtime/frameworks).
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeMouseMove(JNIEnv* /*env*/, jclass /*clazz*/, jfloat dx, jfloat dy) {
    machlator::frameworks::push_mouse_move_relative(dx, dy);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeMouseMoveTo(JNIEnv* /*env*/, jclass /*clazz*/, jfloat nx, jfloat ny) {
    machlator::frameworks::push_mouse_move_absolute(nx, ny);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeMouseButton(JNIEnv* /*env*/, jclass /*clazz*/, jint button, jboolean down) {
    machlator::frameworks::push_mouse_button(static_cast<int>(button), down == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeMouseScroll(JNIEnv* /*env*/, jclass /*clazz*/, jfloat dx, jfloat dy) {
    machlator::frameworks::push_mouse_scroll(dx, dy);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeKey(JNIEnv* /*env*/, jclass /*clazz*/, jint mac_key_code, jboolean down) {
    machlator::frameworks::push_key(static_cast<uint16_t>(mac_key_code), down == JNI_TRUE);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetCursorMode(JNIEnv* /*env*/, jclass /*clazz*/) {
    return static_cast<jint>(machlator::frameworks::cursor_mode());
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetAppFocused(JNIEnv* /*env*/, jclass /*clazz*/, jboolean focused) {
    machlator::frameworks::set_app_focused(focused == JNI_TRUE);
    // In the background the process may be killed at any time: write out what the pipeline cache gained.
    if (focused != JNI_TRUE) machlator::gfx::metal::on_app_background();
}

// Android onTrimMemory: the runtime gives back GPU memory it holds without using (docs/runtime-audit.md V1).
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeTrimMemory(JNIEnv* /*env*/, jclass /*clazz*/, jint level) {
    machlator::gfx::metal::on_memory_trim(static_cast<int>(level));
}

// Orderly exit (Back twice, or the game returned): pipeline cache and log reach the disk before the launcher kills
// the process. Blocks for the duration of the cache write; call it off the UI thread.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeShutdown(JNIEnv* /*env*/, jclass /*clazz*/) {
    machlator::gfx::metal::shutdown_flush();
}

// --- In-game settings panel: values changed while the game runs ---------------------------------------------------


// Implementation of the game's MetalFX temporal upscaler: 0 = ours, 1 = SGSR 2. Before or while the game runs.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetMtlfxUpscaler(JNIEnv* /*env*/, jclass /*clazz*/, jint impl) {
    machlator::gfx::metal::set_mtlfx_upscaler(impl == 1 ? 1u : 0u);
}

// out[0] = 1 when the game used the MetalFX temporal upscaler within the last 2 s, out[1] = implementation that ran
// (0 ours, 1 SGSR 2), out[2..5] = its frame width, height -> output width, height.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetMtlfxState(JNIEnv* env, jclass /*clazz*/, jintArray out) {
    if (!out || env->GetArrayLength(out) < 6) return;
    machlator::gfx::metal::MtlfxUpscaleState st;
    machlator::gfx::metal::get_mtlfx_upscale_state(st);
    const jint vals[6] = {
        st.active ? 1 : 0,          static_cast<jint>(st.impl),  static_cast<jint>(st.in_w),
        static_cast<jint>(st.in_h), static_cast<jint>(st.out_w), static_cast<jint>(st.out_h),
    };
    env->SetIntArrayRegion(out, 0, 6, vals);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetGpuTurbo(JNIEnv* /*env*/, jclass /*clazz*/, jint mode) {
    return machlator::gfx::vk::set_gpu_turbo(static_cast<int>(mode)) ? JNI_TRUE : JNI_FALSE;
}

extern "C" void darwin_set_reported_memory(uint64_t bytes);  // runtime/darwin/darwin_sysctl_env.cpp

// Launcher setting "memory the game sees", in MiB; 0 = the device's real RAM. Call before nativeRunGame.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetReportedMemoryMb(JNIEnv* /*env*/, jclass /*clazz*/, jint mb) {
    darwin_set_reported_memory(mb > 0 ? static_cast<uint64_t>(mb) << 20 : 0);
}

// The screen the game sees gets another size while it runs (in-game "widescreen" switch).
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetDisplaySize(JNIEnv* /*env*/, jclass /*clazz*/, jint width,
                                                              jint height) {
    if (width > 0 && height > 0) {
        machlator::frameworks::request_display_resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetFpsLimit(JNIEnv* /*env*/, jclass /*clazz*/, jint fps) {
    machlator::gfx::metal::set_fps_limit(fps > 0 ? static_cast<uint32_t>(fps) : 0);
}

// Low latency without frame generation (gfx::metal::set_low_latency); before or while the game runs.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetLowLatency(JNIEnv* /*env*/, jclass /*clazz*/, jboolean on) {
    machlator::gfx::metal::set_low_latency(on == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetPresentUnlocked(JNIEnv* /*env*/, jclass /*clazz*/, jboolean on) {
    machlator::gfx::metal::set_present_unlocked(on == JNI_TRUE);
}

// The game's own frame generation (gfx::metal::set_game_fg): generator 0 auto, 1 camera, 2 motion vectors, 3 LSFG.
// Before or while the game runs.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetGameFg(JNIEnv* /*env*/, jclass /*clazz*/, jint engine) {
    machlator::gfx::metal::set_game_fg(engine < 0 ? 0u : static_cast<uint32_t>(engine));
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetGameFgStatus(JNIEnv* env, jclass /*clazz*/) {
    // ASCII and Cyrillic literals plus ASCII reasons: valid (modified) UTF-8.
    return env->NewStringUTF(machlator::gfx::metal::game_fg_status_text().c_str());
}

// ADPF performance hint session (gfx::vk::perf_hint): 0 = off, 1 = on, 2 = on + prefer power efficiency.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetAdpf(JNIEnv* /*env*/, jclass /*clazz*/, jint mode) {
    machlator::gfx::vk::perf_hint::configure(mode > 0, mode == 2);
}

// out[0] = stage (gfx::metal::StartupStage), out[1] = done, out[2] = total (0 for stages without a count).
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetStartupProgress(JNIEnv* env, jclass /*clazz*/, jintArray out) {
    if (!out || env->GetArrayLength(out) < 3) return;
    int stage = 0;
    uint32_t done = 0, total = 0;
    machlator::gfx::metal::get_startup_progress(stage, done, total);
    const jint vals[3] = {stage, static_cast<jint>(done), static_cast<jint>(total)};
    env->SetIntArrayRegion(out, 0, 3, vals);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeLogLine(JNIEnv* env, jclass /*clazz*/, jstring text) {
    MLR_LOGI("MLR_UI", "%s", jstring_to_std(env, text).c_str());
}

// The game's config variables, through the active game profile (runtime/game/game_profile.hpp; without a profile
// every call reports "not available"). type: 1 bool, 2 int, 3 float (a hint, used only for a variable of an unlisted
// class); mode: 0 = the value itself, 1 = the game's own value times `value`.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGameVarsReady(JNIEnv* /*env*/, jclass /*clazz*/) {
    machlator::game::GameProfile* profile = machlator::game::active_profile();
    return profile && profile->vars_ready() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGameVarSet(JNIEnv* env, jclass /*clazz*/, jstring group, jstring name,
                                                          jint type, jint mode, jfloat value) {
    namespace cg = machlator::game;
    cg::GameProfile* profile = cg::active_profile();
    if (!profile) return JNI_FALSE;
    const std::string g = jstring_to_std(env, group), n = jstring_to_std(env, name);
    return profile->var_set(g.c_str(), n.c_str(), static_cast<cg::GameVarType>(type),
                            mode == 1 ? cg::GameVarMode::Scale : cg::GameVarMode::Absolute, value)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGameVarReset(JNIEnv* env, jclass /*clazz*/, jstring group,
                                                            jstring name) {
    machlator::game::GameProfile* profile = machlator::game::active_profile();
    if (!profile) return JNI_FALSE;
    const std::string g = jstring_to_std(env, group), n = jstring_to_std(env, name);
    return profile->var_reset(g.c_str(), n.c_str()) ? JNI_TRUE : JNI_FALSE;
}

// out[0] = current value, out[1] = the game's value (differs from out[0] under an override), out[2] = 1 overridden.
// Returns false when the variable is not available (unknown build, not registered, config system not created yet).
extern "C" JNIEXPORT jboolean JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGameVarGet(JNIEnv* env, jclass /*clazz*/, jstring group, jstring name,
                                                          jint type, jfloatArray out) {
    namespace cg = machlator::game;
    cg::GameProfile* profile = cg::active_profile();
    if (!profile) return JNI_FALSE;
    const std::string g = jstring_to_std(env, group), n = jstring_to_std(env, name);
    const cg::GameVarValue v = profile->var_get(g.c_str(), n.c_str(), static_cast<cg::GameVarType>(type));
    if (!v.found) return JNI_FALSE;
    if (out && env->GetArrayLength(out) >= 3) {
        const jfloat vals[3] = {v.current, v.game, v.overridden ? 1.0f : 0.0f};
        env->SetFloatArrayRegion(out, 0, 3, vals);
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetFrameGen(JNIEnv* /*env*/, jclass /*clazz*/, jint multiplier,
                                                           jint flow_percent, jboolean performance) {
    machlator::gfx::framegen::set_live(multiplier > 0 ? static_cast<uint32_t>(multiplier) : 0,
                                       flow_percent > 0 ? static_cast<uint32_t>(flow_percent) : 50,
                                       performance == JNI_TRUE);
}

// The display's refresh rate changed while the game runs (the activity polls Display.refreshRate): frame pacing
// (game frame generation, its battery saver, LSFG) follows it. The rate the game itself is told does not change.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetDisplayRate(JNIEnv* /*env*/, jclass /*clazz*/, jfloat hz) {
    machlator::gfx::framegen::set_display_hz(hz);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetFrameGenStatus(JNIEnv* env, jclass /*clazz*/) {
    // Built from ASCII and Cyrillic literals plus the engine's ASCII reason: valid (modified) UTF-8.
    return env->NewStringUTF(machlator::gfx::framegen::status_text().c_str());
}

// CPU cores the game may run on: bit i = core i. Applied to every thread the process has now; threads created later
// inherit the mask of the thread that creates them. Returns the number of threads the kernel refused (0 = all set),
// -1 when the mask names no core.
extern "C" JNIEXPORT jint JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetCpuAffinity(JNIEnv* /*env*/, jclass /*clazz*/, jlong mask) {
    cpu_set_t set;
    CPU_ZERO(&set);
    int cores = 0;
    for (int i = 0; i < 64; ++i) {
        if ((static_cast<uint64_t>(mask) >> i) & 1ULL) {
            CPU_SET(i, &set);
            ++cores;
        }
    }
    if (cores == 0) {
        MLR_LOGW("MLR_JNI", "CPU affinity: empty mask ignored");
        return -1;
    }
    int threads = 0, failed = 0, first_errno = 0;
    if (DIR* dir = opendir("/proc/self/task")) {
        while (dirent* e = readdir(dir)) {
            const int tid = atoi(e->d_name);
            if (tid <= 0) continue;
            ++threads;
            if (sched_setaffinity(tid, sizeof(set), &set) != 0) {
                // ESRCH: the thread ended while the list was read.
                if (errno != ESRCH) {
                    if (failed++ == 0) first_errno = errno;
                }
            }
        }
        closedir(dir);
    } else {
        failed = 1;
        first_errno = errno;
    }
    if (failed) {
        MLR_LOGW("MLR_JNI", "CPU affinity mask 0x%llx (%d cores): refused for %d of %d threads (%s; cores outside the "
                 "app's cpuset cannot be used)", static_cast<unsigned long long>(mask), cores, failed, threads,
                 strerror(first_errno));
    } else {
        MLR_LOGI("MLR_JNI", "CPU affinity mask 0x%llx (%d cores) set for %d threads", static_cast<unsigned long long>(mask),
                 cores, threads);
    }
    return failed;
}

// The SoC's marketing name from the launcher's table (SocNames.kt): the log's device line and the CPU name the game
// reads (sysctl machdep.cpu.brand_string). Called before nativeRunGame.
extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSetSocName(JNIEnv* env, jclass /*clazz*/, jstring name) {
    machlator::device::set_soc_brand(jstring_to_std(env, name).c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSurfaceLost(JNIEnv* /*env*/, jclass /*clazz*/) {
    machlator::gfx::metal::surface_lost();
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSurfaceResized(JNIEnv* /*env*/, jclass /*clazz*/, jint width,
                                                              jint height) {
    machlator::gfx::metal::surface_resized(width > 0 ? static_cast<uint32_t>(width) : 0,
                                           height > 0 ? static_cast<uint32_t>(height) : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeSurfaceAvailable(JNIEnv* env, jclass /*clazz*/, jobject surface) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    // Ownership of the acquired window passes to the Metal layer.
    if (window) machlator::gfx::metal::surface_available(window);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_K1rAQu_Machlator_MachlatorJni_nativeGetRecentLog(
    JNIEnv* env,
    jclass /*clazz*/,
    jint max_lines) {
    char buf[4096];
    machlator::get_recent_log_lines(buf, sizeof(buf), static_cast<int>(max_lines));
    // NewStringUTF expects modified UTF-8; replace bytes that could make it abort
    // (embedded invalid sequences from game strings) with '?'.
    for (unsigned char* p = reinterpret_cast<unsigned char*>(buf); *p; ++p) {
        if (*p >= 0x80) *p = '?';
    }
    return env->NewStringUTF(buf);
}
