#pragma once

// Verified instruction patches of a guest image: a word is written only where the expected word is found. Used by the
// core's CPU compatibility patches (cpu_compat.cpp) and by game profiles.

#include <cstddef>
#include <cstdint>
#include <string>

namespace machlator::game {

struct VerifiedInsnPatch {
    const char* name;
    uint64_t vm_off;       // offset from the image base
    uint32_t expected;
    uint32_t replacement;
};

// Writes one group of verified instruction words, whole or not at all: every word is compared first, then every
// page the group touches is made writable before the first word changes, so a refused mprotect leaves the code as
// it was instead of half-patched. Every mismatch and every mprotect failure is logged.
bool apply_patch_group(uintptr_t base, const VerifiedInsnPatch* patches, size_t count, const char* group);

// mkdir -p.
void ensure_dir(const std::string& path);

}  // namespace machlator::game
