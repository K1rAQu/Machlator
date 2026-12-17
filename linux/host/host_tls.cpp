// Bionic's TLS_SLOT_APP (thread pointer + 16) on glibc.
//
// runtime/darwin/darwin_tsd.cpp and the patched TPIDRRO_EL0 reads of runtime/game/cpu_compat.cpp keep a per-thread
// table at ((void**)__builtin_thread_pointer())[2]. On aarch64 glibc the 16-byte TCB sits at the thread pointer and the
// executable's own TLS block follows it, aligned to its PT_TLS alignment. This file is linked first
// (linux/build_linux.py), so tp + 16 is either this variable or alignment padding before the block that nothing uses.
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" {
__attribute__((section(".tdata.mlr_slot_app"), used)) thread_local void* mlr_tls_slot_app = nullptr;
}

namespace machlator::linux_host {

bool tls_slot_app_ok() {
    auto* const tp = static_cast<char*>(__builtin_thread_pointer());
    auto* const slot = reinterpret_cast<char*>(&mlr_tls_slot_app);
    if (slot == tp + 16) return true;
    // Padding: the block starts higher, and the slot lies between the TCB and our first variable.
    if (slot > tp + 16 && reinterpret_cast<uintptr_t>(slot) - reinterpret_cast<uintptr_t>(tp) <= 4096) {
        return *reinterpret_cast<void**>(tp + 16) == nullptr;
    }
    std::fprintf(stderr, "machlator: TLS_SLOT_APP is not free (tp=%p, first TLS variable at %p)\n",
                 static_cast<void*>(tp), static_cast<void*>(slot));
    return false;
}

}  // namespace machlator::linux_host
