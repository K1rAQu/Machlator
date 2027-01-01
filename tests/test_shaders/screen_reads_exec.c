/* Runs one translated kernel (AIR -> SPIR-V) that reads texture(0) and writes texture(1) on a Vulkan driver of this PC.
 *   screen_reads_exec <module.spv> <out.bin> <texture w h> <output w h> <threads of a group x y> <groups x y>
 * texture(0) is R32F: texel (x, y) holds x + 4096 * y + 1, or what DEPTH says in every texel. texture(1) is RGBA32F, 0 before the
 * run, written to out.bin after it. CONST0 / CONST1: "word:value,word:value", floats in buffer(0) and buffer(1).
 * See screen_reads_exec_test.py. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s = %d\n", #x, r_); exit(1); } } while (0)

static VkPhysicalDevice pd;
static VkDevice dev;
static const VkImageSubresourceRange whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

static VkDeviceMemory memory(VkMemoryRequirements req, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (mp.memoryTypes[i].propertyFlags & want) != want) continue;
        const VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, i};
        VkDeviceMemory m;
        CHECK(vkAllocateMemory(dev, &mai, NULL, &m));
        return m;
    }
    exit(1);
}
static VkBuffer buffer(VkDeviceSize size, void** at) {
    const VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL};
    VkBuffer b;
    CHECK(vkCreateBuffer(dev, &bci, NULL, &b));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b, &req);
    VkDeviceMemory m = memory(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, b, m, 0));
    CHECK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, at));
    memset(*at, 0, size);
    return b;
}
/* The buffers the kernel reads by address: below 2^40, as on the phone (an address from there on counts as a wild one in the
 * translated code), so the memory is mapped at a place of ours and given to the driver. */
static uint64_t low_memory(size_t size, void** at) {
    void* host = mmap((void*)0x1000000000, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (host == MAP_FAILED) { fprintf(stderr, "no memory at a low address\n"); exit(1); }
    const VkExternalMemoryHandleTypeFlagBits kind = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    const VkExternalMemoryBufferCreateInfo emb = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, kind};
    const VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &emb, 0, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL};
    VkBuffer b;
    CHECK(vkCreateBuffer(dev, &bci, NULL, &b));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b, &req);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t type = 0;
    while (!((req.memoryTypeBits >> type) & 1) || (mp.memoryTypes[type].propertyFlags & 6) != 6) ++type;
    const VkImportMemoryHostPointerInfoEXT imp = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, NULL, kind, host};
    const VkMemoryAllocateFlagsInfo fl = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, &imp, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
    const VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fl, req.size, type};
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(dev, &mai, NULL, &m));
    CHECK(vkBindBufferMemory(dev, b, m, 0));
    const VkBufferDeviceAddressInfo ai = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b};
    const uint64_t base = vkGetBufferDeviceAddress(dev, &ai);
    if (base >> 40) { fprintf(stderr, "the buffer's address 0x%llx does not serve\n", (unsigned long long)base); exit(1); }
    *at = host;
    return base;
}
typedef struct { VkImage img; VkImageView view; } Image;
static Image image(uint32_t w, uint32_t h, VkFormat f) {
    const VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, f, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    Image i;
    CHECK(vkCreateImage(dev, &ii, NULL, &i.img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, i.img, &req);
    CHECK(vkBindImageMemory(dev, i.img, memory(req, 0), 0));
    const VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, i.img, VK_IMAGE_VIEW_TYPE_2D_ARRAY, f, {0}, whole};
    CHECK(vkCreateImageView(dev, &vi, NULL, &i.view));
    return i;
}
static void constants(const char* text, float* at) {
    for (const char* p = text; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) {
        int word = 0;
        float value = 0;
        if (sscanf(p, "%d:%f", &word, &value) == 2) at[word] = value;
    }
}

int main(int argc, char** argv) {
    if (argc != 11) return 2;
    uint32_t a[8];
    for (int i = 0; i < 8; ++i) a[i] = (uint32_t)atoi(argv[3 + i]);
    const uint32_t tw = a[0], th = a[1], ow = a[2], oh = a[3];
    static uint32_t code[1 << 20];
    FILE* f = fopen(argv[1], "rb");
    if (!f) return 2;
    const size_t words = fread(code, 4, sizeof(code) / 4, f);
    fclose(f);

    const VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "screen_reads", 1, NULL, 0, VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL};
    VkInstance inst;
    CHECK(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    if (!pd) { fprintf(stderr, "no device\n"); return 3; }
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    vkGetPhysicalDeviceFeatures2(pd, &f2);  /* with robustImageAccess: a read outside the texture gives 0, as in Metal */
    const float prio = 1.0f;
    const char* ext[] = {"VK_EXT_external_memory_host"};
    const VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
    const VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qci, 0, NULL, 1, ext, NULL};
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    float *in, *out;
    uint8_t* low;
    enum { kLow = 1 << 22, kArgs = 0, kC0 = 0x4000, kC1 = 0x8000, kNull = 1 << 20 };  /* kNull: what a bad address reads */
    const uint64_t base = low_memory(kLow, (void**)&low);
    const size_t bytes = (size_t)ow * oh * 16;
    VkBuffer from = buffer((VkDeviceSize)tw * th * 4, (void**)&in), to = buffer(bytes, (void**)&out);
    const char* depth = getenv("DEPTH");
    for (uint32_t y = 0; y < th; ++y)
        for (uint32_t x = 0; x < tw; ++x) in[y * tw + x] = depth ? (float)atof(depth) : (float)(x + 4096 * y + 1);
    constants(getenv("CONST0"), (float*)(low + kC0));
    constants(getenv("CONST1"), (float*)(low + kC1));
    memcpy(low + kArgs + 256, (const uint32_t[2]){1, 2}, 8);  /* texture(0) and texture(1): places in the tables below; +576: no grid */

    const Image src = image(tw, th, VK_FORMAT_R32_SFLOAT), dst = image(ow, oh, VK_FORMAT_R32G32B32A32_SFLOAT);
    enum { kSlots = 4 };
    const VkDescriptorSetLayoutBinding tb[3] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSlots, VK_SHADER_STAGE_ALL, NULL},
                                                {1, VK_DESCRIPTOR_TYPE_SAMPLER, kSlots, VK_SHADER_STAGE_ALL, NULL},
                                                {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots, VK_SHADER_STAGE_ALL, NULL}};
    const VkDescriptorSetLayoutCreateInfo dl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 3, tb};
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl));
    const VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSlots}, {VK_DESCRIPTOR_TYPE_SAMPLER, kSlots}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots}};
    const VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 3, ps};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &dp, NULL, &pool));
    const VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &dsl};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &da, &set));
    for (uint32_t i = 0; i < kSlots; ++i) {
        const VkDescriptorImageInfo si = {VK_NULL_HANDLE, src.view, VK_IMAGE_LAYOUT_GENERAL}, di = {VK_NULL_HANDLE, dst.view, VK_IMAGE_LAYOUT_GENERAL};
        const VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, i, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &si, NULL, NULL},
                                           {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 2, i, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &di, NULL, NULL}};
        vkUpdateDescriptorSets(dev, 2, w, 0, NULL);
    }
    const VkPushConstantRange range = {VK_SHADER_STAGE_ALL, 0, 256};
    const VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl, 1, &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &pl, NULL, &layout));
    const VkShaderModuleCreateInfo sm = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, words * 4, code};
    VkShaderModule cs;
    CHECK(vkCreateShaderModule(dev, &sm, NULL, &cs));
    const uint32_t size[3] = {a[4], a[5], 1};
    const VkSpecializationMapEntry me[3] = {{0, 0, 4}, {1, 4, 4}, {2, 8, 4}};
    const VkSpecializationInfo si = {3, me, 12, size};
    const VkComputePipelineCreateInfo cp = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs, "main", &si}, layout, VK_NULL_HANDLE, 0};
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, NULL, &pipe));

    const VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool cpool;
    CHECK(vkCreateCommandPool(dev, &pi, NULL, &cpool));
    const VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, cpool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ai, &cmd));
    const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    const VkImage all[2] = {src.img, dst.img};
    for (int i = 0; i < 2; ++i) {
        const VkImageMemoryBarrier mb = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, all[i], whole};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &mb);
    }
    const VkClearColorValue zero = {.float32 = {0, 0, 0, 0}};
    vkCmdClearColorImage(cmd, dst.img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
    const VkBufferImageCopy put = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {tw, th, 1}}, get = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {ow, oh, 1}};
    vkCmdCopyBufferToImage(cmd, from, src.img, VK_IMAGE_LAYOUT_GENERAL, 1, &put);
    const VkMemoryBarrier step = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &step, 0, NULL, 0, NULL);
    uint64_t pc[32] = {0};  /* PushConstantsData: five table addresses, then bufs_a[8] (spv_exec.c) */
    pc[2] = base + kArgs;
    pc[3] = base + kNull;
    pc[5] = base + kC0;
    pc[6] = base + kC1;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL, 0, 256, pc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cmd, a[6], a[7], 1);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &step, 0, NULL, 0, NULL);
    vkCmdCopyImageToBuffer(cmd, dst.img, VK_IMAGE_LAYOUT_GENERAL, to, 1, &get);
    CHECK(vkEndCommandBuffer(cmd));
    const VkSubmitInfo su = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cmd, 0, NULL};
    CHECK(vkQueueSubmit(queue, 1, &su, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    f = fopen(argv[2], "wb");
    if (!f || fwrite(out, 1, bytes, f) != bytes) return 2;
    fclose(f);
    return 0;
}
