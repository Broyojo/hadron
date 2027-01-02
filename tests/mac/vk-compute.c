/* Run one compute shader through a Vulkan driver loaded directly, for the tests beside this file.
 *
 *   vk-compute <driver dylib> <shader.spv> [<words file>]
 *
 * Binding 0 is a storage buffer of 4096 words: the words of the file, then zeros. Without a file
 * the pipeline is only created. Prints "pipeline <VkResult> <ms>", then the buffer as hexadecimal
 * words, one line for each 64. Exit 0 if everything returned VK_SUCCESS.
 * VK_COMPUTE_GROUPS=n dispatches n workgroups and VK_COMPUTE_REPEAT=n submits n times; "submit <ms>" is
 * then the fastest submission, from submit to idle. VK_KHR_shader_float_controls2 is enabled if the
 * driver has it; VK_COMPUTE_FLOAT_CONTROLS2=1 makes it an error if not. This program does not watch the
 * GPU: start it through scripts/gpu-tripwire, as vk_guard.py does.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#define WORDS 4096
#define CHECK(x) do { VkResult r_ = (x); if (r_) { printf("%s -> %d\n", #x, r_); return 1; } } while (0)
#define GET(n) PFN_##n n = (PFN_##n)gipa(inst, #n)

static double now_ms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s driver shader.spv [words]\n", argv[0]); return 2; }
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { puts(dlerror()); return 2; }
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
    FILE *f = fopen(argv[2], "rb");
    if (!f) { perror(argv[2]); return 2; }
    fseek(f, 0, SEEK_END); size_t size = ftell(f); rewind(f);
    uint32_t *code = malloc(size); fread(code, 1, size, f); fclose(f);

    VkInstance inst = NULL;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    CHECK(create(&(VkInstanceCreateInfo){VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}, NULL, &inst));
    GET(vkEnumeratePhysicalDevices); GET(vkCreateDevice); GET(vkGetDeviceQueue);
    GET(vkGetPhysicalDeviceMemoryProperties); GET(vkGetPhysicalDeviceFeatures2);
    GET(vkEnumerateDeviceExtensionProperties); GET(vkCmdPipelineBarrier);
    GET(vkCreateShaderModule); GET(vkCreateDescriptorSetLayout); GET(vkCreatePipelineLayout);
    GET(vkCreateComputePipelines); GET(vkCreateBuffer); GET(vkGetBufferMemoryRequirements);
    GET(vkAllocateMemory); GET(vkBindBufferMemory); GET(vkMapMemory); GET(vkCreateDescriptorPool);
    GET(vkAllocateDescriptorSets); GET(vkUpdateDescriptorSets); GET(vkCreateCommandPool);
    GET(vkAllocateCommandBuffers); GET(vkBeginCommandBuffer); GET(vkCmdBindPipeline);
    GET(vkCmdBindDescriptorSets); GET(vkCmdDispatch); GET(vkEndCommandBuffer); GET(vkQueueSubmit);
    GET(vkQueueWaitIdle); GET(vkDestroyDevice); GET(vkDestroyInstance);

    uint32_t count = 1; VkPhysicalDevice pd;
    vkEnumeratePhysicalDevices(inst, &count, &pd);
    if (!count) { puts("no device"); return 1; }
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    VkPhysicalDeviceShaderFloatControls2FeaturesKHR fc2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR};
    const char *fc2_name = VK_KHR_SHADER_FLOAT_CONTROLS_2_EXTENSION_NAME;
    uint32_t n_ext = 0, has_fc2 = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &n_ext, NULL));
    VkExtensionProperties *ext = calloc(n_ext, sizeof(*ext));
    CHECK(vkEnumerateDeviceExtensionProperties(pd, NULL, &n_ext, ext));
    for (uint32_t i = 0; i < n_ext; i++) has_fc2 |= !strcmp(ext[i].extensionName, fc2_name);
    if (has_fc2) f12.pNext = &fc2;
    vkGetPhysicalDeviceFeatures2(pd, &features);
    if (getenv("VK_COMPUTE_FLOAT_CONTROLS2") && !fc2.shaderFloatControls2) { puts("no shaderFloatControls2"); return 1; }
    features.features.robustBufferAccess = VK_FALSE;
    float prio = 1;
    VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &(VkDeviceCreateInfo){VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &q,
        .enabledExtensionCount = has_fc2, .ppEnabledExtensionNames = &fc2_name}, NULL, &dev));
    VkQueue queue; vkGetDeviceQueue(dev, 0, 0, &queue);

    VkShaderModule mod;
    CHECK(vkCreateShaderModule(dev, &(VkShaderModuleCreateInfo){VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size, .pCode = code}, NULL, &mod));
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &(VkDescriptorSetLayoutCreateInfo){
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b}, NULL, &set_layout));
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &set_layout}, NULL, &layout));
    VkComputePipelineCreateInfo cp = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = mod, .pName = "main"}, .layout = layout};
    VkPipeline pipe;
    double t = now_ms();
    VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, NULL, &pipe);
    printf("pipeline %d %.1f\n", r, now_ms() - t);
    fflush(stdout);
    if (r || argc < 4) return r != 0;

    VkBuffer buf; VkMemoryRequirements req; VkPhysicalDeviceMemoryProperties props; VkDeviceMemory mem;
    CHECK(vkCreateBuffer(dev, &(VkBufferCreateInfo){VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = WORDS * 4,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT}, NULL, &buf));
    vkGetBufferMemoryRequirements(dev, buf, &req);
    vkGetPhysicalDeviceMemoryProperties(pd, &props);
    uint32_t type = 0, want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (!(req.memoryTypeBits >> type & 1) || (props.memoryTypes[type].propertyFlags & want) != want)
        if (++type == props.memoryTypeCount) { puts("no host visible memory"); return 1; }
    CHECK(vkAllocateMemory(dev, &(VkMemoryAllocateInfo){VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = type}, NULL, &mem));
    CHECK(vkBindBufferMemory(dev, buf, mem, 0));
    uint32_t *words; CHECK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)&words));
    memset(words, 0, WORDS * 4);
    f = fopen(argv[3], "rb");
    if (!f) { perror(argv[3]); return 2; }
    fread(words, 4, WORDS, f); fclose(f);

    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPool pool; VkDescriptorSet set;
    CHECK(vkCreateDescriptorPool(dev, &(VkDescriptorPoolCreateInfo){VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps}, NULL, &pool));
    CHECK(vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &set_layout}, &set));
    vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &(VkDescriptorBufferInfo){buf, 0, VK_WHOLE_SIZE}}, 0, NULL);
    VkCommandPool cpool; VkCommandBuffer cmd;
    CHECK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}, NULL, &cpool));
    CHECK(vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = cpool, .commandBufferCount = 1}, &cmd));
    CHECK(vkBeginCommandBuffer(cmd, &(VkCommandBufferBeginInfo){VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cmd, getenv("VK_COMPUTE_GROUPS") ? atoi(getenv("VK_COMPUTE_GROUPS")) : 1, 1, 1);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &(VkMemoryBarrier){VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT}, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    int repeat = getenv("VK_COMPUTE_REPEAT") ? atoi(getenv("VK_COMPUTE_REPEAT")) : 0;
    double best = 1e9;
    for (int i = 0; i < (repeat ? repeat : 1); i++) {
        t = now_ms();
        CHECK(vkQueueSubmit(queue, 1, &(VkSubmitInfo){VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
            .pCommandBuffers = &cmd}, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
        if (now_ms() - t < best) best = now_ms() - t;
    }
    if (repeat) printf("submit %.3f\n", best);
    for (int i = 0; i < WORDS; i++) printf("%08x%c", words[i], i % 64 == 63 ? '\n' : ' ');
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    return 0;
}
