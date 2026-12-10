// Pipeline libraries and background pipeline compiles (0.1.270). Included by metal_runtime_pso_library.inl after
// compile_graphics_pipeline_for_rp, before dev_new_render_pso.
//
// Why: the game creates every render PSO on its loader thread and waits for it, and on a cold pipeline cache that
// thread compiled without a break (log 102856: 9.5-10.7 s of compiling per 10 s window). Mesa Turnip keys a full
// pipeline's shaders by ALL its stages together (tu_pipeline.cc, tu_hash_shaders), so one vertex shader paired with
// ten fragment shaders is compiled ten times. Three ideas taken from DXVK / vkd3d-proton:
//  1. FAIL_ON_PIPELINE_COMPILE_REQUIRED: ask the pipeline cache for the full pipeline first; a hit costs ~1 ms and
//     gives the same pipeline as before (warm runs change nothing).
//  2. On a miss: link the pipeline from four VK_EXT_graphics_pipeline_library parts (vertex input, vertex shader,
//     fragment shader, colour output). Each shader is compiled once per run (and its library is a cache hit on later
//     runs); the link without link-time optimisation compiles nothing (Turnip: "goto done").
//  3. A low-priority background thread compiles the full, optimised pipeline and publishes it in pso->optimized;
//     render_pso_main_pipeline() prefers it from then on, and the pipeline cache has it for the next run.
// The game's call still returns a finished, usable PSO: its loader / render thread contract is unchanged (the 0.1.267
// pool broke it). Background queue jobs also precompile compute pipelines (dev_new_compute_pso).
// Rollback: marker file machlator_no_pipeline_library (MetalDebugOptions::pipeline_library).

// --- Background queue -------------------------------------------------------------------------------------------
// Two priorities: "high" = compute pipelines a dispatch will soon need; "low" = full compiles that replace linked
// pipelines and cache fills. At most one low job runs at a time (heat: the loader thread compiles libraries too).
// Each job has an owner (a PSO, or null); bg_cancel_owner() drops the owner's queued jobs and waits for its running
// ones, so a job never touches a released PSO.
struct BgJob {
    const void* owner = nullptr;
    bool high = false;
    std::function<void()> run;
};

namespace {
std::mutex g_bg_mtx;
std::condition_variable g_bg_work_cv;
std::condition_variable g_bg_done_cv;
// Compute pipelines a dispatch is skipping right now (bg_submit_urgent): taken before everything else.
std::deque<BgJob> g_bg_urgent MLR_GUARDED_BY(g_bg_mtx);
std::deque<BgJob> g_bg_high MLR_GUARDED_BY(g_bg_mtx);
std::deque<BgJob> g_bg_low MLR_GUARDED_BY(g_bg_mtx);
std::unordered_multiset<const void*> g_bg_running_owners MLR_GUARDED_BY(g_bg_mtx);
uint32_t g_bg_running MLR_GUARDED_BY(g_bg_mtx) = 0;
uint32_t g_bg_running_low MLR_GUARDED_BY(g_bg_mtx) = 0;
bool g_bg_started MLR_GUARDED_BY(g_bg_mtx) = false;
bool g_bg_stopped MLR_GUARDED_BY(g_bg_mtx) = false;
thread_local bool t_bg_worker = false;
// "Do not wait for shader compiles" (set_async_compute; a per-game switch of the launcher, on by default for Unreal
// Engine games): a compute pipeline that is not built yet is compiled by the background threads and the dispatches
// that need it are skipped until it is ready, instead of compiling on the game's thread. Lies of P (UE4 4.27, log of
// 0.1.22): 164 compute pipelines built at their first dispatch in 3.5 minutes, 16.5 s of stalled frames, gaps of up
// to 1.3 s between frames; UE4 creates a compute PSO and dispatches it at once, with a threadgroup size known only
// then, so nothing can be built ahead on the first encounter. The cost: what such a shader computes appears a
// fraction of a second late the first time it is seen.
std::atomic<bool> g_async_compute{false};
std::atomic<uint64_t> g_cs_async_skips{0};
// Set by compute_variant when it returned no pipeline for that reason (the dispatch is skipped, not an error).
thread_local bool t_cs_async_skip = false;
std::atomic<uint64_t> g_bg_jobs_high{0}, g_bg_jobs_low{0}, g_bg_done_high{0}, g_bg_done_low{0};
std::atomic<uint64_t> g_bg_busy_ns{0}, g_bg_cancelled{0}, g_bg_max_queue{0};

// Queue lengths for the HUD (g_hud_q_*): copied after every change, under g_bg_mtx.
void bg_publish_sizes_locked() MLR_REQUIRES(g_bg_mtx) {
    g_hud_q_urgent.store(static_cast<uint32_t>(g_bg_urgent.size()), std::memory_order_relaxed);
    g_hud_q_background.store(static_cast<uint32_t>(g_bg_high.size() + g_bg_low.size()), std::memory_order_relaxed);
}

void bg_worker(uint32_t index) {
    char name[16];
    std::snprintf(name, sizeof(name), "mlr-bgpso-%u", index);
    pthread_setname_np(pthread_self(), name);
    // Below the game's threads (these compiles only replace pipelines that already work), on the middle cores.
    darwin::apply_compile_thread_policy(name, 10);
    t_bg_worker = true;
    for (;;) {
        BgJob job;
        {
            UniqueLock lock(g_bg_mtx);
            g_bg_work_cv.wait(lock.std_lock(), []() MLR_NO_THREAD_SAFETY_ANALYSIS {
                return g_bg_stopped || !g_bg_urgent.empty() || !g_bg_high.empty() ||
                       (!g_bg_low.empty() && g_bg_running_low == 0);
            });
            if (g_bg_stopped) return;
            if (!g_bg_urgent.empty()) {
                job = std::move(g_bg_urgent.front());
                g_bg_urgent.pop_front();
            } else if (!g_bg_high.empty()) {
                job = std::move(g_bg_high.front());
                g_bg_high.pop_front();
            } else {
                job = std::move(g_bg_low.front());
                g_bg_low.pop_front();
                ++g_bg_running_low;
            }
            ++g_bg_running;
            g_bg_running_owners.insert(job.owner);
            bg_publish_sizes_locked();
        }
        const int64_t t0 = steady_now_ns();
        if (job.high) {
            job.run();
        } else {
            // A full compile that only replaces a working pipeline: it waits for the compile governor when the phone
            // is hot (compile_governor.hpp). Compute jobs a dispatch may wait for never do.
            compile_gov::Slot slot;
            job.run();
        }
        g_bg_busy_ns.fetch_add(static_cast<uint64_t>(steady_now_ns() - t0), std::memory_order_relaxed);
        (job.high ? g_bg_done_high : g_bg_done_low).fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard lock(g_bg_mtx);
            --g_bg_running;
            if (!job.high) --g_bg_running_low;
            g_bg_running_owners.erase(g_bg_running_owners.find(job.owner));
            job.run = nullptr;  // captured references go here, under no other lock
        }
        g_bg_done_cv.notify_all();
        g_bg_work_cv.notify_all();  // a low job may start now
    }
}
}  // namespace

namespace {
// Queues `run` on `q` (`high` = counted as a compute job); false = the queue is stopped.
bool bg_submit_to(std::deque<BgJob>& q, const void* owner, bool high, std::function<void()> run) {
    size_t depth = 0;
    {
        std::lock_guard lock(g_bg_mtx);
        if (g_bg_stopped) return false;
        if (!g_bg_started) {
            g_bg_started = true;
            for (uint32_t i = 0; i < 2; ++i) std::thread(bg_worker, i).detach();
            MLR_LOGI(kTag, "Background pipeline compiles: 2 threads at nice 10 (compute pipelines a dispatch waits for "
                     "first, then those ahead of their first dispatch; full compiles that replace pipelines linked from "
                     "libraries, one at a time)");
        }
        q.push_back(BgJob{owner, high, std::move(run)});
        depth = g_bg_urgent.size() + g_bg_high.size() + g_bg_low.size();
        bg_publish_sizes_locked();
    }
    (high ? g_bg_jobs_high : g_bg_jobs_low).fetch_add(1, std::memory_order_relaxed);
    uint64_t m = g_bg_max_queue.load(std::memory_order_relaxed);
    while (depth > m && !g_bg_max_queue.compare_exchange_weak(m, depth, std::memory_order_relaxed)) {
    }
    g_bg_work_cv.notify_one();
    return true;
}
}  // namespace

// Queues `run`; false = the queue is stopped (the caller does without).
bool bg_submit(const void* owner, bool high, std::function<void()> run) {
    return bg_submit_to(high ? g_bg_high : g_bg_low, owner, high, std::move(run));
}

// A compute pipeline a dispatch is skipping until it exists: ahead of every other queued job.
// (The queue is only named here; bg_submit_to takes the lock before it touches it.)
MLR_NO_THREAD_SAFETY_ANALYSIS bool bg_submit_urgent(const void* owner, std::function<void()> run) {
    return bg_submit_to(g_bg_urgent, owner, true, std::move(run));
}

// The owner goes away: its queued jobs are dropped, its running ones finish first. Free when it has none.
void bg_cancel_owner(const void* owner) {
    if (!owner) return;
    UniqueLock lock(g_bg_mtx);
    if (!g_bg_started) return;
    auto drop = [owner](std::deque<BgJob>& q) {
        const size_t before = q.size();
        std::erase_if(q, [owner](const BgJob& j) { return j.owner == owner; });
        g_bg_cancelled.fetch_add(before - q.size(), std::memory_order_relaxed);
    };
    drop(g_bg_urgent);
    drop(g_bg_high);
    drop(g_bg_low);
    bg_publish_sizes_locked();
    g_bg_done_cv.wait(lock.std_lock(), [owner]() MLR_NO_THREAD_SAFETY_ANALYSIS { return g_bg_running_owners.count(owner) == 0; });
}

size_t bg_queued() {
    std::lock_guard lock(g_bg_mtx);
    return g_bg_urgent.size() + g_bg_high.size() + g_bg_low.size();
}

// shutdown_flush: no new jobs, queued ones dropped, running ones waited for (at most 5 s), so no background thread is
// inside the driver when the device goes away.
void bg_stop() {
    UniqueLock lock(g_bg_mtx);
    if (g_bg_stopped) return;
    g_bg_stopped = true;
    const size_t dropped = g_bg_urgent.size() + g_bg_high.size() + g_bg_low.size();
    g_bg_urgent.clear();
    g_bg_high.clear();
    g_bg_low.clear();
    bg_publish_sizes_locked();
    g_bg_work_cv.notify_all();
    g_bg_done_cv.wait_for(lock.std_lock(), std::chrono::seconds(5), []() MLR_NO_THREAD_SAFETY_ANALYSIS { return g_bg_running == 0; });
    if (g_bg_started) {
        MLR_LOGI(kTag, "Background pipeline compiles stopped: %llu compute + %llu full compiles done, %llu cancelled "
                 "with their PSO, %zu queued dropped, %.1f s busy in all",
                 static_cast<unsigned long long>(g_bg_done_high.load()),
                 static_cast<unsigned long long>(g_bg_done_low.load()),
                 static_cast<unsigned long long>(g_bg_cancelled.load()), dropped,
                 static_cast<double>(g_bg_busy_ns.load()) * 1e-9);
    }
}

// --- Pipeline libraries -----------------------------------------------------------------------------------------
namespace {
std::mutex g_gpl_mtx;
std::unordered_map<std::string, VkPipeline> g_gpl_libs MLR_GUARDED_BY(g_gpl_mtx);
constexpr size_t kGplMaxLibs = 6000;  // then the map starts over (linked pipelines stay valid without their libraries)
// Library parts dropped when the map started over. Another thread inside gpl_link may still hold one of them (it took
// the raw handle from the map and links with it after building the other parts, which can take long), so they go to
// the retire queue only once no gpl_link is running (GplUse). Until 2026-12-09 they were retired at once.
std::vector<VkPipeline> g_gpl_dropped MLR_GUARDED_BY(g_gpl_mtx);
std::atomic<uint32_t> g_gpl_active{0};  // gpl_link calls past their early returns

// Held by gpl_link while it uses library handles. The last one out retires the dropped parts: a gpl_link that starts
// later finds only parts that are in the map (the dropped ones left it before they were queued here).
struct GplUse {
    GplUse() { g_gpl_active.fetch_add(1); }
    ~GplUse() {
        if (g_gpl_active.fetch_sub(1) != 1) return;
        std::vector<VkPipeline> dropped;
        {
            std::lock_guard lock(g_gpl_mtx);
            if (g_gpl_active.load() != 0) return;  // another one started meanwhile: it retires them
            dropped.swap(g_gpl_dropped);
        }
        if (!dropped.empty()) retire_pipelines(std::move(dropped));
    }
    GplUse(const GplUse&) = delete;
    GplUse& operator=(const GplUse&) = delete;
};
// "Pipeline libraries" log line (perf log, every 10 s) and the totals.
std::atomic<uint64_t> g_gpl_cache_hits{0};   // full pipeline found in the cache (FAIL_ON_PIPELINE_COMPILE_REQUIRED)
std::atomic<uint64_t> g_gpl_cache_ns{0};
std::atomic<uint64_t> g_gpl_linked{0};       // pipelines linked from libraries
std::atomic<uint64_t> g_gpl_link_ns{0};
std::atomic<uint64_t> g_gpl_libs_made{0};    // library parts created (shader parts compile, or hit the cache)
std::atomic<uint64_t> g_gpl_libs_ns{0};
std::atomic<uint64_t> g_gpl_libs_reused{0};
std::atomic<uint64_t> g_gpl_failed{0};       // library path failed; the caller compiled in full
std::atomic<uint64_t> g_gpl_optimized{0};    // full compiles published in pso->optimized
std::atomic<uint64_t> g_gpl_opt_ns{0};
std::atomic<uint64_t> g_gpl_variant_fills{0};  // pass-format / depth-clamp variants: full compile only for the cache

bool gpl_on() {
    return g_debug_opts.pipeline_library && g_vk && g_vk->supports_pipeline_library() &&
           g_vk->pipeline_library_fast_linking() && g_vk->supports_cache_control() && !t_psolib_warmup &&
           !g_gbuffer_null_fs && !g_gbuffer_null_vs && !g_gbuffer_raster_discard;
}

// A stable name for a function's shader: the PSO library key (FNV of stage, name and AIR) when there is one.
std::string gpl_fn_key(MlrMTLFunction* fn) {
    char b[64];
    if (fn->lib_key) {
        std::snprintf(b, sizeof(b), "%016llx%s", static_cast<unsigned long long>(fn->lib_key), fn->is_fallback ? "s" : "");
    } else {
        std::snprintf(b, sizeof(b), "%s/%zu", trace_fn_tag(fn).c_str(), fn_words(fn));
    }
    return b;
}

// The library part `key`, made by `fill` when this run has none yet. Created outside the lock; a race keeps one.
template <typename Fill>
VkPipeline gpl_lib(const std::string& key, VkGraphicsPipelineLibraryFlagsEXT part, Fill&& fill) {
    {
        std::lock_guard lock(g_gpl_mtx);
        if (auto it = g_gpl_libs.find(key); it != g_gpl_libs.end()) {
            g_gpl_libs_reused.fetch_add(1, std::memory_order_relaxed);
            return it->second;
        }
    }
    VkGraphicsPipelineLibraryCreateInfoEXT li{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
    li.flags = part;
    VkGraphicsPipelineCreateInfo g{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    g.pNext = &li;
    g.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    std::vector<VkShaderModule> temp;
    VkPipeline lib = VK_NULL_HANDLE;
    const int64_t t0 = steady_now_ns();
    // fill(g, temp, by_id): 0 = failed, 1 = stage from its module, 2 = stage named by module identifier (asked of the
    // pipeline cache only; a miss fills again from the module, fn_stage_by_identifier).
    int filled = fill(g, temp, true);
    if (filled == 2) {
        g.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        g_pipeline_compile_depth.fetch_add(1, std::memory_order_relaxed);
        g_hud_building_gfx.fetch_add(1, std::memory_order_relaxed);
        const VkResult r = vkCreateGraphicsPipelines(g_vk->device(), g_vk->pipeline_cache(), 1, &g, nullptr, &lib);
        g_hud_building_gfx.fetch_sub(1, std::memory_order_relaxed);
        g_pipeline_compile_depth.fetch_sub(1, std::memory_order_relaxed);
        (r == VK_SUCCESS ? g_stat_fn_id_hits : g_stat_fn_id_misses).fetch_add(1, std::memory_order_relaxed);
        if (r != VK_SUCCESS) {
            lib = VK_NULL_HANDLE;
            g.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
            filled = fill(g, temp, false);
        } else {
            filled = 0;  // made
        }
    }
    if (filled) {
        g_pipeline_compile_depth.fetch_add(1, std::memory_order_relaxed);
        g_hud_building_gfx.fetch_add(1, std::memory_order_relaxed);
        if (vkCreateGraphicsPipelines(g_vk->device(), g_vk->pipeline_cache(), 1, &g, nullptr, &lib) != VK_SUCCESS) {
            lib = VK_NULL_HANDLE;
        }
        g_hud_building_gfx.fetch_sub(1, std::memory_order_relaxed);
        g_pipeline_compile_depth.fetch_sub(1, std::memory_order_relaxed);
    }
    for (VkShaderModule m : temp) vkDestroyShaderModule(g_vk->device(), m, nullptr);
    const int64_t dt = steady_now_ns() - t0;
    g_gpl_libs_ns.fetch_add(static_cast<uint64_t>(dt), std::memory_order_relaxed);
    g_pipeline_compile_ns.fetch_add(static_cast<uint64_t>(dt), std::memory_order_relaxed);
    if (lib == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    g_gpl_libs_made.fetch_add(1, std::memory_order_relaxed);
    size_t dropped = 0;
    {
        std::lock_guard lock(g_gpl_mtx);
        if (auto it = g_gpl_libs.find(key); it != g_gpl_libs.end()) {
            vkDestroyPipeline(g_vk->device(), lib, nullptr);
            return it->second;
        }
        if (g_gpl_libs.size() >= kGplMaxLibs) {
            // Pipelines already linked from them do not need them (VK_KHR_pipeline_library); a gpl_link running now
            // may, so they wait for the last one to end (GplUse) and then go through the retire queue.
            dropped = g_gpl_libs.size();
            for (auto& kv : g_gpl_libs) g_gpl_dropped.push_back(kv.second);
            g_gpl_libs.clear();
        }
        g_gpl_libs.emplace(key, lib);
    }
    if (dropped != 0) MLR_LOGI(kTag, "Pipeline libraries: %zu parts made this run, the map starts over", dropped);
    return lib;
}
}  // namespace

// The pipeline linked from libraries for this state; null = the caller compiles in full. Only the plain case: both game
// stages present, rasterisation on, no debug / experiment stages.
VkPipeline gpl_link(MlrMTLFunction* vs_fn, MlrMTLFunction* fs_fn, bool raster, const RtSignature& sig,
                    const BlendStates& blend, VkPipelineLayout layout, VkRenderPass rp, const VertexInputState* vin,
                    bool depth_clamp) {
    // States this path does not take compile in full on the calling thread. Counted by reason and logged at 1, 2, 4,
    // 8... of each: with Lies of P (UE4) nearly every new pipeline went this way and stalled the frame (log of
    // 0.1.17: 4517 new pipelines, 100 s of compile stalls in 8 minutes, 3 linked), and the log did not say why.
    auto not_taken = [&](int reason) -> VkPipeline {
        static const char* const kWhy[] = {"rasterisation off or no render pass", "no vertex function / its module is gone",
                                           "no fragment function (depth-only)", "the fragment function's module is gone"};
        static std::atomic<uint64_t> s_n[4];
        const uint64_t n = s_n[reason].fetch_add(1, std::memory_order_relaxed) + 1;
        if ((n & (n - 1)) == 0) {
            MLR_LOGI(kTag, "Pipeline libraries: not used, %s: %llu so far (vs=%s fs=%s); compiled in full on the game's "
                     "thread", kWhy[reason], static_cast<unsigned long long>(n), fn_name_or(vs_fn, "none"), fn_name_or(fs_fn, "none"));
        }
        return VK_NULL_HANDLE;
    };
    if (!raster || rp == VK_NULL_HANDLE || layout == VK_NULL_HANDLE) return not_taken(0);
    // The libraries are built with the shared layout: a framebuffer fetch pipeline (g_fetch_pipeline_layout) is
    // compiled in full.
    if (layout != g_shared_pipeline_layout) return VK_NULL_HANDLE;
    if (!vs_fn || vs_fn->isa != g_cls_function || !fn_has_module(vs_fn)) return not_taken(1);
    if (!fs_fn || fs_fn->isa != g_cls_function) return not_taken(2);
    if (!fn_has_module(fs_fn)) return not_taken(3);
    depth_clamp = depth_clamp && g_vk->depth_clamp_enabled();
    const GplUse gpl_use;  // the library handles below stay alive until this returns
    // Vertex input state goes into its own part only: the others are keyed without it.
    GfxFixedState fx(raster, sig, blend, nullptr, depth_clamp);
    GfxFixedState fx_vin(raster, sig, blend, vin, depth_clamp);
    char rpb[32];
    std::snprintf(rpb, sizeof(rpb), "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(rp)));

    const std::string vi_key = std::string("V|") + (vin ? vin->key : "-") + (vin && vin->dyn_stride_mask ? "|d" : "");
    const VkPipeline vi_lib = gpl_lib(vi_key, VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT,
                                      [&](VkGraphicsPipelineCreateInfo& g, std::vector<VkShaderModule>&, bool) -> int {
                                          g.pVertexInputState = &fx_vin.vi;
                                          g.pInputAssemblyState = &fx_vin.ia;
                                          g.pDynamicState = &fx_vin.dyn;
                                          return true;
                                      });
    const std::string pr_key = "P|" + gpl_fn_key(vs_fn) + "|" + rpb + (depth_clamp ? "|c" : "");
    const VkPipeline pr_lib = gpl_lib(pr_key, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT,
                                      [&](VkGraphicsPipelineCreateInfo& g, std::vector<VkShaderModule>& temp,
                                          bool by_id) -> int {
                                          static thread_local VkPipelineShaderStageCreateInfo s;
                                          static thread_local VkPipelineShaderStageModuleIdentifierCreateInfoEXT idci;
                                          s = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
                                          s.stage = VK_SHADER_STAGE_VERTEX_BIT;
                                          s.pName = "main";
                                          by_id = by_id && fn_has_identifier(vs_fn);
                                          if (by_id) {
                                              fn_stage_by_identifier(vs_fn, s, idci);
                                          } else {
                                              s.module = fn_module_for_compile(vs_fn, temp);
                                              if (s.module == VK_NULL_HANDLE) return 0;
                                          }
                                          g.stageCount = 1;
                                          g.pStages = &s;
                                          g.pViewportState = &fx.vps;
                                          g.pRasterizationState = &fx.rs;
                                          g.pDynamicState = &fx.dyn;
                                          g.layout = layout;
                                          g.renderPass = rp;
                                          return by_id ? 2 : 1;
                                      });
    // The multisample state (alphaToCoverage) is part of both the fragment-shader and the fragment-output parts, and
    // the two must agree: both keys carry it.
    const char* const a2c = fx.ms.alphaToCoverageEnable ? "|a2c" : "";
    const std::string fs_key = "F|" + gpl_fn_key(fs_fn) + "|" + rpb + a2c;
    const VkPipeline fs_lib = gpl_lib(fs_key, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT,
                                      [&](VkGraphicsPipelineCreateInfo& g, std::vector<VkShaderModule>& temp,
                                          bool by_id) -> int {
                                          static thread_local VkPipelineShaderStageCreateInfo s;
                                          static thread_local VkPipelineShaderStageModuleIdentifierCreateInfoEXT idci;
                                          s = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
                                          s.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                                          s.pName = "main";
                                          s.pNext = g_vk->wave64_stage_pnext(VK_SHADER_STAGE_FRAGMENT_BIT);
                                          by_id = by_id && fn_has_identifier(fs_fn);
                                          if (by_id) {
                                              fn_stage_by_identifier(fs_fn, s, idci);
                                          } else {
                                              s.module = fn_module_for_compile(fs_fn, temp);
                                              if (s.module == VK_NULL_HANDLE) return 0;
                                          }
                                          g.stageCount = 1;
                                          g.pStages = &s;
                                          g.pDepthStencilState = &fx.dss;
                                          g.pMultisampleState = &fx.ms;
                                          g.pDynamicState = &fx.dyn;
                                          g.layout = layout;
                                          g.renderPass = rp;
                                          return by_id ? 2 : 1;
                                      });
    std::string fo_key = std::string("O|") + rpb + a2c + "|";
    fo_key.append(reinterpret_cast<const char*>(fx.cbas.data()),
                  fx.n_color * sizeof(VkPipelineColorBlendAttachmentState));
    const VkPipeline fo_lib = gpl_lib(fo_key, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT,
                                      [&](VkGraphicsPipelineCreateInfo& g, std::vector<VkShaderModule>&, bool) -> int {
                                          g.pColorBlendState = &fx.cb;
                                          g.pMultisampleState = &fx.ms;
                                          g.pDynamicState = &fx.dyn;
                                          g.renderPass = rp;
                                          return true;
                                      });
    if (!vi_lib || !pr_lib || !fs_lib || !fo_lib) {
        if (g_gpl_failed.fetch_add(1, std::memory_order_relaxed) < 8) {
            MLR_LOGW(kTag, "Pipeline libraries: a part failed (vi=%d vs=%d fs=%d out=%d) for vs=%s fs=%s; compiled in "
                     "full", vi_lib ? 1 : 0, pr_lib ? 1 : 0, fs_lib ? 1 : 0, fo_lib ? 1 : 0, fn_tag(vs_fn), fn_tag(fs_fn));
        }
        return VK_NULL_HANDLE;
    }
    const VkPipeline libs[4] = {vi_lib, pr_lib, fs_lib, fo_lib};
    VkPipelineLibraryCreateInfoKHR lci{VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR};
    lci.libraryCount = 4;
    lci.pLibraries = libs;
    VkGraphicsPipelineCreateInfo g{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    g.pNext = &lci;
    g.layout = layout;
    g.renderPass = rp;
    VkPipeline pipe = VK_NULL_HANDLE;
    const int64_t t0 = steady_now_ns();
    const VkResult r = vkCreateGraphicsPipelines(g_vk->device(), VK_NULL_HANDLE, 1, &g, nullptr, &pipe);
    const int64_t dt = steady_now_ns() - t0;
    g_gpl_link_ns.fetch_add(static_cast<uint64_t>(dt), std::memory_order_relaxed);
    g_pipeline_compile_ns.fetch_add(static_cast<uint64_t>(dt), std::memory_order_relaxed);
    if (r != VK_SUCCESS) {
        if (g_gpl_failed.fetch_add(1, std::memory_order_relaxed) < 8) {
            MLR_LOGW(kTag, "Pipeline libraries: link failed (%d) for vs=%s fs=%s; compiled in full",
                     static_cast<int>(r), fn_tag(vs_fn), fn_tag(fs_fn));
        }
        return VK_NULL_HANDLE;
    }
    const uint64_t n = g_gpl_linked.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 3) {
        MLR_LOGI(kTag, "Pipeline libraries: linked pipeline #%llu in %.2f ms (vs=%s fs=%s); the full compile follows "
                 "in the background", static_cast<unsigned long long>(n), static_cast<double>(dt) * 1e-6,
                 fn_tag(vs_fn), fn_tag(fs_fn));
    }
    return pipe;
}

// A pipeline for this state without a full compile on the calling thread: the full pipeline when the cache has it
// (*linked = false), else one linked from libraries (*linked = true; the caller queues the full compile). Null = the
// path is off or failed: the caller compiles in full as before.
VkPipeline gpl_fast_pipeline(MlrMTLFunction* vs_fn, MlrMTLFunction* fs_fn, bool raster, const RtSignature& sig,
                             const BlendStates& blend, VkPipelineLayout layout, VkRenderPass rp,
                             const VertexInputState* vin, bool depth_clamp, bool* linked) {
    *linked = false;
    if (!gpl_on()) return VK_NULL_HANDLE;
    const int64_t t0 = steady_now_ns();
    VkPipeline p = compile_graphics_pipeline_for_rp(vs_fn, fs_fn, raster, sig, blend, layout, rp, vin, false,
                                                    depth_clamp, /*cache_only=*/true);
    g_gpl_cache_ns.fetch_add(static_cast<uint64_t>(steady_now_ns() - t0), std::memory_order_relaxed);
    if (p != VK_NULL_HANDLE) {
        g_gpl_cache_hits.fetch_add(1, std::memory_order_relaxed);
        return p;
    }
    p = gpl_link(vs_fn, fs_fn, raster, sig, blend, layout, rp, vin, depth_clamp);
    if (p != VK_NULL_HANDLE) {
        *linked = true;
        // Recorded now: the full compile below records it too, but may be cancelled with its PSO.
        psolib_record_graphics(vs_fn, fs_fn, raster, sig, blend, vin, depth_clamp && g_vk->depth_clamp_enabled());
    }
    return p;
}

// The full compile of a PSO that got a linked pipeline; published in pso->optimized.
void gpl_queue_full_compile(MlrMTLRenderPipelineState* pso) {
    bg_submit(pso, false, [pso] {
        const int64_t t0 = steady_now_ns();
        const VkPipeline p = compile_graphics_pipeline_for_rp(
            pso->vertex_fn, pso->fragment_fn, pso->rasterization_enabled, pso->sig, pso->blend, pso->pipeline_layout,
            pso->render_pass, pso->vertex_input, false, false, false, /*no_stub_retry=*/true);
        g_gpl_opt_ns.fetch_add(static_cast<uint64_t>(steady_now_ns() - t0), std::memory_order_relaxed);
        if (p == VK_NULL_HANDLE) return;  // the linked pipeline stays
        pso->optimized.store(p, std::memory_order_release);
        g_gpl_optimized.fetch_add(1, std::memory_order_relaxed);
    });
}

// A pass-format / depth-clamp variant that got a linked pipeline: it keeps it for this run, and the full compile only
// fills the pipeline cache for the next one. The job holds its functions.
void gpl_queue_cache_fill(MlrMTLFunction* vs_fn, MlrMTLFunction* fs_fn, bool raster, const RtSignature& sig,
                          const BlendStates& blend, VkPipelineLayout layout, VkRenderPass rp,
                          const VertexInputState* vin, bool depth_clamp) {
    struct Args {
        MlrMTLFunction* vs = nullptr;
        MlrMTLFunction* fs = nullptr;
        ~Args() {
            hold_function(vs, nullptr);
            hold_function(fs, nullptr);
        }
    };
    auto a = std::make_shared<Args>();
    hold_function(a->vs, vs_fn);
    hold_function(a->fs, fs_fn);
    bg_submit(nullptr, false, [a, raster, sig, blend, layout, rp, vin, depth_clamp] {
        const VkPipeline p = compile_graphics_pipeline_for_rp(a->vs, a->fs, raster, sig, blend, layout, rp, vin, false,
                                                              depth_clamp, false, /*no_stub_retry=*/true);
        if (p != VK_NULL_HANDLE) {
            vkDestroyPipeline(g_vk->device(), p, nullptr);  // never bound: only the cache entry is wanted
            g_gpl_variant_fills.fetch_add(1, std::memory_order_relaxed);
        }
    });
}

// "Pipeline libraries" line of the perf log (10 s windows); nothing when the window had no new pipeline.
void log_gpl_window(double secs) {
    struct Snap {
        uint64_t hits, hit_ns, linked, link_ns, made, made_ns, reused, failed, opt, opt_ns, fills;
        uint64_t jh, jl, dh, dl, busy;
    };
    static Snap prev{};
    const Snap cur{g_gpl_cache_hits.load(), g_gpl_cache_ns.load(), g_gpl_linked.load(), g_gpl_link_ns.load(),
                   g_gpl_libs_made.load(), g_gpl_libs_ns.load(), g_gpl_libs_reused.load(), g_gpl_failed.load(),
                   g_gpl_optimized.load(), g_gpl_opt_ns.load(), g_gpl_variant_fills.load(),
                   g_bg_jobs_high.load(), g_bg_jobs_low.load(), g_bg_done_high.load(), g_bg_done_low.load(),
                   g_bg_busy_ns.load()};
    const Snap d{cur.hits - prev.hits, cur.hit_ns - prev.hit_ns, cur.linked - prev.linked, cur.link_ns - prev.link_ns,
                 cur.made - prev.made, cur.made_ns - prev.made_ns, cur.reused - prev.reused, cur.failed - prev.failed,
                 cur.opt - prev.opt, cur.opt_ns - prev.opt_ns, cur.fills - prev.fills, cur.jh - prev.jh,
                 cur.jl - prev.jl, cur.dh - prev.dh, cur.dl - prev.dl, cur.busy - prev.busy};
    prev = cur;
    if (d.hits + d.linked + d.made + d.opt + d.jh + d.jl + d.dh + d.dl == 0) return;
    auto ms = [](uint64_t ns) { return static_cast<double>(ns) * 1e-6; };
    MLR_LOGI(kTag,
             "Pipeline libraries %.1fs: %llu PSOs from the cache (%.0f ms), %llu linked (%.0f ms) from %llu new parts "
             "(%.0f ms; %llu parts reused), %llu failed -> full | background: %llu full compiles published (%.0f ms), "
             "%llu variant cache fills, compute queued %llu done %llu, full queued %llu done %llu, busy %.0f ms, "
             "queued now %zu",
             secs, static_cast<unsigned long long>(d.hits), ms(d.hit_ns), static_cast<unsigned long long>(d.linked),
             ms(d.link_ns), static_cast<unsigned long long>(d.made), ms(d.made_ns),
             static_cast<unsigned long long>(d.reused), static_cast<unsigned long long>(d.failed),
             static_cast<unsigned long long>(d.opt), ms(d.opt_ns), static_cast<unsigned long long>(d.fills),
             static_cast<unsigned long long>(d.jh), static_cast<unsigned long long>(d.dh),
             static_cast<unsigned long long>(d.jl), static_cast<unsigned long long>(d.dl), ms(d.busy), bg_queued());
}
