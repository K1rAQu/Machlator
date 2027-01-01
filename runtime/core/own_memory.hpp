// The process's own memory, read and written through the kernel: a place that cannot be read is an answer, not a fault.
//
// process_vm_readv and process_vm_writev do that, but not for every kind of memory. They take hold of the pages, and memory a
// driver has put at an address by itself has none to take hold of: a dma-buf mapped by the program answers EFAULT although
// everybody can read it (measured on an Oppo K13 Turbo Pro, kernel 6.6, 2026-12-31). There the bytes go through a file in
// memory: pwrite and pread copy as the thread itself would, and say when it could not.
//
// Resident Evil Requiem's program reads the game's memory with vm_read_overwrite in more than a hundred places, and on that phone
// all of it that the GPU shares is made of dma-bufs (metal_runtime_shared_memory.inl).
#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>

#include <sched.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

namespace machlator::core {
namespace own_memory {

constexpr size_t kSlot = 64u << 10;
constexpr int kSlots = 32;

// Set by the first copy that only the file could make: from then on it is asked first, and its word is the last.
inline std::atomic<bool> g_file_first{false};

// The file and where it is mapped. No lock and no allocation: a crash handler reads memory this way too.
class File {
public:
    static File& get() {
        static constinit File s_file;
        return s_file;
    }

    // How many of the `n` bytes were copied. `write`: `there` is written, otherwise read; `here` is memory of the caller's.
    size_t copy(void* here, void* there, size_t n, bool write) {
        const uint64_t made = open();
        if (made == 0) return 0;
        const int fd = static_cast<int>(made & kFdMask);
        const int slot = take();
        uint8_t* const at = reinterpret_cast<uint8_t*>(made >> kFdBits << kPageBits) + static_cast<size_t>(slot) * kSlot;
        const auto offset = static_cast<off_t>(static_cast<size_t>(slot) * kSlot);
        auto* const mine = static_cast<uint8_t*>(here);
        auto* const other = static_cast<uint8_t*>(there);
        size_t done = 0;
        while (done < n) {
            const size_t len = std::min(n - done, kSlot);
            if (write) std::memcpy(at, mine + done, len);
            const ssize_t r = write ? ::pread(fd, other + done, len, offset) : ::pwrite(fd, other + done, len, offset);
            if (r <= 0) break;
            if (!write) std::memcpy(mine + done, at, static_cast<size_t>(r));
            done += static_cast<size_t>(r);
            // Less than asked for: the next round begins at the place that could not be copied and says so.
        }
        busy_[slot].store(false, std::memory_order_release);
        return done;
    }

private:
    // Both in one number, so that whoever sees it sees all of it: the page of the mapping above, the descriptor below.
    static constexpr int kFdBits = 24, kPageBits = 12;
    static constexpr uint64_t kFdMask = (1u << kFdBits) - 1;

    uint64_t open() {
        if (const uint64_t made = made_.load(std::memory_order_acquire)) return made;
        const int fd = static_cast<int>(::syscall(SYS_memfd_create, "mlr-own-memory", 1U /* MFD_CLOEXEC */));
        if (fd < 0) return 0;
        void* const at = ::ftruncate(fd, kSlot * kSlots) == 0
                             ? ::mmap(nullptr, kSlot * kSlots, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
                             : MAP_FAILED;
        if (at == MAP_FAILED || static_cast<uint64_t>(fd) > kFdMask) {
            if (at != MAP_FAILED) ::munmap(at, kSlot * kSlots);
            ::close(fd);
            return 0;
        }
        const uint64_t mine = reinterpret_cast<uint64_t>(at) >> kPageBits << kFdBits | static_cast<uint64_t>(fd);
        uint64_t first = 0;
        if (made_.compare_exchange_strong(first, mine, std::memory_order_acq_rel)) return mine;
        ::munmap(at, kSlot * kSlots);  // another thread was faster
        ::close(fd);
        return first;
    }

    int take() {
        static_assert(kSlots > 1);
        for (auto i = static_cast<unsigned>(::syscall(SYS_gettid));; ++i) {
            const int slot = static_cast<int>(i % kSlots);
            if (!busy_[slot].load(std::memory_order_relaxed) && !busy_[slot].exchange(true, std::memory_order_acquire)) return slot;
            if (i % kSlots == 0) ::sched_yield();
        }
    }

    std::atomic<uint64_t> made_{0};
    std::atomic<bool> busy_[kSlots]{};
};

inline size_t copy(void* here, void* there, size_t n, bool write) {
    if (n == 0) return 0;
    const int saved_errno = errno;
    size_t done = 0;
    const bool file_first = g_file_first.load(std::memory_order_relaxed);
    if (!file_first) {
        iovec local{here, n}, remote{there, n};
        const ssize_t r = write ? ::process_vm_writev(::getpid(), &local, 1, &remote, 1, 0)
                                : ::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0);
        done = r > 0 ? static_cast<size_t>(r) : 0;
    }
    if (done < n) {
        const size_t more = File::get().copy(static_cast<uint8_t*>(here) + done, static_cast<uint8_t*>(there) + done, n - done, write);
        if (more > 0 && !file_first) g_file_first.store(true, std::memory_order_relaxed);
        done += more;
    }
    errno = saved_errno;
    return done;
}

}  // namespace own_memory

// How many of the `n` bytes at `from` could be read into `to`; it stops at the first one that cannot be read.
inline size_t read_own_memory(void* to, const void* from, size_t n) {
    return own_memory::copy(to, const_cast<void*>(from), n, false);
}
// The same for writing `n` bytes from `from` to `to`.
inline size_t write_own_memory(void* to, const void* from, size_t n) {
    return own_memory::copy(const_cast<void*>(from), to, n, true);
}

}  // namespace machlator::core
