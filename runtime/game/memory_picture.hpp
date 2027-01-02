// What the threads of a 32-bit program can reach from their stacks, in one file: for a standstill whose cause lies in the program's
// own objects (whether an event was given, how many jobs a counter still waits for), which no list of stacks says. Only the
// player's or the developer's word makes one (a file in the folder of the logs, game_runner.cpp): it holds the game's memory.
//
// The file: "MLRMEM32", the number of threads and of pages, the threads, then each page as its address and its 4096 bytes. First
// come all threads' stacks, then the pages their words point to, then those pages' words, until `most` are written.
// tools/memory_picture.py reads it.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace machlator::game {

struct PictureThread {
    static constexpr int kCalls = 24;
    uint32_t tid = 0;
    char name[16] = {};
    uint32_t gpr[8] = {};  // in the processor's numbering: eax, ecx, edx, ebx, esp, ebp, esi, edi
    uint32_t count = 0;
    uint32_t calls[kCalls] = {};  // where its functions are, the innermost first
};

// `read` copies program memory and says how many bytes it could. How many pages were written; 0: the file could not be made.
inline size_t write_memory_picture(const char* path, const std::vector<PictureThread>& threads,
                                   size_t (*read)(void* to, uint32_t from, size_t n), size_t most) {
    constexpr uint32_t kPageBits = 12, kPage = 1u << kPageBits, kStackPages = 8;
    std::FILE* const f = std::fopen(path, "wb");
    if (!f) return 0;
    uint32_t head[2] = {static_cast<uint32_t>(threads.size()), 0};
    bool good = std::fwrite("MLRMEM32", 8, 1, f) == 1 && std::fwrite(head, sizeof(head), 1, f) == 1;
    for (const PictureThread& t : threads) good = good && std::fwrite(&t, sizeof(t), 1, f) == 1;

    std::vector<bool> seen(size_t{1} << (32 - kPageBits));
    std::vector<uint32_t> queue;
    const auto add = [&](uint32_t page) {
        if (page < 16 || seen[page]) return;  // nothing lies below 64 KB
        seen[page] = true;
        queue.push_back(page);
    };
    for (const PictureThread& t : threads) {
        for (uint32_t i = 0; i < kStackPages && t.gpr[4] != 0; ++i) {
            const uint64_t page = (t.gpr[4] >> kPageBits) + uint64_t{i};
            if (page < seen.size()) add(static_cast<uint32_t>(page));
        }
    }
    uint32_t words[kPage / 4];
    size_t written = 0;
    for (size_t next = 0; good && next < queue.size() && written < most; ++next) {
        const uint32_t at = queue[next] << kPageBits;
        if (read(words, at, kPage) != kPage) continue;
        good = std::fwrite(&at, sizeof(at), 1, f) == 1 && std::fwrite(words, kPage, 1, f) == 1;
        if (good) ++written;
        for (const uint32_t w : words) add(w >> kPageBits);
    }
    head[1] = static_cast<uint32_t>(written);
    std::fseek(f, 8, SEEK_SET);
    std::fwrite(head, sizeof(head), 1, f);
    return std::fclose(f) == 0 ? written : 0;
}

}  // namespace machlator::game
