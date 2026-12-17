// What leads a game's own Vulkan functions to the phone's driver (runtime/graphics/mvk/mvk_names.hpp): which function a
// name is, how much of the image belongs to an entry point, and the code written over it.

#include <gtest/gtest.h>

#include "../../runtime/graphics/mvk/mvk_names.hpp"

using namespace machlator::gfx::mvk;

namespace {

// A very small AArch64 reader: follows the written code from `pc` as the CPU would. Only the instructions the encoders
// use; anything else fails the test.
struct Walked {
    uint64_t x0 = ~0ull, x16 = ~0ull, target = 0;
    bool ok = false;
};
Walked follow(const uint32_t* code, size_t words) {
    Walked r;
    for (size_t i = 0; i < words; ++i) {
        const uint32_t w = code[i];
        if ((w & 0xFF000000u) == 0x58000000u) {  // ldr Xt, label
            const size_t at = i + ((w >> 5) & 0x7FFFF);
            if (at + 2 > words) return r;
            uint64_t v;
            std::memcpy(&v, &code[at], 8);
            const uint32_t rt = w & 31;
            if (rt == 0) r.x0 = v;
            else if (rt == 16) r.x16 = v;
            else return r;
        } else if (w == 0xD61F0200u) {  // br x16
            r.target = r.x16;
            r.ok = true;
            return r;
        } else if (w != 0xD503201Fu) {
            return r;
        }
    }
    return r;
}

TEST(Names, CoreName) {
    EXPECT_EQ(core_name("vkCmdPipelineBarrier2KHR"), "vkCmdPipelineBarrier2");
    EXPECT_EQ(core_name("vkCmdSetCullModeEXT"), "vkCmdSetCullMode");
    EXPECT_EQ(core_name("vkCreateImage"), "vkCreateImage");
    EXPECT_EQ(core_name("KHR"), "KHR");
}

TEST(Names, WhoIsAsked) {
    for (const char* n : {"vkGetPhysicalDeviceProperties", "vkEnumeratePhysicalDevices", "vkEnumerateDeviceExtensionProperties",
                          "vkCreateMetalSurfaceEXT", "vkDestroySurfaceKHR", "vkCreateDevice", "vkGetInstanceProcAddr"}) {
        EXPECT_TRUE(instance_level(n)) << n;
    }
    for (const char* n : {"vkDestroyDevice", "vkGetDeviceQueue", "vkCreateSwapchainKHR", "vkQueueSubmit", "vkCmdDraw",
                          "vkGetDeviceProcAddr", "vkCreateImage", "vkGetDeviceGroupSurfacePresentModesKHR"}) {
        EXPECT_FALSE(instance_level(n)) << n;
    }
}

TEST(Names, MoltenVkAndDebug) {
    for (const char* n : {"vkGetMTLDeviceMVK", "vkSetMTLTextureMVK", "vkExportMetalObjectsEXT", "vkGetMemoryMetalHandleEXT",
                          "vkGetMoltenVKConfigurationMVK", "vkGetPhysicalDeviceMetalFeaturesMVK"}) {
        EXPECT_TRUE(moltenvk_private(n)) << n;
    }
    for (const char* n : {"vkCreateMacOSSurfaceMVK", "vkCreateMetalSurfaceEXT", "vkCreateImage"}) {
        EXPECT_FALSE(moltenvk_private(n)) << n;
    }
    EXPECT_TRUE(left_to_moltenvk("vkSetMoltenVKConfigurationMVK"));
    EXPECT_FALSE(left_to_moltenvk("vkGetMTLDeviceMVK"));
    EXPECT_TRUE(debug_name("vkCreateDebugUtilsMessengerEXT"));
    EXPECT_TRUE(debug_name("vkCmdBeginDebugUtilsLabelEXT"));
    EXPECT_FALSE(debug_name("vkCreateDevice"));
}

TEST(Code, Jump) {
    uint32_t c[4];
    static_assert(sizeof(c) == kJumpBytes);
    encode_jump(c, 0x0000007912345678ull);
    const Walked r = follow(c, 4);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.target, 0x0000007912345678ull);
    EXPECT_EQ(r.x0, ~0ull) << "an argument of the game must not be touched";
}

TEST(Code, NamedStub) {
    uint32_t c[8];
    static_assert(sizeof(c) == kNamedStubBytes);
    encode_named_stub(c, 0x1111222233334444ull, 0x00000079AABBCCDDull);
    const Walked r = follow(c, 8);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.x0, 0x1111222233334444ull);
    EXPECT_EQ(r.target, 0x00000079AABBCCDDull);
}

TEST(Plan, OneEntryPerFunctionShortestNameFirst) {
    const auto p = plan_entries({{"_vkCmdDrawIndirectCountAMD", 0x200},
                                 {"_vkCmdDrawIndirectCount", 0x200},
                                 {"_main", 0x100},
                                 {"_vkCreateImage", 0x100},
                                 {"_vkCmdDrawIndirectCountKHR", 0x200}},
                                {0x100, 0x180, 0x200, 0x240});
    ASSERT_EQ(p.size(), 2u);
    EXPECT_EQ(p[0].names, std::vector<std::string>{"vkCreateImage"});
    EXPECT_EQ(p[0].room, 0x80u);
    ASSERT_EQ(p[1].names.size(), 3u);
    EXPECT_EQ(p[1].names.front(), "vkCmdDrawIndirectCount");
    EXPECT_EQ(p[1].room, 0x40u);
}

TEST(Plan, RoomIsNeverMoreThanTheFunctionHas) {
    // 0x104: not where a function begins. 0x300: the last function, its end is not known. 0x400: past every start.
    const auto p = plan_entries({{"_vkA", 0x104}, {"_vkB", 0x200}, {"_vkC", 0x208}, {"_vkD", 0x300}}, {0x100, 0x200, 0x208, 0x300});
    ASSERT_EQ(p.size(), 4u);
    EXPECT_EQ(p[0].room, 0u);
    EXPECT_EQ(p[1].room, 8u);
    EXPECT_EQ(p[2].room, 0x300u - 0x208u);
    EXPECT_EQ(p[3].room, kJumpBytes);
    // An exported name in the middle of a function ends the room of the one before it.
    const auto q = plan_entries({{"_vkA", 0x100}, {"_vkB", 0x108}}, {0x100, 0x200});
    ASSERT_EQ(q.size(), 2u);
    EXPECT_EQ(q[0].room, 8u);
    EXPECT_EQ(q[1].room, 0u);
    // No list of functions in the file: nothing may be written.
    for (const Entry& e : plan_entries({{"_vkA", 0x100}}, {})) EXPECT_EQ(e.room, 0u);
}

}  // namespace
