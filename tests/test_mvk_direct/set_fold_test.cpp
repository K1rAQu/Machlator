// The folding of descriptor sets (runtime/graphics/mvk/set_fold.cpp) on this PC's Vulkan GPU: a random but valid recording
// with ten descriptor sets is run by the driver as it is, then with the driver said to have 8, 7, 5 and 4 sets. What the
// shaders read through their sets must be the same, and the driver must never be given a set it does not have.

#include <gtest/gtest.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "../../runtime/graphics/mvk/set_fold.hpp"
#include "gpu.hpp"

namespace fold = machlator::gfx::mvk::fold;

namespace {

bool g_folding = false;
uint32_t g_limit = 0;     // sets the driver is said to have
uint32_t g_too_many = 0;  // calls that broke it
std::string g_said;

// As the game sees it.
template <typename F>
F game(const char* n) {
    if (g_folding) {
        if (PFN_vkVoidFunction f = fold::function(n)) return reinterpret_cast<F>(f);
    }
    return drv<F>(n);
}
#define GAME(n) game<PFN_##n>(#n)
#define OK(x) ASSERT_EQ(VK_SUCCESS, (x))

VKAPI_ATTR VkResult VKAPI_CALL guard_layout(VkDevice d, const VkPipelineLayoutCreateInfo* ci, const VkAllocationCallbacks* a,
                                            VkPipelineLayout* out) {
    g_too_many += ci->setLayoutCount > g_limit;
    return drv<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(d, ci, a, out);
}
VKAPI_ATTR void VKAPI_CALL guard_bind(VkCommandBuffer cb, VkPipelineBindPoint at, VkPipelineLayout l, uint32_t first,
                                      uint32_t n, const VkDescriptorSet* s, uint32_t no, const uint32_t* o) {
    g_too_many += first + n > g_limit;
    drv<PFN_vkCmdBindDescriptorSets>("vkCmdBindDescriptorSets")(cb, at, l, first, n, s, no, o);
}
VKAPI_ATTR VkResult VKAPI_CALL guard_shader(VkDevice d, const VkShaderModuleCreateInfo* ci, const VkAllocationCallbacks* a,
                                            VkShaderModule* out) {
    std::vector<uint32_t> none;
    g_too_many += fold::fold_shader(ci->pCode, ci->codeSize / 4, 1u << 19, none) >= static_cast<int>(g_limit);
    return drv<PFN_vkCreateShaderModule>("vkCreateShaderModule")(d, ci, a, out);
}
PFN_vkVoidFunction guarded(const char* n) {
    const std::string s = n;
    if (s == "vkCreatePipelineLayout") return reinterpret_cast<PFN_vkVoidFunction>(&guard_layout);
    if (s == "vkCmdBindDescriptorSets") return reinterpret_cast<PFN_vkVoidFunction>(&guard_bind);
    if (s == "vkCreateShaderModule") return reinterpret_cast<PFN_vkVoidFunction>(&guard_shader);
    return g_gdpa(g_dev, n);
}

uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties m;
    inst<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(g_gpu, &m);
    for (uint32_t i = 0; i < m.memoryTypeCount; ++i) {
        if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return i;
    }
    return 0;
}

struct Buffer {
    VkBuffer b = VK_NULL_HANDLE;
    VkDeviceMemory m = VK_NULL_HANDLE;
    uint32_t* p = nullptr;
};
Buffer make_buffer(VkDeviceSize bytes) {
    Buffer r;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    drv<PFN_vkCreateBuffer>("vkCreateBuffer")(g_dev, &bi, nullptr, &r.b);
    VkMemoryRequirements q;
    drv<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(g_dev, r.b, &q);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = q.size;
    ai.memoryTypeIndex = memory_type(q.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    drv<PFN_vkAllocateMemory>("vkAllocateMemory")(g_dev, &ai, nullptr, &r.m);
    drv<PFN_vkBindBufferMemory>("vkBindBufferMemory")(g_dev, r.b, r.m, 0);
    drv<PFN_vkMapMemory>("vkMapMemory")(g_dev, r.m, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&r.p));
    return r;
}

constexpr uint32_t kVariants = 3, kPictures = 5, kFrames = 12, kStepsPerFrame = 160;
constexpr uint32_t kSlots = kFrames * kStepsPerFrame, kData = 1u << 16;
uint32_t dynamics(uint32_t s) {
    uint32_t n = 0;
    for (const B& b : kShape[s]) n += b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ? b.count : 0;
    return n;
}

struct Random {
    uint32_t s;
    uint32_t operator()(uint32_t n) {
        s = s * 1664525u + 1013904223u;
        return (s >> 12) % n;
    }
};

void scenario(std::vector<uint32_t>& result, uint32_t seed) {
    Random rnd{seed};
    const Buffer data = make_buffer(kData), out = make_buffer(kSlots * 64), indirect = make_buffer(256);
    for (uint32_t i = 0; i < kData / 4; ++i) data.p[i] = (i + 1) * 2654435761u;
    memset(out.p, 0xEE, kSlots * 64);
    const uint32_t args[] = {3, 1, 0, 0, /* dispatch */ 1, 1, 1, 0, /* indices */ 0, 1, 2};
    memcpy(indirect.p, args, sizeof(args));

    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = g_family;
    VkCommandPool pool[2];
    VkCommandBuffer cbs[2];
    for (int i = 0; i < 2; ++i) {
        OK(GAME(vkCreateCommandPool)(g_dev, &cpi, nullptr, &pool[i]));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool[i];
        ai.commandBufferCount = 1;
        OK(GAME(vkAllocateCommandBuffers)(g_dev, &ai, &cbs[i]));
    }

    // Pictures of one colour each.
    VkImage img[kPictures];
    VkDeviceMemory img_mem[kPictures];
    VkImageView view[kPictures];
    for (uint32_t i = 0; i < kPictures; ++i) {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = VK_FORMAT_R8G8B8A8_UNORM;
        ii.extent = {2, 2, 1};
        ii.mipLevels = ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        OK(GAME(vkCreateImage)(g_dev, &ii, nullptr, &img[i]));
        VkMemoryRequirements q;
        GAME(vkGetImageMemoryRequirements)(g_dev, img[i], &q);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = q.size;
        ai.memoryTypeIndex = memory_type(q.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        OK(GAME(vkAllocateMemory)(g_dev, &ai, nullptr, &img_mem[i]));
        OK(GAME(vkBindImageMemory)(g_dev, img[i], img_mem[i], 0));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ii.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        OK(GAME(vkCreateImageView)(g_dev, &vi, nullptr, &view[i]));
    }
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler;
    OK(GAME(vkCreateSampler)(g_dev, &si, nullptr, &sampler));

    // Layouts: ten sets, the first eight of them, the first three.
    VkDescriptorSetLayout dsl[kSets];
    for (uint32_t s = 0; s < kSets; ++s) {
        std::vector<VkDescriptorSetLayoutBinding> b;
        for (const B& x : kShape[s]) b.push_back({x.binding, x.type, x.count, VK_SHADER_STAGE_ALL, nullptr});
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = static_cast<uint32_t>(b.size());
        ci.pBindings = b.data();
        OK(GAME(vkCreateDescriptorSetLayout)(g_dev, &ci, nullptr, &dsl[s]));
    }
    const VkPushConstantRange push{VK_SHADER_STAGE_ALL, 0, 4};
    VkPipelineLayout layout[3];
    for (int i = 0; i < 3; ++i) {
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = kLayoutSets[i];
        ci.pSetLayouts = dsl;
        ci.pushConstantRangeCount = 1;
        ci.pPushConstantRanges = &push;
        OK(GAME(vkCreatePipelineLayout)(g_dev, &ci, nullptr, &layout[i]));
    }

    // Pipelines.
    auto module = [](const std::string& name) {
        const auto code = spirv(name);
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size() * 4;
        ci.pCode = code.data();
        VkShaderModule m = VK_NULL_HANDLE;
        EXPECT_EQ(VK_SUCCESS, GAME(vkCreateShaderModule)(g_dev, &ci, nullptr, &m));
        return m;
    };
    VkSubpassDescription sub{};
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    VkRenderPass rp;
    OK(GAME(vkCreateRenderPass)(g_dev, &rpi, nullptr, &rp));
    VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbi.renderPass = rp;
    fbi.width = fbi.height = fbi.layers = 1;
    VkFramebuffer fb;
    OK(GAME(vkCreateFramebuffer)(g_dev, &fbi, nullptr, &fb));
    VkPipeline cs[kPipelines], gfx[kPipelines];
    const VkShaderModule vert = module("vert");
    for (int i = 0; i < kPipelines; ++i) {
        const VkShaderModule c = module("comp" + std::to_string(kShaderSets[i])), f = module("frag" + std::to_string(kShaderSets[i]));
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, c, "main", nullptr};
        ci.layout = layout[kPipelineLayout[i]];
        OK(GAME(vkCreateComputePipelines)(g_dev, VK_NULL_HANDLE, 1, &ci, nullptr, &cs[i]));
        VkPipelineShaderStageCreateInfo st[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, f, "main", nullptr}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkViewport vp{0, 0, 1, 1, 0, 1};
        const VkRect2D sc{{0, 0}, {1, 1}};
        VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vs.viewportCount = vs.scissorCount = 1;
        vs.pViewports = &vp;
        vs.pScissors = &sc;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gi.stageCount = 2;
        gi.pStages = st;
        gi.pVertexInputState = &vi;
        gi.pInputAssemblyState = &ia;
        gi.pViewportState = &vs;
        gi.pRasterizationState = &rs;
        gi.pMultisampleState = &ms;
        gi.layout = layout[kPipelineLayout[i]];
        gi.renderPass = rp;
        OK(GAME(vkCreateGraphicsPipelines)(g_dev, VK_NULL_HANDLE, 1, &gi, nullptr, &gfx[i]));
        GAME(vkDestroyShaderModule)(g_dev, c, nullptr);
        GAME(vkDestroyShaderModule)(g_dev, f, nullptr);
    }

    // Descriptor sets: some for the whole run, written again between frames; some of a pool that is reset every frame.
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLER, 400}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1600},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1200}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2000}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 4000;
    dpi.poolSizeCount = 4;
    dpi.pPoolSizes = sizes;
    VkDescriptorPool keep, frame_pool[2];
    OK(GAME(vkCreateDescriptorPool)(g_dev, &dpi, nullptr, &keep));
    for (auto& p : frame_pool) OK(GAME(vkCreateDescriptorPool)(g_dev, &dpi, nullptr, &p));
    auto fill = [&](VkDescriptorSet set, uint32_t s) {
        for (const B& b : kShape[s]) {
            for (uint32_t e = 0; e < b.count; ++e) {
                const VkDescriptorImageInfo ii{sampler, view[rnd(kPictures)], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkDescriptorBufferInfo bi{data.b, rnd(64) * 256, 64};
                if (s == 2) bi = {out.b, 0, VK_WHOLE_SIZE};
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = set;
                w.dstBinding = b.binding;
                w.dstArrayElement = e;
                w.descriptorCount = 1;
                w.descriptorType = b.type;
                w.pImageInfo = &ii;
                w.pBufferInfo = &bi;
                GAME(vkUpdateDescriptorSets)(g_dev, 1, &w, 0, nullptr);
            }
        }
    };
    auto fresh = [&](VkDescriptorPool from, uint32_t s) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = from;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl[s];
        VkDescriptorSet set = VK_NULL_HANDLE;
        EXPECT_EQ(VK_SUCCESS, GAME(vkAllocateDescriptorSets)(g_dev, &ai, &set));
        fill(set, s);
        return set;
    };
    VkDescriptorSet sets[kSets][kVariants];
    for (uint32_t s = 0; s < kSets; ++s) {
        for (auto& v : sets[s]) v = fresh(keep, s);
    }

    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence[2];
    for (auto& f : fence) OK(GAME(vkCreateFence)(g_dev, &fi, nullptr, &f));
    uint32_t slot = 0;
    for (uint32_t frame = 0; frame < kFrames; ++frame) {
        const uint32_t now = frame & 1;
        const VkCommandBuffer cb = cbs[now];
        if (frame >= 2) {
            OK(GAME(vkWaitForFences)(g_dev, 1, &fence[now], VK_TRUE, UINT64_MAX));
            OK(GAME(vkResetFences)(g_dev, 1, &fence[now]));
        }
        OK(GAME(vkResetCommandPool)(g_dev, pool[now], 0));
        OK(GAME(vkResetDescriptorPool)(g_dev, frame_pool[now], 0));
        if (frame % 3 == 2) {  // nothing in flight: the lasting sets may be written
            OK(GAME(vkQueueWaitIdle)(g_queue));
            for (int i = 0; i < 6; ++i) {
                const uint32_t s = rnd(kSets);
                fill(sets[s][rnd(kVariants)], s);
            }
        }
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        OK(GAME(vkBeginCommandBuffer)(cb, &bi));
        if (frame == 0) {
            for (uint32_t i = 0; i < kPictures; ++i) {
                VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img[i];
                b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                GAME(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                           0, nullptr, 1, &b);
                const VkClearColorValue c{{(i + 1) / 5.0f, (5 - i) / 5.0f, (i * 2 % 5) / 5.0f, 1.0f}};
                GAME(vkCmdClearColorImage)(cb, img[i], b.newLayout, &c, 1, &b.subresourceRange);
                b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                b.oldLayout = b.newLayout;
                b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                GAME(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                           0, nullptr, 1, &b);
            }
        }
        // Binds sets first .. last through a layout that has them: what else is bound stays (the layouts are compatible).
        auto bind = [&](VkPipelineBindPoint at, uint32_t first, uint32_t last, int with) {
            std::vector<VkDescriptorSet> s;
            std::vector<uint32_t> o;
            for (uint32_t i = first; i <= last; ++i) {
                s.push_back(rnd(3) == 0 ? fresh(frame_pool[now], i) : sets[i][rnd(kVariants)]);
                for (uint32_t k = 0; k < dynamics(i); ++k) o.push_back(rnd(100) * 256);
            }
            GAME(vkCmdBindDescriptorSets)(cb, at, layout[with], first, static_cast<uint32_t>(s.size()), s.data(),
                                          static_cast<uint32_t>(o.size()), o.data());
        };
        const VkPipelineBindPoint points[2] = {VK_PIPELINE_BIND_POINT_GRAPHICS, VK_PIPELINE_BIND_POINT_COMPUTE};
        for (VkPipelineBindPoint at : points) bind(at, 0, 9, 2);
        int bound[2] = {-1, -1};
        for (uint32_t step = 0; step < kStepsPerFrame; ++step, ++slot) {
            const VkPipelineBindPoint at = points[rnd(2)];
            const bool before = rnd(2) != 0;  // the pipeline first, or the sets
            auto pipeline = [&] {
                if (bound[at] >= 0 && rnd(3) == 0) return;
                bound[at] = static_cast<int>(rnd(kPipelines));
                GAME(vkCmdBindPipeline)(cb, at, at == VK_PIPELINE_BIND_POINT_COMPUTE ? cs[bound[at]] : gfx[bound[at]]);
            };
            if (before) pipeline();
            for (uint32_t n = rnd(3); n > 0; --n) {
                const int with = static_cast<int>(rnd(3));
                const uint32_t first = rnd(kLayoutSets[with]);
                bind(at, first, first + rnd(kLayoutSets[with] - first), with);
            }
            if (!before) pipeline();
            GAME(vkCmdPushConstants)(cb, layout[rnd(3)], VK_SHADER_STAGE_ALL, 0, 4, &slot);
            if (at == VK_PIPELINE_BIND_POINT_COMPUTE) {
                if (rnd(4) == 0) GAME(vkCmdDispatchIndirect)(cb, indirect.b, 16);
                else GAME(vkCmdDispatch)(cb, 1, 1, 1);
                continue;
            }
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rp;
            rb.framebuffer = fb;
            rb.renderArea = {{0, 0}, {1, 1}};
            GAME(vkCmdBeginRenderPass)(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            switch (rnd(3)) {
                case 0: GAME(vkCmdDraw)(cb, 3, 1, 0, 0); break;
                case 1: GAME(vkCmdDrawIndirect)(cb, indirect.b, 0, 1, 16); break;
                default:
                    GAME(vkCmdBindIndexBuffer)(cb, indirect.b, 32, VK_INDEX_TYPE_UINT32);
                    GAME(vkCmdDrawIndexed)(cb, 3, 1, 0, 0, 0);
            }
            GAME(vkCmdEndRenderPass)(cb);
        }
        OK(GAME(vkEndCommandBuffer)(cb));
        VkSubmitInfo sub_i{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub_i.commandBufferCount = 1;
        sub_i.pCommandBuffers = &cb;
        OK(GAME(vkQueueSubmit)(g_queue, 1, &sub_i, fence[now]));
    }
    OK(GAME(vkDeviceWaitIdle)(g_dev));
    result.assign(out.p, out.p + kSlots * 16);

    for (auto f : fence) GAME(vkDestroyFence)(g_dev, f, nullptr);
    for (auto p : pool) GAME(vkDestroyCommandPool)(g_dev, p, nullptr);
    for (auto p : frame_pool) GAME(vkDestroyDescriptorPool)(g_dev, p, nullptr);
    GAME(vkDestroyDescriptorPool)(g_dev, keep, nullptr);
    for (auto l : layout) GAME(vkDestroyPipelineLayout)(g_dev, l, nullptr);
    for (int i = 0; i < kPipelines; ++i) {
        GAME(vkDestroyPipeline)(g_dev, cs[i], nullptr);
        GAME(vkDestroyPipeline)(g_dev, gfx[i], nullptr);
    }
    for (auto l : dsl) GAME(vkDestroyDescriptorSetLayout)(g_dev, l, nullptr);
    GAME(vkDestroyShaderModule)(g_dev, vert, nullptr);
    GAME(vkDestroyFramebuffer)(g_dev, fb, nullptr);
    GAME(vkDestroyRenderPass)(g_dev, rp, nullptr);
    GAME(vkDestroySampler)(g_dev, sampler, nullptr);
    for (uint32_t i = 0; i < kPictures; ++i) {
        GAME(vkDestroyImageView)(g_dev, view[i], nullptr);
        GAME(vkDestroyImage)(g_dev, img[i], nullptr);
        GAME(vkFreeMemory)(g_dev, img_mem[i], nullptr);
    }
    for (const Buffer& b : {data, out, indirect}) {
        GAME(vkDestroyBuffer)(g_dev, b.b, nullptr);
        GAME(vkFreeMemory)(g_dev, b.m, nullptr);
    }
}

TEST(SetFold, SameResultWithFewerSets) {
    if (!device()) GTEST_SKIP() << "no Vulkan GPU with ten descriptor sets here";
    for (uint32_t seed : {1u, 77u, 4242u}) {
        g_folding = false;
        std::vector<uint32_t> want;
        scenario(want, seed);
        ASSERT_EQ(want.size(), kSlots * 16u);
        std::map<uint32_t, uint32_t> kinds;
        for (uint32_t i = 0; i < kSlots; ++i) ++kinds[want[i * 16]];
        ASSERT_EQ(kinds.size(), 3u) << "every slot written, by each of the three shaders";
        for (uint32_t limit : {8u, 7u, 5u, 4u}) {
            g_limit = limit;
            g_too_many = 0;
            g_said.clear();
            ASSERT_TRUE(fold::start(g_dev, limit, &guarded, [](bool, const char* t) { (g_said += t) += '\n'; }));
            g_folding = true;
            std::vector<uint32_t> got;
            scenario(got, seed);
            g_folding = false;
            ASSERT_EQ(got.size(), want.size());
            size_t bad = 0, first = 0;
            for (size_t i = 0; i < want.size(); ++i) {
                if (got[i] != want[i] && bad++ == 0) first = i;
            }
            EXPECT_EQ(bad, 0u) << "seed " << seed << ", limit " << limit << ": slot " << first / 16 << " value " << first % 16
                               << ", " << std::hex << got[first] << " instead of " << want[first];
            EXPECT_EQ(g_too_many, 0u) << "limit " << limit;
            std::printf("seed %u, limit %u: %s\n%s", seed, limit, fold::summary().c_str(), g_said.c_str());
        }
    }
}

// The words of a shader that has nothing to fold are not touched, and a set number out of reach is refused.
TEST(SetFold, ShaderNumbers) {
    const uint32_t head[5] = {0x07230203u, 0x00010000u, 0, 100, 0};
    auto code = [&](std::vector<std::pair<uint32_t, uint32_t>> vars) {
        std::vector<uint32_t> w(head, head + 5);
        uint32_t id = 10;
        for (auto [s, b] : vars) {
            for (uint32_t x : {4u << 16 | 71u, id, 34u, s, 4u << 16 | 71u, id, 33u, b}) w.push_back(x);
            ++id;
        }
        return w;
    };
    std::vector<uint32_t> out;
    auto w = code({{0, 3}, {6, 9}});
    EXPECT_EQ(fold::fold_shader(w.data(), w.size(), 7, out), 6);
    EXPECT_TRUE(out.empty());
    w = code({{0, 3}, {7, 2}, {9, 5}});
    EXPECT_EQ(fold::fold_shader(w.data(), w.size(), 7, out), 9);
    EXPECT_EQ(out, code({{0, 3}, {7, 32}, {7, 82}}));
    w = code({{23, 0}});
    EXPECT_EQ(fold::fold_shader(w.data(), w.size(), 7, out), -2);
    EXPECT_EQ(fold::fold_shader(w.data(), 4, 7, out), -1);
    w[5] = 0;  // an instruction without a length
    EXPECT_EQ(fold::fold_shader(w.data(), w.size(), 7, out), -1);
}

}  // namespace