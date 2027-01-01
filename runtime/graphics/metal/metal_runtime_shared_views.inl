// Part of metal_runtime_shared_memory.inl (included there, inside namespace sharedmem).
//
// Memory the program maps twice, and buffers over several pieces of memory.
//
// A console game's virtual memory pool is an address range into which it maps pages of ordinary pools, piece by piece, while
// it runs; the program that hosts it does that with vm_remap (copy = FALSE). Linux cannot give a process's anonymous pages
// a second address. GPU memory can have one: the source becomes a region (make_region), and the kernel driver maps a piece
// of that region's memory once more at the second address (metal_runtime_second_view.hpp). The CPU then sees the same bytes at both, and
// a buffer over either address is bound to the same memory.
//
// Such a pool is a patchwork: a buffer over its addresses may cover pieces of several regions, in any order. That one is a
// sparse buffer, each piece of it bound to the region that lies at its address. The same goes for a buffer that lies partly
// over an earlier region, which was a copy before, and for one that lies over whole regions whose own buffers are still in use:
// up to 0.6.82 it got new memory with a copy of theirs, and what the GPU wrote through the older ones afterwards was seen
// neither by the new one nor by the CPU.
//
// Two ways, tried in this order before the first region is made (twice()): the kernel driver's object mapped whole and the
// piece moved, and, where the kernel refuses the move (6.6), allocations that are dma-bufs, whose pieces mmap takes as they
// are. Up to 0.6.79 the trial mapped a second time but moved nothing, said yes on such a kernel, and Resident Evil Requiem's
// pool stayed empty: the graphics driver crashed reading it.
//
// Needs an Adreno with Turnip (KGSL, VK_EXT_map_memory_placed, sparse buffers). Elsewhere vm_remap goes on failing for
// ordinary memory, and such buffers are copies. MACHLATOR_MEMORY_TWICE=0 does the same.

constexpr const char* kKgslDevice = "/dev/kgsl-3d0";
constexpr uintptr_t kNewRegion = 2u << 20;  // a source piece becomes GPU memory together with what is around it, up to this grid

size_t page_size() {
    static const size_t s = static_cast<size_t>(getpagesize());
    return s;
}

int kgsl_fd() {
    static const int s_fd = ::open(kKgslDevice, O_RDWR | O_CLOEXEC);
    return s_fd;
}

// The place in the driver's descriptor of the memory Vulkan has mapped at `addr`, -1 when it is no KGSL object or the kernel
// does not show it (allocate_region). For a graphics driver whose allocations nothing of ours sees.
off_t object_at(uintptr_t addr) {
    std::unique_ptr<FILE, int (*)(FILE*)> f(std::fopen("/proc/self/maps", "re"), &std::fclose);
    if (!f) return -1;
    char line[512];
    off_t at = -1;
    while (std::fgets(line, sizeof(line), f.get())) {
        if (object_of_line(line, addr, kKgslDevice, at)) return at;
    }
    return -1;
}

// Vulkan's own mapping of the region is at `addr` now or was when this was asked first.
bool object_of(Region& r, uintptr_t addr, MemoryObject& out) {
    if (r.file >= 0) {
        out = {r.file, r.object, static_cast<size_t>(r.object_size), true};
        return true;
    }
    if (r.object < 0 && r.mapped) r.object = object_at(addr);
    out = {kgsl_fd(), r.object, static_cast<size_t>(r.object_size ? r.object_size : r.size)};
    return r.object >= 0;
}

uint32_t shared_memory_type() {
    return g_vk->find_memory_type(UINT32_MAX, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                  VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
}

// Tried once, on memory of our own, with the same steps as the program's later: Vulkan's mapping at an address of ours, a piece
// from the middle at a second one, each side reading what the other wrote, also after a page was write-protected, and the
// piece put together again at its own address. Null: it holds. Otherwise why not, in `text`.
const char* try_second_view(Twice way, char* text, size_t room) {
    const size_t page = page_size(), size = 16 * page, from = 5 * page, len = 4 * page;
    const auto say = [&](const char* what) {
        std::snprintf(text, room, "%s (errno %d, %s)", what, errno, std::strerror(errno));
        return text;
    };
    if (way == Twice::kObject && kgsl_fd() < 0) return say("/dev/kgsl-3d0 cannot be opened");
    Region r;
    r.size = size;
    r.mem_type = shared_memory_type();
    if (r.mem_type == UINT32_MAX || !allocate_region(r, way)) return "no cached memory both can see";
    if (r.object < 0) {
        g_vk->free_block(r.mem, size, false);
        return way == Twice::kFile ? "no dma-buf memory" : "the kernel's number of the graphics driver's memory is not known";
    }
    // [the region | a page | the second place, a page free on both sides]
    const size_t all = size + page + len + 2 * page;
    void* const room_for = ::mmap(nullptr, all, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (room_for == MAP_FAILED) {
        g_vk->free_block(r.mem, size, false);
        return say("no address space");
    }
    auto* const own = static_cast<uint8_t*>(room_for);
    uint8_t* const second = own + size + 2 * page;
    const char* why = nullptr;
    r.mapped = g_vk->map_block_at(r.mem, size, own);
    MemoryObject o;
    if (!r.mapped) {
        why = "the graphics driver's memory cannot be mapped at an address of ours";
    } else if (!object_of(r, reinterpret_cast<uintptr_t>(own), o)) {
        why = "the kernel's number of the graphics driver's memory is not known";
    } else if (map_piece(o, from, len, second, page) != second) {
        why = say("the kernel refuses a piece of it at a second address");
    } else {
        auto* const a = reinterpret_cast<volatile uint32_t*>(own + from);
        auto* const b = reinterpret_cast<volatile uint32_t*>(second);
        const size_t words = page / sizeof(uint32_t);
        const auto same = [&](uint32_t salt) {
            for (size_t i = 0; i < 4; ++i) a[i * words] = salt + static_cast<uint32_t>(i);
            for (size_t i = 0; i < 4; ++i) {
                if (b[i * words] != salt + i) return false;
                b[i * words + 1] = ~salt - static_cast<uint32_t>(i);
                if (a[i * words + 1] != ~salt - i) return false;
            }
            return true;
        };
        const auto at = reinterpret_cast<uintptr_t>(own) + from;
        bool ok = same(0x4d4c5231u);
        for (uint8_t* p : {second + page, own + from + 2 * page}) {
            ok = ok && ::mprotect(p, page, PROT_READ) == 0 && ::mprotect(p, page, PROT_READ | PROT_WRITE) == 0;
        }
        ok = ok && same(0x7a11c0deu);
        if (!ok) {
            why = "a second mapping of it shows other bytes";
        } else if (OnePiece whole(o, from, len, page); !whole.move_to({{at, at + len, PROT_READ | PROT_WRITE}})) {
            why = say("the kernel refuses a piece of it in place of the first mapping");
        } else if (!same(0x1b2c3d4eu)) {
            why = "a mapping put together again shows other bytes";
        }
    }
    if (r.mapped) g_vk->unmap_block_at(r.mem, size);
    ::munmap(room_for, all);
    g_vk->free_block(r.mem, size, false);
    return why;
}

const char* g_twice_why = nullptr;  // why there is no second address; g_mtx held
Twice twice() {
    static bool s_tried = false;
    static Twice s_way = Twice::kNo;
    if (s_tried) return s_way;
    s_tried = true;
    if (!g_vk->sparse_pieces()) {
        g_twice_why = "switched off, or the graphics driver has no sparse buffers";
        return s_way;
    }
    static char s_object[200], s_file[200], s_both[440];
    const char* const no_object = try_second_view(Twice::kObject, s_object, sizeof(s_object));
    if (!no_object) {
        s_way = Twice::kObject;
        MLR_LOGI(kTag, "Shared memory: GPU memory can be at two addresses of the program (tried)");
        return s_way;
    }
    const char* const no_file = try_second_view(Twice::kFile, s_file, sizeof(s_file));
    if (!no_file) {
        s_way = Twice::kFile;
        MLR_LOGI(kTag, "Shared memory: GPU memory can be at two addresses of the program (tried), as dma-bufs. The graphics "
                 "driver's ordinary memory: %s", no_object);
        return s_way;
    }
    std::snprintf(s_both, sizeof(s_both), "ordinary memory: %s; dma-bufs: %s", no_object, no_file);
    g_twice_why = s_both;
    return s_way;
}
bool second_views_work(const char*& why) {  // g_mtx held
    const bool ok = twice() != Twice::kNo;
    static bool s_told = false;
    if (!ok && !s_told) {
        s_told = true;
        MLR_LOGW(kTag, "Shared memory: the program's memory cannot be at two addresses here: %s", g_twice_why);
    }
    why = g_twice_why;
    return ok;
}

// Every part of [lo, hi) that is no region yet becomes one; `grid`: together with what is free around it, up to that grid.
// g_mtx held.
bool cover(uintptr_t lo, uintptr_t hi, uintptr_t grid, uint32_t mem_type, const char*& why) {
    for (const Table::Entry& gap : g_table.pieces(lo, hi)) {
        if (gap.region) continue;
        if (grid != 0) {
            uintptr_t a = gap.start & ~(grid - 1), b = (gap.end + grid - 1) & ~(grid - 1);
            for (const Table::Entry& e : g_table.touching(a, b)) {
                if (e.end <= gap.start) a = std::max(a, e.end);
                if (e.start >= gap.end) b = std::min(b, e.start);
            }
            const char* no = nullptr;
            if ((a != gap.start || b != gap.end) && make_region(a, b, mem_type, {}, no, true)) continue;
        }
        if (!make_region(gap.start, gap.end, mem_type, {}, why, true)) return false;
    }
    return true;
}

void drop_range(uintptr_t lo, uintptr_t hi);

// [lo, hi) at `to` as well, in place of what lies there. g_mtx held.
bool map_twice(uintptr_t lo, uintptr_t hi, uintptr_t to, const char*& why) {
    const size_t page = page_size(), len = hi - lo;
    if (lo % page != 0 || len % page != 0 || to % page != 0 || len == 0) {
        why = "not on whole pages";
        return false;
    }
    if (lo < to + len && to < hi) {
        why = "the two places overlap";
        return false;
    }
    const uint32_t type = shared_memory_type();
    if (type == UINT32_MAX) {
        why = "no cached memory both can see";
        return false;
    }
    if (!cover(lo, hi, kNewRegion, type, why)) return false;
    const std::vector<Table::Entry> pieces = g_table.pieces(lo, hi);
    std::vector<MemoryObject> objects;
    for (const Table::Entry& p : pieces) {
        // A region whose own mapping is gone was asked for its object before it went (drop_view).
        const uintptr_t own = p.view ? 0 : p.start - p.offset;
        MemoryObject o;
        if (p.view && p.region->object < 0) {
            why = "the driver's object is not known";
            return false;
        }
        if (!object_of(*p.region, own, o)) {
            why = "its GPU memory is no object of the kernel driver";
            return false;
        }
        objects.push_back(o);
    }
    drop_range(to, to + len);
    for (size_t i = 0; i < pieces.size(); ++i) {
        const Table::Entry& p = pieces[i];
        const uintptr_t at = to + (p.start - lo);
        const size_t n = p.end - p.start;
        if (map_piece(objects[i], static_cast<size_t>(p.offset), n, reinterpret_cast<void*>(at), page) == MAP_FAILED) {
            static char s_why[160];
            const int e = errno;
            std::snprintf(s_why, sizeof(s_why), "%s (errno %d, %s; %zu KiB at +0x%llx of %zu KiB)",
                          e == ENOMEM ? "too many mappings or no address space" : "the kernel refuses the mapping", e,
                          std::strerror(e), n >> 10, static_cast<unsigned long long>(p.offset), objects[i].size >> 10);
            why = s_why;
            return false;
        }
        g_table.add_view(at, at + n, p.region, p.offset);
    }
    return true;
}

// Of drop_range: [lo, hi) of an entry goes, and the entry is a view or its region lies elsewhere too. The program itself
// unmaps or replaces a view's pages; of a region's own mapping (Vulkan's, which goes as a whole) what is outside of the
// range becomes a view. false: the region is only here, the ordinary way. g_mtx held.
bool drop_view(const Table::Entry& e, uintptr_t lo, uintptr_t hi) {
    Region& r = *e.region;
    if (e.view) {
        g_table.cut(e.start, lo, hi);
        free_if_unused(e.region);
        return true;
    }
    if (r.views == 1) return false;
    const size_t page = page_size();
    MemoryObject o;
    const bool known = object_of(r, e.start, o);
    struct Rest {
        uintptr_t lo, hi;
        void* at;
    };
    std::vector<Rest> rest;
    if (e.start < lo) rest.push_back({e.start, lo, MAP_FAILED});
    if (hi < e.end) rest.push_back({hi, e.end, MAP_FAILED});
    std::vector<MemoryPart> read_only;
    if (!rest.empty()) (void)movable(e.start, e.end, read_only, true);
    for (Rest& p : rest) {
        if (known && !o.direct) p.at = map_piece(o, p.lo - e.start, p.hi - p.lo, nullptr, page);
    }
    {
        const Moving moving(e.start, e.end);
        g_vk->unmap_block_at(r.mem, r.size);
        r.mapped = false;
        for (const Rest& p : rest) {
            const size_t n = p.hi - p.lo;
            if (known && o.direct && map_piece(o, p.lo - e.start, n, reinterpret_cast<void*>(p.lo), page) != MAP_FAILED) continue;
            if (p.at != MAP_FAILED && ::mremap(p.at, n, n, MREMAP_MAYMOVE | MREMAP_FIXED, reinterpret_cast<void*>(p.lo)) != MAP_FAILED) {
                continue;
            }
            MLR_LOGE(kTag, "Shared memory: %p (%zu KiB) is lost: it could not stay when the program changed a part of its "
                     "region (errno %d)", reinterpret_cast<void*>(p.lo), n >> 10, errno);
        }
        for (const MemoryPart& p : read_only) {
            for (const Rest& q : rest) {
                const uintptr_t a = std::max(p.lo, q.lo), b = std::min(p.hi, q.hi);
                if (a < b) ::mprotect(reinterpret_cast<void*>(a), b - a, PROT_READ);
            }
        }
    }
    g_table.cut(e.start, lo, hi);
    free_if_unused(e.region);
    return true;
}

// vk::MemoryPlacer::sparse: a buffer over what is no single piece of one region.
bool wants_pieces(void* ctx) {
    const auto* want = static_cast<const Want*>(ctx);
    if (!want || !g_vk->sparse_pieces()) return false;
    const uintptr_t page = page_size();
    if (want->addr % page != 0) return false;
    std::lock_guard lock(g_mtx);
    std::vector<Table::Entry> found;
    return g_table.fit(want->addr, (want->addr + want->len + page - 1) & ~(page - 1), found,
                       [](const Region& r) { return r.buffers != 0; }) == Table::Fit::kPieces;
}

// Of place(): the sparse buffer `req` over [lo, hi), bound piece by piece. g_mtx held.
bool place_pieces(Want& want, const vk::MemoryPlaceRequest& req, uintptr_t lo, uintptr_t hi, vk::MemoryPlacement& out) {
    const VkDeviceSize align = std::max<VkDeviceSize>(1, req.req.alignment);
    std::vector<Table::Entry> under;
    const bool over_live = g_table.fit(lo, hi, under) == Table::Fit::kCovers;
    if (!cover(lo, hi, 0, req.mem_type, want.why)) return false;
    std::vector<vk::VkContext::SparseBufferBind> binds;
    Bound bound;
    for (const Table::Entry& p : g_table.pieces(lo, hi)) {
        const VkDeviceSize at = p.start - lo;
        if (at >= req.req.size) break;
        const VkDeviceSize n = std::min<VkDeviceSize>(p.end - p.start, req.req.size - at);
        const bool last = at + n >= req.req.size;
        if (!(req.req.memoryTypeBits & (1u << p.region->mem_type)) || at % align != 0 || p.offset % align != 0 ||
            (n % align != 0 && !last)) {
            want.why = "a piece of it cannot be bound at its place";
            return false;
        }
        vk::VkContext::SparseBufferBind b;
        b.buffer = reinterpret_cast<VkBuffer>(req.handle);
        b.resource_offset = at;
        b.size = n;
        b.memory = p.region->mem;
        b.memory_offset = p.offset;
        binds.push_back(b);
        if (std::find(bound.begin(), bound.end(), p.region) == bound.end()) bound.push_back(p.region);
    }
    const size_t pieces = binds.size();
    if (!g_vk->bind_sparse_buffers(binds)) {
        want.why = "the graphics driver refused to bind its pieces";
        return false;
    }
    for (const Table::Ptr& r : bound) ++r->buffers;
    g_by_buffer[req.handle] = std::move(bound);
    out.sparse = true;
    out.mapped = reinterpret_cast<void*>(lo);
    out.alias_addr = vk::kAliasUnknown;
    static std::atomic<uint64_t> s_n[2]{};
    const uint64_t n = s_n[over_live].fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 8 || (n & (n - 1)) == 0) {
        MLR_LOGI(kTag, "Shared memory: buffer over %p (%llu KiB) is put together from %zu pieces (#%llu%s)", out.mapped,
                 static_cast<unsigned long long>(want.len >> 10), pieces, static_cast<unsigned long long>(n),
                 over_live ? " of those over whole buffers still in use" : "");
    }
    return true;
}
