// Part of metal_runtime.cpp: what a hanging dispatch was given (dump_breadcrumbs).
//
// A shader that loops as often as a number in memory says hangs the GPU when that number is wrong. The report named the shader
// and nothing of its data; for a program whose shaders get one buffer full of addresses (nxnative: Resident Evil Requiem, 0.6.81)
// it did not even see that there was any. Here every buffer the dispatch was given is read, and each address in its first
// words is followed once: the log gets the first words of each, the file `arguments_<seq>.bin` in the folder of the shader dumps
// up to 64 KiB of each, together with whether the program still sees the same memory there (sharedmem::gpu_bytes).
//
// The file: "MLRARGS1", then for each piece a u32 length and that much text, a u32 length and that many bytes.

struct ArgumentPiece {
    std::string text;
    std::vector<uint8_t> bytes;
};

constexpr size_t kArgumentBytes = 64u << 10;
constexpr size_t kArgumentAddresses = 24;  // words of 8 bytes at the start of a buffer that are tried as addresses

bool read_argument(uint64_t addr, ArgumentPiece& out) {
    vk::VkAllocatedBuffer buffer;
    uint64_t base = 0, size = 0;
    std::string label;
    {
        std::lock_guard lock(g_buf_range_mtx);
        auto it = g_buf_ranges.upper_bound(addr);
        if (it == g_buf_ranges.begin()) return false;
        --it;
        if (addr - it->first >= it->second.size || !it->second.vkb) return false;
        buffer = *it->second.vkb;
        base = it->first;
        size = it->second.size;
        label = it->second.label;
    }
    std::string state;
    out.bytes = sharedmem::gpu_bytes(buffer, size, addr - base, kArgumentBytes, state);
    char head[192];
    std::snprintf(head, sizeof(head), "0x%llx = +0x%llx of 0x%llx bytes at 0x%llx, host %p", static_cast<unsigned long long>(addr),
                  static_cast<unsigned long long>(addr - base), static_cast<unsigned long long>(size),
                  static_cast<unsigned long long>(base), buffer.mapped);
    out.text = head;
    if (!state.empty()) out.text += ", " + state;
    out.text += " (" + label + ")";
    return true;
}

std::string first_words(const std::vector<uint8_t>& b, size_t words) {
    std::string s;
    for (size_t i = 0; i < words && (i + 1) * 4 <= b.size(); ++i) {
        uint32_t w = 0;
        std::memcpy(&w, b.data() + i * 4, 4);
        char o[16];
        std::snprintf(o, sizeof(o), i ? " %x" : "%x", w);
        s += o;
    }
    return s.empty() ? "cannot be read" : s;
}

void dump_unit_arguments(uint32_t s, const std::vector<BcRes>& given) {
    std::vector<ArgumentPiece> pieces;
    std::vector<uint64_t> seen;
    const auto add = [&](const std::string& name, uint64_t addr) -> const ArgumentPiece* {
        if (pieces.size() >= 64 || std::find(seen.begin(), seen.end(), addr) != seen.end()) return nullptr;
        ArgumentPiece p;
        if (!read_argument(addr, p)) return nullptr;
        seen.push_back(addr);
        p.text = name + " " + p.text;
        MLR_LOGE("MLR_MTL", "    #%u %s: %s", s, p.text.c_str(), first_words(p.bytes, 16).c_str());
        pieces.push_back(std::move(p));
        return &pieces.back();
    };
    pieces.reserve(64);  // what add() returns stays where it is
    for (const BcRes& r : given) {
        if (r.kind != 'b') continue;
        const ArgumentPiece* const p = add("buffer(" + std::to_string(r.idx) + ")", r.addr);
        if (!p) continue;
        for (size_t i = 0; i < kArgumentAddresses && (i + 1) * 8 <= p->bytes.size(); ++i) {
            uint64_t a = 0;
            std::memcpy(&a, p->bytes.data() + i * 8, 8);
            if (a != 0) add("buffer(" + std::to_string(r.idx) + ")[" + std::to_string(i) + "]", a);
        }
    }
    if (pieces.empty()) return;
    std::vector<uint8_t> file{'M', 'L', 'R', 'A', 'R', 'G', 'S', '1'};
    const auto put = [&](const void* data, size_t n) {
        const auto len = static_cast<uint32_t>(n);
        const auto* const l = reinterpret_cast<const uint8_t*>(&len);
        file.insert(file.end(), l, l + sizeof(len));
        const auto* const d = static_cast<const uint8_t*>(data);
        file.insert(file.end(), d, d + n);
    };
    for (const ArgumentPiece& p : pieces) {
        put(p.text.data(), p.text.size());
        put(p.bytes.data(), p.bytes.size());
    }
    std::lock_guard lock(g_dump_mtx);
    if (!ensure_dump_dir_locked()) return;
    const std::string path = g_debug_opts.dump_dir + "/arguments_" + std::to_string(s) + ".bin";
    MLR_LOGE("MLR_MTL", "    #%u: %zu buffer(s) with what they held %s %s", s, pieces.size(),
             write_binary_file(path, file.data(), file.size()) ? "are in" : "could not be written to", path.c_str());
}
