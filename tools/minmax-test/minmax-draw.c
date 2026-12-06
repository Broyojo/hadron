/* minmax-draw: minmax-test's reads from a fragment shader, for KosmicKrisp's graphics pipelines,
 * which it builds without its min/max emulation until the device has a min/max sampler.
 * One command buffer draws two rows of an 8x2 R32 target with the same pipeline, one pixel
 * per case: row 0 with average samplers only, row 1 with the min/max samplers, which are
 *   (default) created before the pipeline;
 *   late      created after the pipeline, before recording;
 *   reuse     created during recording, between the two draws.
 *
 *   tools/minmax-test/run.sh draw [late|reuse]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "minmax-draw-fs.h"
#include "minmax-draw-vs.h"

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s: %d\n", #x, r_); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDevice pdev;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(pdev, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    exit(1);
}

static VkBuffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, void **map)
{
    VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, usage };
    VkBuffer buf;
    CHECK(vkCreateBuffer(dev, &info, NULL, &buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, buf, &req);
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
            memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(dev, &alloc, NULL, &mem));
    CHECK(vkBindBufferMemory(dev, buf, mem, 0));
    CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, map));
    return buf;
}

static VkImage make_image(VkFormat format, uint32_t w, uint32_t h, uint32_t levels, VkImageUsageFlags usage,
                          VkImageView *view)
{
    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, format,
            { w, h, 1 }, levels, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, usage };
    VkImage image;
    CHECK(vkCreateImage(dev, &info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
            memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(dev, &alloc, NULL, &mem));
    CHECK(vkBindImageMemory(dev, image, mem, 0));
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, image, VK_IMAGE_VIEW_TYPE_2D,
            format, {0}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 } };
    CHECK(vkCreateImageView(dev, &vci, NULL, view));
    return image;
}

static VkSampler make_sampler(VkFilter filter, VkSamplerMipmapMode mip, float max_lod, VkSamplerReductionMode mode)
{
    VkSamplerReductionModeCreateInfo red = { VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO, NULL, mode };
    VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, &red, 0, filter, filter, mip,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
    info.maxLod = max_lod;
    VkSampler s;
    CHECK(vkCreateSampler(dev, &info, NULL, &s));
    return s;
}

static void make_minmax_samplers(VkSampler *s)
{
    s[0] = make_sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, 0.0f, VK_SAMPLER_REDUCTION_MODE_MAX);
    s[1] = make_sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR, 1000.0f, VK_SAMPLER_REDUCTION_MODE_MAX);
    s[2] = make_sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR, 1000.0f, VK_SAMPLER_REDUCTION_MODE_MIN);
    s[3] = make_sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, 1000.0f, VK_SAMPLER_REDUCTION_MODE_MAX);
    s[4] = make_sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, 1000.0f, VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE);
}

static void write_set(VkDescriptorSet set, const VkSampler *samplers, VkImageView view)
{
    VkDescriptorImageInfo images[5];
    VkWriteDescriptorSet writes[5];
    for (int i = 0; i < 5; i++) {
        images[i] = (VkDescriptorImageInfo){ samplers[i], view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        writes[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, i, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[i] };
    }
    vkUpdateDescriptorSets(dev, 5, writes, 0, NULL);
}

int main(int argc, char **argv)
{
    int late = argc > 1 && (!strcmp(argv[1], "late") || !strcmp(argv[1], "reuse"));
    int reuse = argc > 1 && !strcmp(argv[1], "reuse");

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "minmax-draw", 1, NULL, 0, VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
    VkInstance inst;
    CHECK(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 1;
    CHECK(vkEnumeratePhysicalDevices(inst, &n, &pdev) < 0);

    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    f12.samplerFilterMinmax = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 };
    f2.features.shaderResourceResidency = VK_TRUE;
    float prio = 1;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qci };
    CHECK(vkCreateDevice(pdev, &dci, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    /* Level 0 holds 10 * (x + 4y), level 1 holds 200, 210, 220, 230, level 2 holds 250. */
    VkImageView view, target_view;
    VkImage image = make_image(VK_FORMAT_R8_UNORM, 4, 4, 3,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &view);
    VkImage target = make_image(VK_FORMAT_R32_SFLOAT, 8, 2, 1,
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &target_view);
    uint8_t *texels;
    VkBuffer staging = make_buffer(64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, (void **)&texels);
    for (int i = 0; i < 16; i++)
        texels[i] = 10 * i;
    for (int i = 0; i < 4; i++)
        texels[16 + i] = 200 + 10 * i;
    texels[20] = 250;
    float *out;
    VkBuffer readback = make_buffer(64, VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&out);

    VkSampler minmax[5], average[5];
    VkSampler avg = make_sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, 1000.0f,
                                 VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE);
    for (int i = 0; i < 5; i++)
        average[i] = avg;
    if (!late)
        make_minmax_samplers(minmax);

    VkDescriptorSetLayoutBinding bindings[5];
    for (int i = 0; i < 5; i++)
        bindings[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                VK_SHADER_STAGE_FRAGMENT_BIT };
    VkDescriptorSetLayoutCreateInfo dslci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 5, bindings };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(dev, &dslci, NULL, &dsl));
    VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 10 };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 2, 1, &size };
    VkDescriptorPool dpool;
    CHECK(vkCreateDescriptorPool(dev, &dpci, NULL, &dpool));
    VkDescriptorSetLayout dsls[2] = { dsl, dsl };
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dpool, 2, dsls };
    VkDescriptorSet sets[2];
    CHECK(vkAllocateDescriptorSets(dev, &dsai, sets));
    write_set(sets[0], average, view);

    VkAttachmentDescription att = { 0, VK_FORMAT_R32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
            VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref };
    VkRenderPassCreateInfo rpci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub };
    VkRenderPass rp;
    CHECK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
    VkFramebufferCreateInfo fbci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &target_view, 8, 2, 1 };
    VkFramebuffer fb;
    CHECK(vkCreateFramebuffer(dev, &fbci, NULL, &fb));

    VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));
    VkShaderModuleCreateInfo vsci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(minmax_draw_vs), minmax_draw_vs };
    VkShaderModuleCreateInfo fsci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(minmax_draw_fs), minmax_draw_fs };
    VkShaderModule vsm, fsm;
    CHECK(vkCreateShaderModule(dev, &vsci, NULL, &vsm));
    CHECK(vkCreateShaderModule(dev, &fsci, NULL, &fsm));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vsm, "main" },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fsm, "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0,
            VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = VK_COLOR_COMPONENT_R_BIT };
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0,
            VK_FALSE, 0, 1, &cba };
    VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn_states };
    VkGraphicsPipelineCreateInfo gpci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, NULL, 0, 2, stages, &vi, &ia,
            NULL, &vp, &rs, &ms, NULL, &cb, &dyn, pl, rp, 0 };
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipeline));

    if (late && !reuse)
        make_minmax_samplers(minmax);
    if (!reuse)
        write_set(sets[1], minmax, view);

    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cbai, &cmd));
    VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &cbbi));
    VkImageMemoryBarrier to_dst = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 0, image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 3, 0, 1 } };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_dst);
    VkBufferImageCopy copies[3] = {
        { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0 }, { 4, 4, 1 } },
        { 16, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1 }, { 0 }, { 2, 2, 1 } },
        { 20, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 2, 0, 1 }, { 0 }, { 1, 1, 1 } },
    };
    vkCmdCopyBufferToImage(cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 3, copies);
    VkImageMemoryBarrier to_read = to_dst;
    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &to_read);

    VkClearValue clear = { .color = { .float32 = { -1.0f } } };
    VkRenderPassBeginInfo rpbi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, { { 0, 0 }, { 8, 2 } }, 1, &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    for (int row = 0; row < 2; row++) {
        if (row == 1 && reuse) {
            /* The device's first min/max sampler, between two draws with the same pipeline */
            make_minmax_samplers(minmax);
            write_set(sets[1], minmax, view);
        }
        VkViewport viewport = { 0, row, 8, 1, 0, 1 };
        VkRect2D scissor = { { 0, row }, { 8, 1 } };
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &sets[row], 0, NULL);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy back = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0 }, { 8, 2, 1 } };
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &back);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cmd };
    CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    static const struct { const char *name; float want; } cases[8] = {
        { "explicit LOD 1 clamped to level 0 by the sampler, max", 100 },
        { "nearest filter, linear mip, max", 200 },
        { "nearest filter, linear mip, min", 50 },
        { "sparse sample, max", 100 },
        { "sparse sample, resident", 255 },
        { "plain sample, max", 100 },
        { "two levels, max", 230 },
        { "weighted average", 75 },
    };
    int failures = 0;
    /* Row 0, with average samplers everywhere: the plain samples at LOD 0 average to 75 */
    for (int i = 5; i < 8; i += 2) {
        float got = out[i] * 255.0f;
        int ok = fabsf(got - 75.0f) < 0.75f;
        printf("row 0, %-49s want  75.0 got %5.1f %s\n", cases[i].name, got, ok ? "" : "FAIL");
        failures += !ok;
    }
    for (int i = 0; i < 8; i++) {
        float got = out[8 + i] * 255.0f;
        int ok = fabsf(got - cases[i].want) < 0.75f;
        printf("row 1, %-49s want %5.1f got %5.1f %s\n", cases[i].name, cases[i].want, got, ok ? "" : "FAIL");
        failures += !ok;
    }
    printf("%s\n", failures ? "FAIL" : "PASS");
    return failures != 0;
}
