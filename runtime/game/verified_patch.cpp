#include "verified_patch.hpp"

#include <algorithm>
#include <cerrno>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "../core/logger.hpp"

namespace machlator::game {
namespace {

constexpr const char* kTag = "MLR_RUN";

}  // namespace

void ensure_dir(const std::string& path) {
    if (path.empty()) return;
    std::string cur;
    cur.reserve(path.size());
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if ((path[i] == '/' || i + 1 == path.size()) && cur.size() > 1) {
            ::mkdir(cur.c_str(), 0755);
        }
    }
}

// Writes one group of verified instruction words, whole or not at all: every word is compared first, then every
// page the group touches is made writable before the first word changes, so a refused mprotect leaves the code as
// it was instead of half-patched (the FSR 3 group spans four pages). Every mprotect failure is logged.
bool apply_patch_group(uintptr_t base, const VerifiedInsnPatch* patches, size_t count, const char* group) {
    for (size_t i = 0; i < count; ++i) {
        const uint32_t found = *reinterpret_cast<const uint32_t*>(base + patches[i].vm_off);
        if (found != patches[i].expected) {
            MLR_LOGW(kTag, "Skipped patch %s (found 0x%08x != expected 0x%08x)%s%s", patches[i].name, found,
                     patches[i].expected, count > 1 ? "; nothing of group " : "", count > 1 ? group : "");
            return false;
        }
    }
    const uintptr_t page_sz = static_cast<uintptr_t>(getpagesize());
    std::vector<uintptr_t> pages;
    for (size_t i = 0; i < count; ++i) {
        const uintptr_t pg = (base + patches[i].vm_off) & ~(page_sz - 1);
        if (std::find(pages.begin(), pages.end(), pg) == pages.end()) pages.push_back(pg);
    }
    size_t opened = 0;
    for (; opened < pages.size(); ++opened) {
        if (mprotect(reinterpret_cast<void*>(pages[opened]), page_sz, PROT_READ | PROT_WRITE) != 0) {
            MLR_LOGE(kTag, "Patch %s: mprotect(0x%llx, RW) failed (errno %d); none of its %zu words written", group,
                     static_cast<unsigned long long>(pages[opened]), errno, count);
            break;
        }
    }
    const bool writable = opened == pages.size();
    if (writable) {
        for (size_t i = 0; i < count; ++i) {
            auto* insn_ptr = reinterpret_cast<uint32_t*>(base + patches[i].vm_off);
            *insn_ptr = patches[i].replacement;
            __builtin___clear_cache(reinterpret_cast<char*>(insn_ptr), reinterpret_cast<char*>(insn_ptr + 1));
        }
    }
    for (size_t i = 0; i < opened; ++i) {
        if (mprotect(reinterpret_cast<void*>(pages[i]), page_sz, PROT_READ | PROT_EXEC) != 0) {
            MLR_LOGE(kTag, "Patch %s: restoring r-x on page 0x%llx failed (errno %d); running code there will fault",
                     group, static_cast<unsigned long long>(pages[i]), errno);
        }
    }
    if (writable) {
        for (size_t i = 0; i < count; ++i) {
            MLR_LOGI(kTag, "Applied verified patch: %s @ 0x%llx", patches[i].name,
                     static_cast<unsigned long long>(base + patches[i].vm_off));
        }
    }
    return writable;
}

}  // namespace machlator::game
