// Creates more timestamp query pools than Metal allows counter heaps in one process (32), writes a
// timestamp into every query of every pool in one command buffer, and checks that all results are
// available, non-zero and non-decreasing in submission order. A driver that gives each pool its own
// counter heap fails at pool 33 with VK_ERROR_OUT_OF_DEVICE_MEMORY; Windows drivers have no such limit.
// Build: cc -O2 vk-many-timestamp-pools.c -o vk-many-timestamp-pools -lvulkan (with the loader on the path)
// Usage: vk-many-timestamp-pools [POOLS [QUERIES_PER_POOL]]   (default 100 pools of 70 queries)
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("FAIL: %s = %d (line %d)\n", #x, r_, __LINE__); return 1; } } while (0)

int main(int argc, char **argv)
{
   uint32_t npools = argc > 1 ? atoi(argv[1]) : 100, nq = argc > 2 ? atoi(argv[2]) : 70;
   VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
      .enabledExtensionCount = 1, .ppEnabledExtensionNames = (const char *[]){ "VK_KHR_portability_enumeration" },
      .pApplicationInfo = &(VkApplicationInfo){ VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 } };
   VkInstance inst; CHECK(vkCreateInstance(&ici, NULL, &inst));
   uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
   if (!n) { printf("FAIL: no device\n"); return 1; }
   VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(pd, &props);
   printf("%s, timestampPeriod %.3f ns\n", props.deviceName, props.limits.timestampPeriod);
   float prio = 1;
   VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &(VkDeviceQueueCreateInfo){ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio } };
   VkDevice dev; CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
   VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);

   VkQueryPool *pools = calloc(npools, sizeof(*pools));
   for (uint32_t p = 0; p < npools; p++) {
      VkQueryPoolCreateInfo qci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = nq };
      VkResult r = vkCreateQueryPool(dev, &qci, NULL, &pools[p]);
      if (r != VK_SUCCESS) { printf("FAIL: vkCreateQueryPool %u of %u = %d\n", p + 1, npools, r); return 1; }
   }
   /* Destroy and recreate a few, so that freed entries are reused. */
   for (uint32_t p = 0; p < npools; p += 7) {
      vkDestroyQueryPool(dev, pools[p], NULL);
      VkQueryPoolCreateInfo qci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = nq };
      CHECK(vkCreateQueryPool(dev, &qci, NULL, &pools[p]));
   }

   VkCommandPool cp; CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }, NULL, &cp));
   VkCommandBuffer cb; CHECK(vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .commandBufferCount = 1 }, &cb));
   CHECK(vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }));
   for (uint32_t p = 0; p < npools; p++) vkCmdResetQueryPool(cb, pools[p], 0, nq);
   for (uint32_t p = 0; p < npools; p++)
      for (uint32_t i = 0; i < nq; i++)
         vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pools[p], i);
   CHECK(vkEndCommandBuffer(cb));
   CHECK(vkQueueSubmit(q, 1, &(VkSubmitInfo){ VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb }, VK_NULL_HANDLE));
   CHECK(vkQueueWaitIdle(q));

   uint64_t *res = calloc(nq, sizeof(uint64_t)), prev = 0;
   uint32_t bad = 0;
   for (uint32_t p = 0; p < npools; p++) {
      CHECK(vkGetQueryPoolResults(dev, pools[p], 0, nq, nq * 8, res, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
      for (uint32_t i = 0; i < nq; i++) {
         if (res[i] == 0 || res[i] < prev) {
            if (bad++ < 5) printf("bad: pool %u query %u = %llu (previous %llu)\n", p, i, (unsigned long long)res[i], (unsigned long long)prev);
         }
         prev = res[i];
      }
   }
   printf("%s: %u pools x %u queries, %u bad\n", bad ? "FAIL" : "PASS", npools, nq, bad);
   return bad != 0;
}
