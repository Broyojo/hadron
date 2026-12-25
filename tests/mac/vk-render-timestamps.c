// Timestamps written inside render passes. One command buffer writes timestamps outside and
// inside four dynamic-rendering passes: pass A with timestamps before its first draw and after
// each of six draws, in four pools (one of them large enough to span two of the driver's counter
// heaps) and six pipeline stages; pass B with timestamps and no draw at all; pass C with 70
// timestamps, each after a draw; pass D with multiview (view mask 0x3), where each timestamp
// takes two queries. Then it copies one pool's results with vkCmdCopyQueryPoolResults in the same
// command buffer.
// Checks: every query is available; the first query of each timestamp is non-zero (the spec lets
// the other views' queries of a multiview timestamp be 0); the timestamps do not decrease in the
// order they were recorded, which is what applications that time passes rely on; and the copied
// results equal vkGetQueryPoolResults. Metal records at most four timestamps in an encoder and
// leaves the others, and those with no draw before them, unwritten, so a driver that writes
// render-pass timestamps into the render encoder reads 0 here.
// Build: cc -O2 vk-render-timestamps.c -o vk-render-timestamps -lvulkan (with the loader on the path)
// Shaders (glslc -O -mfmt=c):
//   vertex:   void main() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
//                           gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0); }
//   fragment: layout(location = 0) out vec4 color;
//             void main() { color = vec4(gl_FragCoord.xy / 256.0, 0.0, 1.0); }
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("FAIL: %s = %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)

static const uint32_t vs_spv[] =
{0x07230203,0x00010000,0x000d000b,0x0000002c,
0x00000000,0x00020011,0x00000001,0x0006000b,
0x00000001,0x4c534c47,0x6474732e,0x3035342e,
0x00000000,0x0003000e,0x00000000,0x00000001,
0x0007000f,0x00000000,0x00000004,0x6e69616d,
0x00000000,0x0000000c,0x0000001d,0x00040047,
0x0000000c,0x0000000b,0x0000002a,0x00030047,
0x0000001b,0x00000002,0x00050048,0x0000001b,
0x00000000,0x0000000b,0x00000000,0x00050048,
0x0000001b,0x00000001,0x0000000b,0x00000001,
0x00050048,0x0000001b,0x00000002,0x0000000b,
0x00000003,0x00050048,0x0000001b,0x00000003,
0x0000000b,0x00000004,0x00020013,0x00000002,
0x00030021,0x00000003,0x00000002,0x00030016,
0x00000006,0x00000020,0x00040017,0x00000007,
0x00000006,0x00000002,0x00040015,0x0000000a,
0x00000020,0x00000001,0x00040020,0x0000000b,
0x00000001,0x0000000a,0x0004003b,0x0000000b,
0x0000000c,0x00000001,0x0004002b,0x0000000a,
0x0000000e,0x00000001,0x0004002b,0x0000000a,
0x00000010,0x00000002,0x00040017,0x00000017,
0x00000006,0x00000004,0x00040015,0x00000018,
0x00000020,0x00000000,0x0004002b,0x00000018,
0x00000019,0x00000001,0x0004001c,0x0000001a,
0x00000006,0x00000019,0x0006001e,0x0000001b,
0x00000017,0x00000006,0x0000001a,0x0000001a,
0x00040020,0x0000001c,0x00000003,0x0000001b,
0x0004003b,0x0000001c,0x0000001d,0x00000003,
0x0004002b,0x0000000a,0x0000001e,0x00000000,
0x0004002b,0x00000006,0x00000020,0x40000000,
0x0004002b,0x00000006,0x00000022,0x3f800000,
0x0004002b,0x00000006,0x00000025,0x3f000000,
0x00040020,0x00000029,0x00000003,0x00000017,
0x0005002c,0x00000007,0x0000002b,0x00000022,
0x00000022,0x00050036,0x00000002,0x00000004,
0x00000000,0x00000003,0x000200f8,0x00000005,
0x0004003d,0x0000000a,0x0000000d,0x0000000c,
0x000500c4,0x0000000a,0x0000000f,0x0000000d,
0x0000000e,0x000500c7,0x0000000a,0x00000011,
0x0000000f,0x00000010,0x0004006f,0x00000006,
0x00000012,0x00000011,0x000500c7,0x0000000a,
0x00000014,0x0000000d,0x00000010,0x0004006f,
0x00000006,0x00000015,0x00000014,0x00050050,
0x00000007,0x00000016,0x00000012,0x00000015,
0x0005008e,0x00000007,0x00000021,0x00000016,
0x00000020,0x00050083,0x00000007,0x00000024,
0x00000021,0x0000002b,0x00050051,0x00000006,
0x00000026,0x00000024,0x00000000,0x00050051,
0x00000006,0x00000027,0x00000024,0x00000001,
0x00070050,0x00000017,0x00000028,0x00000026,
0x00000027,0x00000025,0x00000022,0x00050041,
0x00000029,0x0000002a,0x0000001d,0x0000001e,
0x0003003e,0x0000002a,0x00000028,0x000100fd,
0x00010038}
;
static const uint32_t fs_spv[] =
{0x07230203,0x00010000,0x000d000b,0x0000001a,
0x00000000,0x00020011,0x00000001,0x0006000b,
0x00000001,0x4c534c47,0x6474732e,0x3035342e,
0x00000000,0x0003000e,0x00000000,0x00000001,
0x0007000f,0x00000004,0x00000004,0x6e69616d,
0x00000000,0x00000009,0x0000000b,0x00030010,
0x00000004,0x00000007,0x00040047,0x00000009,
0x0000001e,0x00000000,0x00040047,0x0000000b,
0x0000000b,0x0000000f,0x00020013,0x00000002,
0x00030021,0x00000003,0x00000002,0x00030016,
0x00000006,0x00000020,0x00040017,0x00000007,
0x00000006,0x00000004,0x00040020,0x00000008,
0x00000003,0x00000007,0x0004003b,0x00000008,
0x00000009,0x00000003,0x00040020,0x0000000a,
0x00000001,0x00000007,0x0004003b,0x0000000a,
0x0000000b,0x00000001,0x00040017,0x0000000c,
0x00000006,0x00000002,0x0004002b,0x00000006,
0x00000012,0x00000000,0x0004002b,0x00000006,
0x00000013,0x3f800000,0x0004002b,0x00000006,
0x00000018,0x3b800000,0x0005002c,0x0000000c,
0x00000019,0x00000018,0x00000018,0x00050036,
0x00000002,0x00000004,0x00000000,0x00000003,
0x000200f8,0x00000005,0x0004003d,0x00000007,
0x0000000d,0x0000000b,0x0007004f,0x0000000c,
0x0000000e,0x0000000d,0x0000000d,0x00000000,
0x00000001,0x00050085,0x0000000c,0x00000011,
0x0000000e,0x00000019,0x00050051,0x00000006,
0x00000014,0x00000011,0x00000000,0x00050051,
0x00000006,0x00000015,0x00000011,0x00000001,
0x00070050,0x00000007,0x00000016,0x00000014,
0x00000015,0x00000012,0x00000013,0x0003003e,
0x00000009,0x00000016,0x000100fd,0x00010038}
;

#define SIZE 64
#define MAX_TS 256

/* The timestamps in the order they are recorded. */
static struct ts { VkQueryPool pool; uint32_t query, views; const char *where; } ts[MAX_TS];
static uint32_t nts;

static VkCommandBuffer cb;

static void write_ts(VkPipelineStageFlags2 stage, VkQueryPool pool, uint32_t query, uint32_t views, const char *where)
{
   vkCmdWriteTimestamp2(cb, stage, pool, query);
   ts[nts++] = (struct ts){ pool, query, views, where };
}

int main(void)
{
   VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
      .enabledExtensionCount = 1, .ppEnabledExtensionNames = (const char *[]){ "VK_KHR_portability_enumeration" },
      .pApplicationInfo = &(VkApplicationInfo){ VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 } };
   VkInstance inst; CHECK(vkCreateInstance(&ici, NULL, &inst));
   uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
   if (!n) { printf("FAIL: no device\n"); return 1; }
   VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(pd, &props);
   printf("%s, timestampPeriod %.3f ns\n", props.deviceName, props.limits.timestampPeriod);

   VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE, .synchronization2 = VK_TRUE };
   VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f13, .multiview = VK_TRUE };
   float prio = 1;
   VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f11, .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &(VkDeviceQueueCreateInfo){ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio } };
   VkDevice dev; CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
   VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);
   VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);

   /* A two-layer colour target. */
   VkImageCreateInfo imci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
      .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { SIZE, SIZE, 1 }, .mipLevels = 1, .arrayLayers = 2,
      .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT };
   VkImage img; CHECK(vkCreateImage(dev, &imci, NULL, &img));
   VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
   uint32_t mt = 0; while (!(mr.memoryTypeBits & (1u << mt))) mt++;
   VkDeviceMemory imem; CHECK(vkAllocateMemory(dev, &(VkMemoryAllocateInfo){ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt }, NULL, &imem));
   CHECK(vkBindImageMemory(dev, img, imem, 0));
   VkImageView view; CHECK(vkCreateImageView(dev, &(VkImageViewCreateInfo){ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
      .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = imci.format,
      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2 } }, NULL, &view));

   /* Pipelines for view masks 0 and 0x3. */
   VkShaderModule vs, fs;
   CHECK(vkCreateShaderModule(dev, &(VkShaderModuleCreateInfo){ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(vs_spv), .pCode = vs_spv }, NULL, &vs));
   CHECK(vkCreateShaderModule(dev, &(VkShaderModuleCreateInfo){ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(fs_spv), .pCode = fs_spv }, NULL, &fs));
   VkPipelineLayout pl; CHECK(vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }, NULL, &pl));
   VkPipeline pipe[2];
   for (int mv = 0; mv < 2; mv++) {
      VkPipelineRenderingCreateInfo prci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .viewMask = mv ? 0x3 : 0,
         .colorAttachmentCount = 1, .pColorAttachmentFormats = &imci.format };
      VkPipelineShaderStageCreateInfo st[2] = {
         { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
         { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
      VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
      VkGraphicsPipelineCreateInfo gci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &prci,
         .stageCount = 2, .pStages = st,
         .pVertexInputState = &(VkPipelineVertexInputStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO },
         .pInputAssemblyState = &(VkPipelineInputAssemblyStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST },
         .pViewportState = &(VkPipelineViewportStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 },
         .pRasterizationState = &(VkPipelineRasterizationStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1 },
         .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT },
         .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
            .pAttachments = &(VkPipelineColorBlendAttachmentState){ .colorWriteMask = 0xf } },
         .pDynamicState = &(VkPipelineDynamicStateCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn },
         .layout = pl };
      CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gci, NULL, &pipe[mv]));
   }

   /* Three small pools, and one big enough to span two counter heaps of 4,096 entries. */
   enum { SMALL = 128, BIG = 4600 };
   VkQueryPool p[4];
   for (int i = 0; i < 4; i++)
      CHECK(vkCreateQueryPool(dev, &(VkQueryPoolCreateInfo){ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
         .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = i == 3 ? BIG : SMALL }, NULL, &p[i]));
   uint32_t next[4] = { 0, 0, 0, 0 };
   uint32_t big_hi = 4500; /* queries of the big pool from 4,500 on are in its second heap */

   VkBuffer copybuf; CHECK(vkCreateBuffer(dev, &(VkBufferCreateInfo){ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = SMALL * 16,
      .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT }, NULL, &copybuf));
   VkMemoryRequirements bmr; vkGetBufferMemoryRequirements(dev, copybuf, &bmr);
   mt = 0; while (!(bmr.memoryTypeBits & (1u << mt)) || !(mp.memoryTypes[mt].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
                  !(mp.memoryTypes[mt].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) mt++;
   VkDeviceMemory bmem; CHECK(vkAllocateMemory(dev, &(VkMemoryAllocateInfo){ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = bmr.size, .memoryTypeIndex = mt }, NULL, &bmem));
   CHECK(vkBindBufferMemory(dev, copybuf, bmem, 0));

   VkCommandPool cp; CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }, NULL, &cp));
   CHECK(vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .commandBufferCount = 1 }, &cb));
   CHECK(vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }));
   for (int i = 0; i < 4; i++) vkCmdResetQueryPool(cb, p[i], 0, i == 3 ? BIG : SMALL);
   vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){ VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &(VkImageMemoryBarrier2){ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
         .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2 } } });

   VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
   VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { SIZE, SIZE } }, .layerCount = 1,
      .colorAttachmentCount = 1, .pColorAttachments = &att };
   VkViewport vp = { 0, 0, SIZE, SIZE, 0, 1 };
   VkRect2D sc = { { 0, 0 }, { SIZE, SIZE } };
#define BEGIN(mask) do { ri.viewMask = (mask); vkCmdBeginRendering(cb, &ri); \
      vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe[(mask) != 0]); \
      vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc); } while (0)
#define DRAW() vkCmdDraw(cb, 3, 1, 0, 0)

   write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[0], next[0]++, 1, "before the passes");

   /* Pass A: timestamps before the first draw, then after each of six draws, in four pools
    * (five heap ranges) and six stages. */
   static const VkPipelineStageFlags2 stages[6] = {
      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT };
   BEGIN(0);
   write_ts(VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, p[0], next[0]++, 1, "pass A, before any draw");
   write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[3], big_hi++, 1, "pass A, before any draw (2nd heap)");
   for (int d = 0; d < 6; d++) {
      DRAW();
      for (int k = 0; k < 5; k++) {
         VkPipelineStageFlags2 s = stages[(d + k) % 6];
         if (k < 3) write_ts(s, p[k], next[k]++, 1, "pass A, after a draw");
         else if (k == 3) write_ts(s, p[3], next[3]++, 1, "pass A, after a draw (big pool, 1st heap)");
         else write_ts(s, p[3], big_hi++, 1, "pass A, after a draw (big pool, 2nd heap)");
      }
   }
   vkCmdEndRendering(cb);
   write_ts(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, p[1], next[1]++, 1, "between passes");

   /* Pass B: no draw at all. */
   BEGIN(0);
   write_ts(VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, p[0], next[0]++, 1, "pass B, no draw");
   write_ts(VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, p[1], next[1]++, 1, "pass B, no draw");
   write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[3], big_hi++, 1, "pass B, no draw (2nd heap)");
   vkCmdEndRendering(cb);

   /* Pass C: 70 timestamps, each after a draw, in one pool. */
   BEGIN(0);
   for (int i = 0; i < 70; i++) {
      DRAW();
      write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[2], next[2]++, 1, "pass C, 70 after draws");
   }
   vkCmdEndRendering(cb);

   /* Pass D: multiview, two views; each timestamp takes two queries. */
   BEGIN(0x3);
   write_ts(VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, p[1], next[1], 2, "pass D (multiview), before any draw"); next[1] += 2;
   DRAW();
   write_ts(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, p[1], next[1], 2, "pass D (multiview), after a draw"); next[1] += 2;
   DRAW();
   write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[3], next[3], 2, "pass D (multiview), after a draw (big pool)"); next[3] += 2;
   vkCmdEndRendering(cb);

   write_ts(VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, p[0], next[0]++, 1, "after the passes");

   /* Copy pool 2's results (pass A and C timestamps) in the same command buffer. */
   vkCmdCopyQueryPoolResults(cb, p[2], 0, next[2], copybuf, 0, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
   CHECK(vkEndCommandBuffer(cb));
   CHECK(vkQueueSubmit(q, 1, &(VkSubmitInfo){ VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb }, VK_NULL_HANDLE));
   CHECK(vkQueueWaitIdle(q));

   uint32_t zero = 0, unavailable = 0, decreasing = 0, copy_bad = 0;
   uint64_t prev = 0;
   const char *last_where = "";
   for (uint32_t i = 0; i < nts; i++) {
      uint64_t r[4][2];
      CHECK(vkGetQueryPoolResults(dev, ts[i].pool, ts[i].query, ts[i].views, sizeof(r), r, 16,
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));
      for (uint32_t v = 0; v < ts[i].views; v++)
         if (!r[v][1]) { if (unavailable++ < 5) printf("unavailable: #%u view %u (%s)\n", i, v, ts[i].where); }
      if (!r[0][0]) {
         if (zero++ < 10) printf("zero: #%u (%s)\n", i, ts[i].where);
         continue;
      }
      if (r[0][0] < prev && decreasing++ < 10)
         printf("decreasing: #%u (%s) = %llu < %llu (%s)\n", i, ts[i].where, (unsigned long long)r[0][0], (unsigned long long)prev, last_where);
      prev = r[0][0];
      last_where = ts[i].where;
   }
   uint64_t g[SMALL][2], *c;
   CHECK(vkGetQueryPoolResults(dev, p[2], 0, next[2], sizeof(g), g, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));
   CHECK(vkMapMemory(dev, bmem, 0, VK_WHOLE_SIZE, 0, (void **)&c));
   for (uint32_t i = 0; i < next[2]; i++)
      if (c[2 * i] != g[i][0] || c[2 * i + 1] != 1) { if (copy_bad++ < 5) printf("copy differs: pool 2 query %u: %llu (avail %llu) vs %llu\n", i,
         (unsigned long long)c[2 * i], (unsigned long long)c[2 * i + 1], (unsigned long long)g[i][0]); }
   uint32_t bad = zero + unavailable + decreasing + copy_bad;
   printf("%s: %u timestamps (%u in render passes): %u zero, %u unavailable, %u decreasing, %u copied wrong\n",
          bad ? "FAIL" : "PASS", nts, nts - 3, zero, unavailable, decreasing, copy_bad);
   return bad != 0;
}
