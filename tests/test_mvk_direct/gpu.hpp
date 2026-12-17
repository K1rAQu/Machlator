#pragma once

// This PC's Vulkan GPU for the tests here, and the descriptor sets of the shaders in set_fold.glsl.

#include <vulkan/vulkan_core.h>
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

inline PFN_vkGetInstanceProcAddr g_gipa = nullptr;
inline PFN_vkGetDeviceProcAddr g_gdpa = nullptr;
inline VkInstance g_instance = VK_NULL_HANDLE;
inline VkPhysicalDevice g_gpu = VK_NULL_HANDLE;
inline VkDevice g_dev = VK_NULL_HANDLE;
inline VkQueue g_queue = VK_NULL_HANDLE;
inline uint32_t g_family = 0;
inline VkPhysicalDeviceProperties g_props{};
inline bool g_feedback = false;  // VK_EXT_pipeline_creation_feedback

template <typename F>
F inst(const char* n) { return reinterpret_cast<F>(g_gipa(g_instance, n)); }
template <typename F>
F drv(const char* n) { return reinterpret_cast<F>(g_gdpa(g_dev, n)); }

inline bool device() {
    static const bool ok = [] {
        HMODULE lib = LoadLibraryA("vulkan-1.dll");
        if (!lib) return false;
        g_gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(lib, "vkGetInstanceProcAddr")));
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ii.pApplicationInfo = &app;
        if (reinterpret_cast<PFN_vkCreateInstance>(g_gipa(nullptr, "vkCreateInstance"))(&ii, nullptr, &g_instance) != VK_SUCCESS) return false;
        g_gdpa = inst<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
        uint32_t n = 8;
        VkPhysicalDevice all[8];
        inst<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices")(g_instance, &n, all);
        for (uint32_t i = 0; i < n && !g_gpu; ++i) {
            inst<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(all[i], &g_props);
            VkPhysicalDeviceFeatures f{};
            inst<PFN_vkGetPhysicalDeviceFeatures>("vkGetPhysicalDeviceFeatures")(all[i], &f);
            if (g_props.limits.maxBoundDescriptorSets >= 10 && f.fragmentStoresAndAtomics) g_gpu = all[i];
        }
        if (!g_gpu) return false;
        uint32_t q = 16;
        VkQueueFamilyProperties fam[16];
        inst<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties")(g_gpu, &q, fam);
        while (g_family < q && (fam[g_family].queueFlags & 3) != 3) ++g_family;
        const float one = 1.0f;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueFamilyIndex = g_family;
        qi.queueCount = 1;
        qi.pQueuePriorities = &one;
        VkPhysicalDeviceFeatures on{};
        on.fragmentStoresAndAtomics = VK_TRUE;
        n = 0;
        const auto list = inst<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
        list(g_gpu, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> have(n);
        list(g_gpu, nullptr, &n, have.data());
        const char* feedback = VK_EXT_PIPELINE_CREATION_FEEDBACK_EXTENSION_NAME;
        for (const auto& e : have) g_feedback = g_feedback || std::string(e.extensionName) == feedback;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.enabledExtensionCount = g_feedback;
        di.ppEnabledExtensionNames = &feedback;
        di.queueCreateInfoCount = 1;
        di.pQueueCreateInfos = &qi;
        di.pEnabledFeatures = &on;
        if (inst<PFN_vkCreateDevice>("vkCreateDevice")(g_gpu, &di, nullptr, &g_dev) != VK_SUCCESS) return false;
        drv<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(g_dev, g_family, 0, &g_queue);
        std::printf("GPU: %s, %u descriptor sets\n", g_props.deviceName, g_props.limits.maxBoundDescriptorSets);
        return true;
    }();
    return ok;
}

inline std::vector<uint32_t> spirv(const std::string& name) {
    const char* dir = std::getenv("MLR_SET_FOLD_SPV");
    std::ifstream f((dir ? std::string(dir) : ".") + "/" + name + ".spv", std::ios::binary);
    const std::string s{std::istreambuf_iterator<char>(f), {}};
    std::vector<uint32_t> w(s.size() / 4);
    memcpy(w.data(), s.data(), w.size() * 4);
    return w;
}

constexpr uint32_t kSets = 10;
inline const uint32_t kLayoutSets[3] = {3, 8, 10};
// Sets the shaders use, and the layout: the last one uses fewer than its layout has.
constexpr int kPipelines = 4;
inline const uint32_t kShaderSets[kPipelines] = {3, 8, 10, 8};
inline const int kPipelineLayout[kPipelines] = {0, 1, 2, 2};

struct B {
    uint32_t binding;
    VkDescriptorType type;
    uint32_t count;
};
inline const std::vector<B> kShape[kSets] = {
    {{0, VK_DESCRIPTOR_TYPE_SAMPLER, 1}},
    {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}, {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}},
    {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}},
    {},
    {{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}},
    {},
    {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}},
    {{2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2}, {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}},
    {{4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}, {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}},
    {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}, {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}},
};
