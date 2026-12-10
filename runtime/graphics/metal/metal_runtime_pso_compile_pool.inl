// Render PSO compile pool (2026-12-04): newRenderPipelineStateWithDescriptor returns at once and a few threads build
// the PSO's VkPipeline. Included by metal_runtime_pso_library.inl before dev_new_render_pso.
//
// Why: the game asks for render PSOs one at a time from one loader thread and waits for each, and the driver compiles
// a pipeline in 20-470 ms on a cache miss. On a cold cache (new driver, new cache version) or in a new area that thread
// compiled without a break: log 102856 has 27 windows of 10 s with 9.5-10.7 s of compiling, 12 357 new pipelines and
// 147 s in all, on one core while the GPU waited for little. The game creates PSOs ahead of their first draw, so the
// pool has time to finish most of them, several at once.
//
// Rules:
// - A PSO with a job has pso->compile_job set; pso->pipeline is valid only once it is null again. Every reader of the
//   main pipeline goes through render_pso_main_pipeline(), which waits for the job, or, when no pool thread has taken
//   it yet, takes it and compiles on the calling thread (a draw never waits behind other queued PSOs).
// - Pass-format variants (resolve_pso_variant) are built from the PSO's functions and formats only: they need no job.
// - render_pso_dtor calls render_pso_cancel_compile() first: a queued job is dropped, a running one is waited for.
// - shutdown_flush() drops the queued jobs and waits for the running ones before the Vulkan device can go away.
// Off by default since 0.1.269; the marker file machlator_async_pso_compile turns it on (MetalDebugOptions::async_render_pso).

//
// "Do not wait for pipeline compiles" (2026-12-08, set_render_pipelines_no_wait; launcher switch, off by default): the
// pool is on, and a draw in a recurring scene pass whose pipeline is still being compiled is skipped instead of
// waiting (render_pso_pipeline_nowait, resolve_pso_pipeline). The object appears a few frames later; the frame does
// not stop for the 150-1300 ms a first compile takes (log 183607, Lies of P, cold caches: 80 such compiles, 42 s).
// Everything else waits as before: full-screen and one-time passes, passes without depth, the swapchain pass, a
// pipeline that has been compiling for more than kGfxMaxSkipNs.

struct PsoCompileJob {
    MlrMTLRenderPipelineState* pso = nullptr;
    int state = 0;  // 0 queued, 1 compiling; guarded by g_pso_pool_mtx
    int64_t queued_ns = 0;
};

std::atomic<bool> g_gfx_no_wait{false};
inline bool gfx_no_wait() { return g_gfx_no_wait.load(std::memory_order_relaxed); }
constexpr int64_t kGfxMaxSkipNs = 3'000'000'000;
std::atomic<uint64_t> g_gfx_skipped_draws{0}, g_gfx_nowait_overdue{0};
// Set by render_pso_pipeline_nowait when it answered "still compiling" (read by enc_bind_pso_pipeline right after).
thread_local bool t_gfx_pso_pending = false;
// How a pool thread builds a PSO's main pipeline; set by metal_runtime_pso_library.inl to the same steps
// dev_new_render_pso takes without the pool (cache, else linked from libraries, else the full compile). Null = the
// full compile.
VkPipeline (*g_pso_job_compile)(MlrMTLRenderPipelineState*) = nullptr;

// Whether a render pass with this attachment hash recurs: it has been begun in at least three different frames, each
// at most three frames after the one before. Called at every pass begin while gfx_no_wait is on (one short lock).
bool note_recurring_pass(uint64_t att_hash) {
    struct Seen {
        uint64_t last = 0;
        uint32_t frames = 0;
    };
    static std::mutex s_mtx;
    static std::unordered_map<uint64_t, Seen> s_seen;
    const uint64_t frame = g_present_count.load(std::memory_order_relaxed);
    std::lock_guard lock(s_mtx);
    if (s_seen.size() > 8192) s_seen.clear();  // attachments of passes long gone
    Seen& s = s_seen[att_hash];
    if (s.frames == 0 || frame - s.last > 3) {  // new, or back after a pause: counted anew
        s.last = frame;
        s.frames = 1;
        return false;
    }
    if (frame != s.last) {
        s.last = frame;
        if (s.frames < 1000) ++s.frames;
    }
    return s.frames >= 3;
}

namespace {
std::mutex g_pso_pool_mtx;
std::condition_variable g_pso_pool_work_cv;  // a job was queued, or the pool stops
std::condition_variable g_pso_pool_done_cv;  // a job finished (its PSO's compile_job is null again)
std::deque<PsoCompileJob*> g_pso_pool_queue MLR_GUARDED_BY(g_pso_pool_mtx);
bool g_pso_pool_started MLR_GUARDED_BY(g_pso_pool_mtx) = false;
bool g_pso_pool_stopped MLR_GUARDED_BY(g_pso_pool_mtx) = false;
uint32_t g_pso_pool_running MLR_GUARDED_BY(g_pso_pool_mtx) = 0;  // jobs in state 1 (pool or caller thread)
uint32_t g_pso_pool_threads = 0;
// For the "PSO compile pool" log line (perf log, every 10 s) and the shutdown line.
std::atomic<uint64_t> g_pso_pool_jobs{0};         // queued in all
std::atomic<uint64_t> g_pso_pool_by_pool{0};      // compiled by a pool thread
std::atomic<uint64_t> g_pso_pool_by_caller{0};    // taken from the queue by a draw that needed it (or the dtor)
std::atomic<uint64_t> g_pso_pool_waits{0};        // draws that waited for a pool thread already compiling it
std::atomic<uint64_t> g_pso_pool_wait_ns{0};      // their waiting time
std::atomic<uint64_t> g_pso_pool_max_queue{0};
std::atomic<uint64_t> g_pso_pool_queue_ns{0};     // queued -> compile start, summed over pool-compiled jobs

// Compiles the job's PSO on this thread and publishes the result. The job is in state 1 and no longer queued.
void pso_job_run(PsoCompileJob* job) {
    MlrMTLRenderPipelineState* pso = job->pso;
    const VkPipeline pipe = g_pso_job_compile
                                ? g_pso_job_compile(pso)
                                : compile_graphics_pipeline_for_rp(pso->vertex_fn, pso->fragment_fn,
                                                                   pso->rasterization_enabled, pso->sig, pso->blend,
                                                                   pso->pipeline_layout, pso->render_pass,
                                                                   pso->vertex_input);
    {
        std::lock_guard lock(g_pso_pool_mtx);
        pso->pipeline = pipe;
        pso->compile_job.store(nullptr, std::memory_order_release);
        delete job;
        --g_pso_pool_running;
    }
    g_pso_pool_done_cv.notify_all();
}

void pso_pool_worker(uint32_t index) {
    char name[16];
    std::snprintf(name, sizeof(name), "mlr-pso-%u", index);
    pthread_setname_np(pthread_self(), name);
    // Middle cores, normal priority: a draw may be waiting for this compile.
    darwin::apply_compile_thread_policy(name, 0);
    for (;;) {
        PsoCompileJob* job = nullptr;
        {
            UniqueLock lock(g_pso_pool_mtx);
            g_pso_pool_work_cv.wait(lock.std_lock(), []() MLR_NO_THREAD_SAFETY_ANALYSIS { return g_pso_pool_stopped || !g_pso_pool_queue.empty(); });
            if (g_pso_pool_stopped) return;
            job = g_pso_pool_queue.front();
            g_pso_pool_queue.pop_front(); g_hud_q_pool.store(static_cast<uint32_t>(g_pso_pool_queue.size()), std::memory_order_relaxed);
            job->state = 1;
            ++g_pso_pool_running;
        }
        g_pso_pool_queue_ns.fetch_add(static_cast<uint64_t>(std::max<int64_t>(0, steady_now_ns() - job->queued_ns)),
                                      std::memory_order_relaxed);
        g_pso_pool_by_pool.fetch_add(1, std::memory_order_relaxed);
        pso_job_run(job);
    }
}

// Removes `job` from the queue (caller holds the lock and saw state 0).
void pso_queue_erase_locked(PsoCompileJob* job) MLR_REQUIRES(g_pso_pool_mtx) {
    auto it = std::find(g_pso_pool_queue.begin(), g_pso_pool_queue.end(), job);
    if (it != g_pso_pool_queue.end()) g_pso_pool_queue.erase(it);
    g_hud_q_pool.store(static_cast<uint32_t>(g_pso_pool_queue.size()), std::memory_order_relaxed);
}
}  // namespace

// Queues the compile of `pso`'s main pipeline; false = the pool is off or stopped (the caller compiles itself).
bool pso_pool_submit(MlrMTLRenderPipelineState* pso) {
    if (!g_debug_opts.async_render_pso && !gfx_no_wait()) return false;
    if (t_psolib_warmup) return false;  // the start-up warm-up compiles on its own threads
    auto* job = new PsoCompileJob{pso, 0, steady_now_ns()};
    size_t depth = 0;
    {
        std::lock_guard lock(g_pso_pool_mtx);
        if (g_pso_pool_stopped) {
            delete job;
            return false;
        }
        if (!g_pso_pool_started) {
            g_pso_pool_started = true;
            // The cores the process may use, two left for the game's render thread and the rest of the app; at most
            // 4: more parallel compiles add heat for little (the game queues PSOs faster than 4 threads only at a
            // cold start, which the PSO warm-up covers on later runs).
            const unsigned hc = static_cast<unsigned>(device::usable_cpu_count());
            g_pso_pool_threads = std::clamp<unsigned>(hc > 2 ? hc - 2 : 1, 2u, 4u);
            for (uint32_t i = 0; i < g_pso_pool_threads; ++i) std::thread(pso_pool_worker, i).detach();
            MLR_LOGI(kTag, "PSO compile pool: %u threads (render PSOs compile in the background; the first draw with "
                     "one waits for it; experiment, marker machlator_async_pso_compile)", g_pso_pool_threads);
        }
        pso->compile_job.store(job, std::memory_order_release);
        g_pso_pool_queue.push_back(job); g_hud_q_pool.store(static_cast<uint32_t>(g_pso_pool_queue.size()), std::memory_order_relaxed);
        depth = g_pso_pool_queue.size();
    }
    g_pso_pool_jobs.fetch_add(1, std::memory_order_relaxed);
    uint64_t m = g_pso_pool_max_queue.load(std::memory_order_relaxed);
    while (depth > m && !g_pso_pool_max_queue.compare_exchange_weak(m, depth, std::memory_order_relaxed)) {
    }
    g_pso_pool_work_cv.notify_one();
    return true;
}

// The PSO's main pipeline, compiled: waits for a pool thread that is compiling it, or compiles it here when it is
// still queued. Free when there is no job (one acquire load).
VkPipeline render_pso_main_pipeline(MlrMTLRenderPipelineState* pso) {
    if (!pso) return VK_NULL_HANDLE;
    // The full compile that replaced a pipeline linked from libraries (metal_runtime_pso_gpl.inl).
    if (const VkPipeline opt = pso->optimized.load(std::memory_order_acquire)) return opt;
    PsoCompileJob* job = pso->compile_job.load(std::memory_order_acquire);
    if (!job) return pso->pipeline;
    {
        UniqueLock lock(g_pso_pool_mtx);
        job = pso->compile_job.load(std::memory_order_acquire);
        if (!job) return pso->pipeline;
        if (job->state == 0) {
            pso_queue_erase_locked(job);
            job->state = 1;
            ++g_pso_pool_running;
        } else {
            const int64_t t0 = steady_now_ns();
            g_pso_pool_done_cv.wait(lock.std_lock(), [pso] { return pso->compile_job.load(std::memory_order_acquire) == nullptr; });
            g_pso_pool_waits.fetch_add(1, std::memory_order_relaxed);
            g_pso_pool_wait_ns.fetch_add(static_cast<uint64_t>(steady_now_ns() - t0), std::memory_order_relaxed);
            return pso->pipeline;
        }
    }
    g_pso_pool_by_caller.fetch_add(1, std::memory_order_relaxed);
    pso_job_run(job);
    return pso->pipeline;
}

// The no-wait form (gfx_no_wait): the PSO's main pipeline when it is compiled; VK_NULL_HANDLE with t_gfx_pso_pending
// set while its job is queued or being compiled. A job older than kGfxMaxSkipNs is waited for (or taken over) like
// render_pso_main_pipeline does, so nothing stays invisible because the pool is far behind.
VkPipeline render_pso_pipeline_nowait(MlrMTLRenderPipelineState* pso) {
    t_gfx_pso_pending = false;
    if (!pso) return VK_NULL_HANDLE;
    if (const VkPipeline opt = pso->optimized.load(std::memory_order_acquire)) return opt;
    if (!pso->compile_job.load(std::memory_order_acquire)) return pso->pipeline;
    {
        std::lock_guard lock(g_pso_pool_mtx);
        PsoCompileJob* job = pso->compile_job.load(std::memory_order_acquire);
        if (!job) return pso->pipeline;
        if (steady_now_ns() - job->queued_ns < kGfxMaxSkipNs) {
            t_gfx_pso_pending = true;
            return VK_NULL_HANDLE;
        }
    }
    const uint64_t n = g_gfx_nowait_overdue.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((n & (n - 1)) == 0) {
        MLR_LOGW(kTag, "Render pipeline not ready after %.1f s in the background: the draw waits for it (%llu so far; "
                 "vs=%s fs=%s)", static_cast<double>(kGfxMaxSkipNs) * 1e-9, static_cast<unsigned long long>(n),
                 fn_name_or(pso->vertex_fn, "none"), fn_name_or(pso->fragment_fn, "none"));
    }
    return render_pso_main_pipeline(pso);
}

// render_pso_dtor: the PSO goes away; no job may touch it afterwards.
void render_pso_cancel_compile(MlrMTLRenderPipelineState* pso) {
    if (!pso->compile_job.load(std::memory_order_acquire)) return;
    UniqueLock lock(g_pso_pool_mtx);
    PsoCompileJob* job = pso->compile_job.load(std::memory_order_acquire);
    if (!job) return;
    if (job->state == 0) {
        pso_queue_erase_locked(job);
        pso->compile_job.store(nullptr, std::memory_order_release);
        delete job;
        return;
    }
    g_pso_pool_done_cv.wait(lock.std_lock(), [pso] { return pso->compile_job.load(std::memory_order_acquire) == nullptr; });
}

// shutdown_flush: no new jobs; queued ones are dropped (their PSOs keep a null pipeline, as a failed compile), running
// ones are waited for, so no pool thread is inside the driver when the device goes away.
void pso_pool_stop() {
    UniqueLock lock(g_pso_pool_mtx);
    if (g_pso_pool_stopped) return;
    g_pso_pool_stopped = true;
    const size_t dropped = g_pso_pool_queue.size();
    for (PsoCompileJob* job : g_pso_pool_queue) {
        job->pso->compile_job.store(nullptr, std::memory_order_release);
        delete job;
    }
    g_pso_pool_queue.clear(); g_hud_q_pool.store(static_cast<uint32_t>(g_pso_pool_queue.size()), std::memory_order_relaxed);
    g_pso_pool_work_cv.notify_all();
    g_pso_pool_done_cv.notify_all();
    // Jobs in state 1 still hold their PSO's compile_job; they finish on their own thread. Wait at most 5 s: the Vulkan
    // context is never destroyed (game_runner keeps it until the process ends), and the launcher kills the process 6 s
    // after nativeShutdown, so a longer wait would only lose the pipeline cache save below.
    g_pso_pool_done_cv.wait_for(lock.std_lock(), std::chrono::seconds(5), []() MLR_NO_THREAD_SAFETY_ANALYSIS { return g_pso_pool_running == 0; });
    if (g_pso_pool_started) {
        MLR_LOGI(kTag, "PSO compile pool stopped: %llu jobs, %llu compiled by the pool, %llu by the draw that needed "
                 "them, %llu draws waited (%.0f ms in all), %zu queued jobs dropped",
                 static_cast<unsigned long long>(g_pso_pool_jobs.load()),
                 static_cast<unsigned long long>(g_pso_pool_by_pool.load()),
                 static_cast<unsigned long long>(g_pso_pool_by_caller.load()),
                 static_cast<unsigned long long>(g_pso_pool_waits.load()),
                 static_cast<double>(g_pso_pool_wait_ns.load()) * 1e-6, dropped);
    }
}
