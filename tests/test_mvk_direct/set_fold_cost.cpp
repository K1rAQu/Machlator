// What the folding of descriptor sets (runtime/graphics/mvk/set_fold.cpp) costs a game's recording threads, with a driver
// that does nothing. Not a check: run_set_fold_cost.py builds it with the phone's C library and prints the figures.
//
// A draw here is what Path of Exile does between two draws: a pipeline, the upper four of its ten sets with other dynamic
// offsets, and every eighth time a set that was written again.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "../../runtime/graphics/mvk/set_fold.hpp"

namespace fold = machlator::gfx::mvk::fold;

namespace {

std::atomic<uint64_t> g_handle{0x1000};
template <typename H>
H fresh() {
    return (H)(g_handle.fetch_add(0x100));
}
template <typename Info, typename H>
VkResult make(VkDevice, const Info*, const VkAllocationCallbacks*, H* out) {
    *out = fresh<H>();
    return VK_SUCCESS;
}
VkResult allocate_sets(VkDevice, const VkDescriptorSetAllocateInfo* ai, VkDescriptorSet* out) {
    for (uint32_t i = 0; i < ai->descriptorSetCount; ++i) out[i] = fresh<VkDescriptorSet>();
    return VK_SUCCESS;
}
VkResult allocate_commands(VkDevice, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* out) {
    for (uint32_t i = 0; i < ai->commandBufferCount; ++i) out[i] = fresh<VkCommandBuffer>();
    return VK_SUCCESS;
}
VkResult make_pipelines(VkDevice, VkPipelineCache, uint32_t n, const void*, const VkAllocationCallbacks*, VkPipeline* out) {
    for (uint32_t i = 0; i < n; ++i) out[i] = fresh<VkPipeline>();
    return VK_SUCCESS;
}
VkResult nothing() { return VK_SUCCESS; }

PFN_vkVoidFunction driver(const char* name) {
    const std::string n = name;
#define F(x) reinterpret_cast<PFN_vkVoidFunction>(x)
    if (n == "vkCreateDescriptorSetLayout") return F((&make<VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout>));
    if (n == "vkCreatePipelineLayout") return F((&make<VkPipelineLayoutCreateInfo, VkPipelineLayout>));
    if (n == "vkCreateDescriptorPool") return F((&make<VkDescriptorPoolCreateInfo, VkDescriptorPool>));
    if (n == "vkAllocateDescriptorSets") return F(&allocate_sets);
    if (n == "vkAllocateCommandBuffers") return F(&allocate_commands);
    if (n == "vkCreateGraphicsPipelines") return F(&make_pipelines);
    return F(&nothing);
#undef F
}

#define GAME(n) reinterpret_cast<PFN_##n>(fold::function(#n))

constexpr uint32_t kSets = 10, kDriver = 7, kFirst = kDriver - 1, kUpper = kSets - kFirst;

}  // namespace

int main(int argc, char** argv) {
    const int draws = argc > 1 ? std::atoi(argv[1]) : 200000;
    const auto dev = (VkDevice)0x10;
    if (!fold::start(dev, kDriver, &driver, nullptr)) return 1;

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_ALL, nullptr};
    VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sl.bindingCount = 1;
    sl.pBindings = &b;
    std::vector<VkDescriptorSetLayout> set_layouts(kSets);
    for (auto& l : set_layouts) GAME(vkCreateDescriptorSetLayout)(dev, &sl, nullptr, &l);
    std::vector<VkPipelineLayout> layouts(4);
    for (auto& l : layouts) {
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = kSets;
        pl.pSetLayouts = set_layouts.data();
        GAME(vkCreatePipelineLayout)(dev, &pl, nullptr, &l);
    }
    std::vector<VkPipeline> pipelines(200);
    for (size_t i = 0; i < pipelines.size(); ++i) {
        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.layout = layouts[i % layouts.size()];
        GAME(vkCreateGraphicsPipelines)(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &pipelines[i]);
    }

    for (const int threads : {1, 2, 4, 6}) {
        for (const int every : {0, 8}) {
            std::atomic<int> ready{0};
            std::atomic<bool> go{false};
            std::atomic<uint64_t> ns{0};
            std::vector<std::thread> all;
            for (int t = 0; t < threads; ++t) {
                all.emplace_back([&, t] {
                    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
                    ca.commandPool = (VkCommandPool)(uint64_t)(0x50 + t);
                    ca.commandBufferCount = 1;
                    VkCommandBuffer cb;
                    GAME(vkAllocateCommandBuffers)(dev, &ca, &cb);
                    std::vector<VkDescriptorSet> sets(16 * kUpper);
                    const std::vector<VkDescriptorSetLayout> of(sets.size(), set_layouts[kFirst]);
                    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                    ai.descriptorSetCount = static_cast<uint32_t>(sets.size());
                    ai.pSetLayouts = of.data();
                    GAME(vkAllocateDescriptorSets)(dev, &ai, sets.data());
                    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
                    ready.fetch_add(1);
                    while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
                    const auto from = std::chrono::steady_clock::now();
                    uint32_t rnd = 12345u + static_cast<uint32_t>(t);
                    for (int i = 0; i < draws; ++i) {
                        if (i % 1000 == 0) GAME(vkBeginCommandBuffer)(cb, &bi);
                        rnd = rnd * 1664525u + 1013904223u;
                        const uint32_t p = (rnd >> 12) % pipelines.size();
                        const uint32_t which = (rnd >> 20) % 16;
                        static const auto bind = GAME(vkCmdBindPipeline);
                        static const auto bind_sets = GAME(vkCmdBindDescriptorSets);
                        static const auto draw = GAME(vkCmdDrawIndexed);
                        static const auto update = GAME(vkUpdateDescriptorSets);
                        if (every && i % every == 0) {
                            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                            w.dstSet = sets[which * kUpper];
                            update(dev, 1, &w, 0, nullptr);
                        }
                        bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[p]);
                        const uint32_t offsets[kUpper] = {rnd & 0xFF00, 0, 256, 512};
                        bind_sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layouts[p % layouts.size()], kFirst, kUpper,
                                  &sets[which * kUpper], kUpper, offsets);
                        draw(cb, 3, 1, 0, 0, 0);
                    }
                    ns.fetch_add(static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count()));
                });
            }
            while (ready.load() < threads) std::this_thread::yield();
            go.store(true, std::memory_order_release);
            for (auto& t : all) t.join();
            std::printf("%d threads, %s: %.0f ns a draw on each\n", threads, every ? "a set written every 8th draw" : "no set written     ",
                        static_cast<double>(ns.load()) / threads / draws);
        }
    }
    std::printf("%s\n", fold::summary().c_str());
    return 0;
}
