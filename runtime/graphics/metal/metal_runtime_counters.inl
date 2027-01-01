// metal_runtime.cpp, part: the GPU's timestamps for the program (MTLCounterSampleBuffer, the counter set "timestamp").
// Included by metal_runtime.cpp inside its anonymous namespace, before metal_runtime_rec_render_encoder.inl.
//
// Off unless the program's start hook asks (offer_gpu_counters): a program that finds no counter set does without, and one
// that finds one would end its render passes for every time it takes. Resident Evil 2 (the Windows game recompiled, with a
// Direct3D 12 of its own over Metal) makes its query heaps of such buffers as it starts and ends itself when it gets none.
//
// A sample is asked for in a pass descriptor, at the start or the end of an encoder (what -supportsCounterSampling: says yes
// to): a query is written there, between the passes. Once the GPU is done with the command buffer, and before the program
// hears of it, the query becomes a time of the runtime's clock (GpuTicks), the one -sampleTimestamps:gpuTimestamp: and
// GPUStartTime are in, and the values a blit encoder was to resolve are written into the program's buffer, by the CPU. So a
// copy of that buffer made by the GPU later in the same command buffer has the old contents.

void flush_compute_writes_locked(MlrMTLCommandBuffer* cb) MLR_REQUIRES_SHARED(g_vk_cmd_mtx);  // metal_runtime_rec_draw_dispatch.inl

namespace counters {

constexpr uint32_t kAttachments = 4;     // of a pass descriptor
constexpr uint64_t kMostSamples = 4096;  // 32 KiB of them, as on a Mac
// Start and end: of the encoder, or of its vertices (start) and fragments (end).
enum : uint32_t { kStart, kVertexEnd, kFragmentStart, kEnd, kPlaces };

std::atomic<bool> g_on{false};
std::mutex g_mtx;  // g_notes and what ticks() knows; a leaf

GpuTicks& ticks() {
    static GpuTicks s_ticks = [] {
        if (!g_vk) return GpuTicks(0.0, 0);
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(g_vk->physical_device(), &props);
        uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g_vk->physical_device(), &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(g_vk->physical_device(), &n, families.data());
        const uint32_t family = g_vk->graphics_queue_family();
        const uint32_t bits = family < n ? families[family].timestampValidBits : 0;
        MLR_LOGI(kTag, "GPU counters: this program is offered the GPU's timestamps (a tick is %.2f ns, %u bits)",
                 static_cast<double>(props.limits.timestampPeriod), bits);
        return GpuTicks(static_cast<double>(props.limits.timestampPeriod), bits);
    }();
    return s_ticks;
}
bool offered() { return g_on.load(std::memory_order_acquire) && ticks().valid(); }

// MTLCounterSampleBuffer
struct SampleBuffer : objc::ObjcObject {
    VkQueryPool pool = VK_NULL_HANDLE;
    std::vector<std::atomic<uint64_t>> values;  // nanoseconds; 0: not sampled yet
    explicit SampleBuffer(uint64_t count) : values(count) {}
    ~SampleBuffer() {
        if (pool != VK_NULL_HANDLE) vkDestroyQueryPool(g_vk->device(), pool, nullptr);
    }
};
// MTL{Blit,Compute,Render}PassSampleBufferAttachmentDescriptor and their array
struct Attachment : objc::ObjcObject {
    SampleBuffer* buffer = nullptr;
    uint64_t at[kPlaces] = {~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}};  // MTLCounterDontSample
    void set(SampleBuffer* b) {
        if (b) objc::retain_object(b);
        if (SampleBuffer* const was = std::exchange(buffer, b)) objc::release_object(was);
    }
    ~Attachment() { set(nullptr); }
};
struct Attachments : objc::ObjcObject {
    Attachment* slot[kAttachments]{};
    ~Attachments() {
        for (Attachment* a : slot) {
            if (a) objc::release_object(a);
        }
    }
};
struct BlitPassDesc : objc::ObjcObject {  // it has nothing but the samples
    objc::ObjcObject* samples = nullptr;
    ~BlitPassDesc() {
        if (samples) objc::release_object(samples);
    }
};
objc::ObjcClass *g_cls_buffer = nullptr, *g_cls_attachment = nullptr, *g_cls_attachments = nullptr;

// The array a pass descriptor keeps in `held` and releases with itself.
void* attachments_of(objc::ObjcObject*& held) {
    if (!held && offered()) held = objc::make_object<Attachments>(g_cls_attachments);
    return held;
}

// What is to be done once the GPU is done with a command buffer, in the order it was encoded: a query becomes a value, or
// (with `to`) values go into the program's buffer. Keeps both objects.
struct Note {
    const MlrMTLCommandBuffer* cb;  // null once it has its number
    uint64_t seq;
    SampleBuffer* from;
    uint32_t first, count;
    MlrMTLBuffer* to;
    uint64_t at;
};
std::vector<Note> g_notes;
std::atomic<uint32_t> g_notes_count{0};

void add(const Note& n) {
    objc::retain_object(n.from);
    if (n.to) objc::retain_object(n.to);
    const std::lock_guard lock(g_mtx);
    g_notes.push_back(n);
    g_notes_count.fetch_add(1, std::memory_order_release);
}
void let_go(const std::vector<Note>& notes) {
    for (const Note& n : notes) {
        objc::release_object(n.from);
        if (n.to) objc::release_object(n.to);
    }
}
template <typename F>
std::vector<Note> take(F&& wanted) {
    std::vector<Note> taken;
    const std::lock_guard lock(g_mtx);
    std::erase_if(g_notes, [&](const Note& n) {
        if (!wanted(n)) return false;
        taken.push_back(n);
        return true;
    });
    g_notes_count.fetch_sub(static_cast<uint32_t>(taken.size()), std::memory_order_release);
    return taken;
}

void sample(MlrMTLCommandBuffer* cb, SampleBuffer* b, uint64_t index) {
    if (!cb || !b || index >= b->values.size()) return;  // MTLCounterDontSample too
    const auto i = static_cast<uint32_t>(index);
    {
        RecGuard rg(cb);
        if (cb->committed || cb->cmd == VK_NULL_HANDLE) return;
        flush_compute_writes_locked(cb);
        const VkCommandBuffer cmd = cb->cmd;  // ends a render pass left open
        vkCmdResetQueryPool(cmd, b->pool, i, 1);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, b->pool, i);
    }
    add({cb, 0, b, i, 1, nullptr, 0});
}

// The samples at an encoder's end, from its descriptor; the encoder has them until then (null: none).
struct Ends {
    std::vector<std::pair<SampleBuffer*, uint64_t>> at;
    ~Ends() {
        for (const auto& [buffer, index] : at) objc::release_object(buffer);
    }
};
Ends* encoder_begins(MlrMTLCommandBuffer* cb, objc::ObjcObject* attachments) {
    if (!cb || !attachments) return nullptr;
    Ends* ends = nullptr;
    for (const Attachment* a : static_cast<Attachments*>(attachments)->slot) {
        if (!a || !a->buffer) continue;
        sample(cb, a->buffer, a->at[kStart]);
        sample(cb, a->buffer, a->at[kFragmentStart]);
        for (const uint32_t place : {kVertexEnd, kEnd}) {
            if (a->at[place] >= a->buffer->values.size()) continue;
            if (!ends) ends = new Ends;
            objc::retain_object(a->buffer);
            ends->at.emplace_back(a->buffer, a->at[place]);
        }
    }
    return ends;
}
void encoder_ends(MlrMTLCommandBuffer* cb, Ends*& held) {
    const std::unique_ptr<Ends> ends(std::exchange(held, nullptr));
    if (!ends) return;
    for (const auto& [buffer, index] : ends->at) sample(cb, buffer, index);
}
void encoder_gone(Ends*& held) { delete std::exchange(held, nullptr); }  // without endEncoding

// -[MTLBlitCommandEncoder resolveCounters:inRange:destinationBuffer:destinationOffset:]
void resolve(MlrMTLCommandBuffer* cb, SampleBuffer* from, NSRange range, MlrMTLBuffer* to, uint64_t at) {
    if (!cb || !from || !to || range.length == 0) return;
    const uint64_t have = from->values.size(), room = to->vk_buf.size;
    if (range.location >= have || range.length > have - range.location || at > room ||
        range.length * sizeof(uint64_t) > room - at || !to->vk_buf.mapped) {
        if (log_first_time("counters not resolved")) {
            MLR_LOGW(kTag, "resolveCounters: %llu of %llu samples from %llu on, to %llu in a buffer of %llu bytes%s: left out",
                     static_cast<unsigned long long>(range.length), static_cast<unsigned long long>(have),
                     static_cast<unsigned long long>(range.location), static_cast<unsigned long long>(at),
                     static_cast<unsigned long long>(room), to->vk_buf.mapped ? "" : " out of the CPU's reach");
        }
        return;
    }
    add({cb, 0, from, static_cast<uint32_t>(range.location), static_cast<uint32_t>(range.length), to, at});
    mirrors::gpu_writes(cb, to->vk_buf.buffer, at, range.length * sizeof(uint64_t));  // on_done() here comes before the mirrors'
}

// `cb` has its submission number.
void on_commit(const MlrMTLCommandBuffer* cb, uint64_t seq) {
    if (g_notes_count.load(std::memory_order_acquire) == 0) return;
    const std::lock_guard lock(g_mtx);
    for (Note& n : g_notes) {
        if (n.cb != cb) continue;
        n.cb = nullptr;
        n.seq = seq;
    }
}
// `cb` goes without a commit.
void dropped(const MlrMTLCommandBuffer* cb) {
    if (g_notes_count.load(std::memory_order_acquire) == 0) return;
    let_go(take([cb](const Note& n) { return n.cb == cb; }));
}
// The GPU is done with everything up to submission `seq`, as the completion thread saw at `done_ns`; the program does not
// know yet.
void on_done(uint64_t seq, int64_t done_ns) {
    if (g_notes_count.load(std::memory_order_acquire) == 0) return;
    std::vector<Note> notes = take([seq](const Note& n) { return !n.cb && n.seq <= seq; });
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.seq < b.seq; });
    std::vector<uint64_t> read(notes.size(), 0);
    {
        const std::lock_guard lock(g_mtx);
        for (size_t i = 0; i < notes.size(); ++i) {
            const Note& n = notes[i];
            uint64_t got[2]{};  // the ticks, and whether they are there: not after the device was lost
            if (n.to || vkGetQueryPoolResults(g_vk->device(), n.from->pool, n.first, 1, sizeof(got), got, sizeof(got),
                                              VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) < 0 || got[1] == 0) {
                continue;
            }
            read[i] = got[0];
            ticks().note(got[0], done_ns);
        }
        for (uint64_t& r : read) {
            if (r != 0) r = ticks().at(r);
        }
    }
    for (size_t i = 0; i < notes.size(); ++i) {
        const Note& n = notes[i];
        if (!n.to) {
            // A query the next command buffer has begun to write again before it was read here keeps its last value.
            if (read[i] != 0) n.from->values[n.first].store(read[i], std::memory_order_relaxed);
            continue;
        }
        auto* const out = static_cast<uint8_t*>(n.to->vk_buf.mapped) + n.at;
        for (uint32_t k = 0; k < n.count; ++k) {
            const uint64_t v = n.from->values[n.first + k].load(std::memory_order_relaxed);
            std::memcpy(out + k * sizeof(v), &v, sizeof(v));
        }
    }
    let_go(notes);
}

// -[MTLDevice newCounterSampleBufferWithDescriptor:error:]; null: `why` says what is wrong.
SampleBuffer* new_buffer(bool timestamps, uint64_t count, const char*& why) {
    why = !offered() ? "GPU counters are not available" : !timestamps ? "only the counter set of timestamps is there" : nullptr;
    if (!why && (count == 0 || count > kMostSamples)) why = "a sample buffer has 1 to 4096 samples";
    if (why) return nullptr;
    auto* const b = objc::make_object<SampleBuffer>(g_cls_buffer, count);
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = static_cast<uint32_t>(count);
    if (vkCreateQueryPool(g_vk->device(), &qi, nullptr, &b->pool) == VK_SUCCESS) return b;
    b->pool = VK_NULL_HANDLE;
    objc::release_object(b);
    why = "the driver has no memory for it";
    return nullptr;
}

}  // namespace counters
