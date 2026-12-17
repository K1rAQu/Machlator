// runtime/graphics/metal/open_cmdbufs.hpp: which open command buffers a released object waits for.
#include "graphics/metal/open_cmdbufs.hpp"

#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

using machlator::gfx::metal::OpenCmdBufs;

namespace {
int g_failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}
constexpr uint64_t kIdle = OpenCmdBufs::kIdlePresents;
}  // namespace

int main() {
    {
        OpenCmdBufs o;
        OpenCmdBufs::Entry cb{};
        cb.tracked = true;
        const uint64_t before = o.mark();
        check(!o.waits_for(before, 1), "a command buffer nothing was recorded into holds nothing back");
        o.touch(cb, 1);
        check(!o.waits_for(before, 2), "an object released before the recording began does not wait");
        const uint64_t m = o.mark();
        check(o.waits_for(m, 3), "an object released after it waits");
        o.close(cb);
        check(!o.waits_for(m, 4), "until the commit");
        o.close(cb);  // twice is harmless
        check(o.count() == 0, "nothing left");
    }
    {
        // The Oceanhorn 3 case: one command buffer recorded into and forgotten, the game goes on.
        OpenCmdBufs o;
        OpenCmdBufs::Entry lost{}, next{};
        lost.tracked = next.tracked = true;
        o.touch(lost, 100);
        const uint64_t m = o.mark();
        uint32_t dropped = 0;
        bool waited = true;
        for (uint64_t p = 101; p < 100 + kIdle; ++p) waited = waited && o.waits_for(m, p, &dropped);
        check(waited && dropped == 0, "a forgotten command buffer is waited for at first");
        o.touch(next, 100 + kIdle);
        check(!o.waits_for(m, 100 + kIdle, &dropped) && dropped == 1, "and not after the idle limit");
        check(o.count() == 1, "the one in use still counts");
        o.touch(lost, 100 + kIdle + 1);
        check(o.count() == 2 && o.waits_for(o.mark(), 100 + kIdle + 2), "recording into it again counts it again");
        o.close(lost);
        o.close(next);
        check(o.count() == 0, "both closed");
    }
    {
        // One in use for long (kept touched) is never dropped; an older idle one in front of it is.
        OpenCmdBufs o;
        OpenCmdBufs::Entry idle{}, busy{};
        idle.tracked = busy.tracked = true;
        o.touch(idle, 1);
        o.touch(busy, 1);
        const uint64_t m = o.mark();
        bool waits = true;
        for (uint64_t p = 2; p < 4 * kIdle; ++p) {
            o.touch(busy, p);
            waits = waits && o.waits_for(m, p);
        }
        check(waits && o.count() == 1, "a busy one behind an idle one is still waited for");
        o.close(busy);
        check(!o.waits_for(m, 4 * kIdle), "and not once it is committed");
        o.close(idle);
    }
    {
        OpenCmdBufs o;
        OpenCmdBufs::Entry unretained{};
        o.touch(unretained, 5);
        check(!o.waits_for(o.mark(), 6) && o.count() == 0, "one without retained references never counts");
        check(!o.waits_for(0, 7), "mark 0 waits for none");
    }
    {
        OpenCmdBufs o;
        std::vector<std::thread> t;
        for (int k = 0; k < 4; ++k) {
            t.emplace_back([&o] {
                for (int i = 0; i < 20000; ++i) {
                    auto cb = std::make_unique<OpenCmdBufs::Entry>();
                    cb->tracked = true;
                    for (int j = 0; j < 4; ++j) o.touch(*cb, static_cast<uint64_t>(i));
                    (void)o.waits_for(o.mark(), static_cast<uint64_t>(i) + (i % 3 == 0 ? kIdle : 0));
                    o.close(*cb);
                }
            });
        }
        for (auto& x : t) x.join();
        check(o.count() == 0 && !o.waits_for(o.mark(), 1), "four recording threads: nothing left behind");
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
