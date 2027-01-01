// What leads a game's own Vulkan functions to the phone's driver (runtime/graphics/mvk/mvk_names.hpp): which function a
// name is, how much of the image belongs to an entry point, and the code written over it.

#include <gtest/gtest.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include "../../runtime/graphics/mvk/mvk_guest.hpp"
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

// The same written for an Intel program. This PC runs it as it is; the functions called take their arguments as such a
// program passes them.
#define SYSV __attribute__((sysv_abi))
struct Code {
    uint8_t* at = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    ~Code() { VirtualFree(at, 0, MEM_RELEASE); }
};
SYSV long told(const char* name, long second) { return std::strcmp(name, "vkNotThere") == 0 ? 100 + second : -1; }

TEST(Code, X86Jump) {
    Code c;
    std::memset(c.at, 0xCC, 64);
    encode_x86_jump(c.at, reinterpret_cast<uint64_t>(&told));
    EXPECT_EQ(c.at[kX86JumpBytes], 0xCC) << "no more than its bytes";
    EXPECT_EQ(reinterpret_cast<long(SYSV*)(const char*, long)>(c.at)("vkNotThere", 7), 107) << "arguments and result go through";
}

TEST(Code, X86NamedStub) {
    Code c;
    std::memset(c.at, 0xCC, 64);
    encode_x86_named_stub(c.at, reinterpret_cast<uint64_t>("vkNotThere"), reinterpret_cast<uint64_t>(&told));
    EXPECT_EQ(c.at[kX86NamedStubBytes], 0xCC);
    EXPECT_EQ(reinterpret_cast<long(SYSV*)(const char*, long)>(c.at)("what the game passed", 5), 105);
}

// What an Intel program is given (mvk_guest.hpp).
VkResult VKAPI_CALL a_buffer(VkDevice d, const VkBufferCreateInfo* ci, const VkAllocationCallbacks* a, VkBuffer* out) {
    *out = reinterpret_cast<VkBuffer>(reinterpret_cast<uint64_t>(d) + ci->size);
    return a ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}
TEST(Guest, CallbacksDoNotReachTheDriver) {
    const auto driver = reinterpret_cast<PFN_vkVoidFunction>(&a_buffer);
    const auto fn = reinterpret_cast<PFN_vkCreateBuffer>(guest::given("vkCreateBuffer", driver, false));
    ASSERT_NE(reinterpret_cast<PFN_vkVoidFunction>(fn), driver);
    VkAllocationCallbacks games{};
    VkBufferCreateInfo ci{};
    ci.size = 5;
    VkBuffer out{};
    EXPECT_EQ(fn(reinterpret_cast<VkDevice>(uint64_t{0x1000}), &ci, &games, &out), VK_SUCCESS);
    EXPECT_EQ(reinterpret_cast<uint64_t>(out), 0x1005u);
    // One function per name.
    EXPECT_NE(guest::given("vkCreateImage", driver, false), guest::given("vkCreateBuffer", driver, false));
}
TEST(Guest, TheRestIsTheDriversOwn) {
    const auto driver = reinterpret_cast<PFN_vkVoidFunction>(&a_buffer);
    for (const char* n : {"vkCmdDraw", "vkQueueSubmit", "vkMapMemory", "vkCmdNewThingXYZ"}) EXPECT_EQ(guest::given(n, driver, false), driver) << n;
    EXPECT_EQ(guest::given("vkCmdDraw", nullptr, false), nullptr);
    // Not in the list, and it may take callbacks.
    for (const char* n : {"vkCreateNewThingXYZ", "vkDestroyNewThingXYZ"}) {
        EXPECT_EQ(guest::given(n, driver, false), nullptr) << n;
        EXPECT_EQ(guest::given(n, driver, true), driver) << n;
    }
}
TEST(Guest, Signatures) {
    auto how = [](const char* n) -> std::string {
        const guest::Known* k = guest::known(n);
        return k ? k->notation : "unknown";
    };
    EXPECT_EQ(how("vkCmdDraw"), "v(puuuu)");
    EXPECT_EQ(how("vkCmdSetDepthBias"), "v(pfff)");
    EXPECT_EQ(how("vkCmdPipelineBarrier"), "v(puuuupupup)");
    EXPECT_EQ(how("vkCmdDrawIndexed"), "v(puuuiu)");
    EXPECT_EQ(how("vkGetInstanceProcAddr"), "p(pp)");
    EXPECT_EQ(how("vkGetPhysicalDeviceXYZ"), "unknown");
    for (const char* n : {"vkCreateGraphicsPipelines", "vkAllocateMemory", "vkFreeMemory", "vkCreateSwapchainKHR", "vkDestroyInstance"}) {
        ASSERT_NE(guest::known(n), nullptr) << n;
        EXPECT_TRUE(guest::known(n)->takes_callbacks) << n;
    }
    EXPECT_FALSE(guest::known("vkAllocateDescriptorSets")->takes_callbacks);
    int listed = 0;
#define MLR_VK(fn)                                                                                              \
    ++listed;                                                                                                   \
    ASSERT_NE(guest::known(#fn), nullptr);                                                                      \
    EXPECT_EQ(std::string(guest::known(#fn)->notation).find('?'), std::string::npos) << #fn;
#include "../../runtime/graphics/mvk/mvk_functions.inc"
#undef MLR_VK
    EXPECT_GT(listed, 350);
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
