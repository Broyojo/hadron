// Timestamps written in one command buffer and copied, reset or rewritten by later command buffers
// of the same submission. KosmicKrisp resolves Metal's timestamp counters into the query pool after
// the command buffers that wrote them; this checks that a copy in a later command buffer sees the
// values, and that a reset and rewrite in a later command buffer is not overwritten by them.
//   copy:    A writes queries 0-63; B copies 32-63 (WAIT_BIT); all must be non-zero and match A's.
//   rewrite: A writes 0-63; C resets 0-31 and writes them again; afterwards 0-31 must be later than
//            A's 32-63, since C ran after A.
//   both:    A, B and C in one submission, then D copies 0-63 in its own command buffer.
//   order:   8 command buffers each fill a 64 MB buffer and then write a bottom-of-pipe timestamp;
//            the values must not decrease (each comes after all earlier commands).
// Build: cc -O2 vk-timestamp-resolve-order.c -o vk-timestamp-resolve-order -lvulkan
// Usage: vk-timestamp-resolve-order [ITERATIONS]   (default 50)
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("FAIL: %s = %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)
#define NQ 64

static VkDevice dev;
static VkQueue q;
static VkCommandPool cp;
static VkQueryPool pool;
static VkBuffer buf, big;
static uint64_t *map;

static VkCommandBuffer begin(void)
{
   VkCommandBuffer cb;
   CHECK(vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .commandBufferCount = 1 }, &cb));
   CHECK(vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }));
   return cb;
}

static void barrier(VkCommandBuffer cb)
{
   VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
   vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void submit(VkCommandBuffer *cbs, uint32_t n)
{
   for (uint32_t i = 0; i < n; i++) CHECK(vkEndCommandBuffer(cbs[i]));
   CHECK(vkQueueSubmit(q, 1, &(VkSubmitInfo){ VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = n, .pCommandBuffers = cbs }, VK_NULL_HANDLE));
   CHECK(vkQueueWaitIdle(q));
   vkFreeCommandBuffers(dev, cp, n, cbs);
}

static VkCommandBuffer write_all(void)
{
   VkCommandBuffer a = begin();
   vkCmdResetQueryPool(a, pool, 0, NQ);
   for (uint32_t i = 0; i < NQ; i++) vkCmdWriteTimestamp(a, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, i);
   return a;
}

static VkCommandBuffer copy(uint32_t first, uint32_t count, uint32_t slot)
{
   VkCommandBuffer b = begin();
   barrier(b);
   vkCmdCopyQueryPoolResults(b, pool, first, count, buf, slot * NQ * 8 + first * 8, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
   return b;
}

static VkCommandBuffer rewrite_low(void)
{
   VkCommandBuffer c = begin();
   barrier(c);
   vkCmdResetQueryPool(c, pool, 0, NQ / 2);
   for (uint32_t i = 0; i < NQ / 2; i++) vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, i);
   return c;
}

static VkCommandBuffer fill_then_timestamp(uint32_t query)
{
   VkCommandBuffer c = begin();
   vkCmdFillBuffer(c, big, 0, VK_WHOLE_SIZE, query);
   vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
   return c;
}

static int results(uint64_t *res)
{
   return vkGetQueryPoolResults(dev, pool, 0, NQ, NQ * 8, res, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS;
}

int main(int argc, char **argv)
{
   int iterations = argc > 1 ? atoi(argv[1]) : 50;
   VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
      .enabledExtensionCount = 1, .ppEnabledExtensionNames = (const char *[]){ "VK_KHR_portability_enumeration" },
      .pApplicationInfo = &(VkApplicationInfo){ VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 } };
   VkInstance inst; CHECK(vkCreateInstance(&ici, NULL, &inst));
   uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
   if (!n) { printf("FAIL: no device\n"); return 1; }
   float prio = 1;
   VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &(VkDeviceQueueCreateInfo){ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio } };
   CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
   vkGetDeviceQueue(dev, 0, 0, &q);
   CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }, NULL, &cp));
   CHECK(vkCreateQueryPool(dev, &(VkQueryPoolCreateInfo){ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = NQ }, NULL, &pool));

   CHECK(vkCreateBuffer(dev, &(VkBufferCreateInfo){ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * NQ * 8, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT }, NULL, &buf));
   VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, buf, &mr);
   VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
   uint32_t type = 0;
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { type = i; break; }
   VkDeviceMemory mem; CHECK(vkAllocateMemory(dev, &(VkMemoryAllocateInfo){ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = type }, NULL, &mem));
   CHECK(vkBindBufferMemory(dev, buf, mem, 0));
   CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)&map));

   CHECK(vkCreateBuffer(dev, &(VkBufferCreateInfo){ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64 << 20, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT }, NULL, &big));
   vkGetBufferMemoryRequirements(dev, big, &mr);
   uint32_t dtype = 0;
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { dtype = i; break; }
   VkDeviceMemory bigmem; CHECK(vkAllocateMemory(dev, &(VkMemoryAllocateInfo){ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = dtype }, NULL, &bigmem));
   CHECK(vkBindBufferMemory(dev, big, bigmem, 0));

   uint64_t res[NQ];
   int bad[4] = { 0 };
   for (int it = 0; it < iterations; it++) {
      /* copy */
      memset(map, 0, 2 * NQ * 8);
      VkCommandBuffer s1[2] = { write_all(), copy(NQ / 2, NQ / 2, 0) };
      submit(s1, 2);
      if (!results(res)) bad[0]++;
      else for (uint32_t i = NQ / 2; i < NQ; i++) if (map[i] == 0 || map[i] != res[i]) { if (!bad[0]++) printf("copy: query %u copied %llu, pool %llu\n", i, (unsigned long long)map[i], (unsigned long long)res[i]); break; }

      /* rewrite */
      VkCommandBuffer s2[2] = { write_all(), rewrite_low() };
      submit(s2, 2);
      if (!results(res)) bad[1]++;
      else for (uint32_t i = 0; i < NQ / 2; i++) if (res[i] == 0 || res[i] < res[NQ - 1]) { if (!bad[1]++) printf("rewrite: query %u = %llu, before query %u = %llu\n", i, (unsigned long long)res[i], NQ - 1, (unsigned long long)res[NQ - 1]); break; }

      /* both, then a copy of everything in its own command buffer */
      memset(map, 0, 2 * NQ * 8);
      VkCommandBuffer s3[4] = { write_all(), copy(NQ / 2, NQ / 2, 0), rewrite_low(), copy(0, NQ, 1) };
      submit(s3, 4);
      if (!results(res)) bad[2]++;
      else {
         uint64_t *late = map + NQ;
         for (uint32_t i = 0; i < NQ; i++) {
            int wrong = late[i] == 0 || late[i] != res[i] || (i < NQ / 2 && res[i] < res[NQ - 1]) || (i >= NQ / 2 && map[i] != res[i]);
            if (wrong) { if (!bad[2]++) printf("both: query %u copied %llu then %llu, pool %llu\n", i, (unsigned long long)map[i], (unsigned long long)late[i], (unsigned long long)res[i]); break; }
         }
      }
   }
   for (int it = 0; it < iterations; it++) {
      VkCommandBuffer r = begin();
      vkCmdResetQueryPool(r, pool, 0, NQ);
      VkCommandBuffer s4[9] = { r };
      for (uint32_t i = 0; i < 8; i++) s4[1 + i] = fill_then_timestamp(i);
      submit(s4, 9);
      if (vkGetQueryPoolResults(dev, pool, 0, 8, 8 * 8, res, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS) { if (!bad[3]++) printf("order: results not available\n"); continue; }
      for (uint32_t i = 1; i < 8; i++)
         if (res[i] == 0 || res[i] < res[i - 1]) { if (!bad[3]++) printf("order: query %u = %llu after query %u = %llu\n", i, (unsigned long long)res[i], i - 1, (unsigned long long)res[i - 1]); break; }
   }
   int fail = bad[0] || bad[1] || bad[2] || bad[3];
   printf("%s: %d iterations; copy %d bad, rewrite %d bad, both %d bad, order %d bad\n", fail ? "FAIL" : "PASS", iterations, bad[0], bad[1], bad[2], bad[3]);
   return fail;
}
