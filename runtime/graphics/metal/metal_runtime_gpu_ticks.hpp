#pragma once

#include <cstdint>

// The GPU's timestamps (Vulkan's, in ticks of its own clock from an unknown beginning) as times of the runtime's clock, in
// nanoseconds. No Vulkan in here; tests/test_metal_logic/gpu_ticks_test.cpp.
namespace machlator::gfx::metal {

class GpuTicks {
public:
    // `bits`: how many of a timestamp's bits count (VkQueueFamilyProperties::timestampValidBits; 0: there are none).
    GpuTicks(double tick_ns, uint32_t bits)
        : tick_ns_(tick_ns), mask_(bits == 0 ? 0 : bits >= 64 ? ~uint64_t{0} : (uint64_t{1} << bits) - 1) {}

    bool valid() const { return mask_ != 0 && tick_ns_ > 0.0; }

    // The CPU saw at `seen_ns` that the work which wrote `ticks` is done. It saw it a little late, never too early: the
    // smallest distance of the two clocks is the nearest to the true one. They may drift apart by some millionths, so the
    // distance kept grows by 50 of them until a pair says less.
    void note(uint64_t ticks, int64_t seen_ns) {
        const int64_t apart = seen_ns - gpu_ns(ticks);
        if (known_ && seen_ns > seen_ns_) apart_ += (seen_ns - seen_ns_) / 20000;
        if (!known_ || apart < apart_) apart_ = apart;
        if (!known_ || seen_ns > seen_ns_) seen_ns_ = seen_ns;
        known_ = true;
    }
    // After the first note().
    uint64_t at(uint64_t ticks) const { return static_cast<uint64_t>(gpu_ns(ticks) + apart_); }

private:
    int64_t gpu_ns(uint64_t ticks) const { return static_cast<int64_t>(static_cast<double>(ticks & mask_) * tick_ns_); }

    const double tick_ns_;
    const uint64_t mask_;
    int64_t apart_ = 0, seen_ns_ = 0;
    bool known_ = false;
};

}  // namespace machlator::gfx::metal
