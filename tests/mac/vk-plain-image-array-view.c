/* Shaders whose image type and the image view bound to it differ in having layers. Vulkan asks
 * only that the dimension match (VUID-vkCmdDispatch-viewType-07752), so a plain 2D image in a
 * shader may be given a 2D_ARRAY view, a 2D array image a 2D view, and a cube image a CUBE_ARRAY
 * view. Metal needs the two to match exactly, and a mismatch there reads another texture:
 * Subnautica 2's tonemapper, sampling a 2D_ARRAY view of its scene colour as a plain 2D image,
 * drew the frame from an unrelated render target.
 *
 * One cube-compatible 4x4 r32ui image with 6 layers holds layer * 100 + texel index in each layer.
 * A compute shader reads it through a 2D_ARRAY view of layer 1 as a plain sampled and a plain
 * storage image (texelFetch, textureLod, imageLoad and their sizes), through a 2D view of layer 2
 * as an array image, and through a CUBE_ARRAY view of all six layers as a plain cube.
 * Runs on the first Vulkan device; VK_DRIVER_FILES picks the driver.
 * tests/mac/vk-plain-image-array-view.sh writes the shader, builds this and runs it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

static const uint32_t cs_spv[] =
#include "vk-plain-image-array-view.comp.inc"
;

#define SIZE 4
#define LAYERS 6
#define RESULTS 73
#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { \
    fprintf( stderr, "%s:%d: %s failed: %d\n", __FILE__, __LINE__, #x, r_ ); exit( 2 ); } } while (0)

static VkDevice device;
static VkPhysicalDevice physical;

static uint32_t memory_type( uint32_t bits, VkMemoryPropertyFlags flags )
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties( physical, &props );
    for (uint32_t i = 0; i < props.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf( stderr, "no memory type\n" );
    exit( 2 );
}

static VkDeviceMemory allocate( VkMemoryRequirements req, VkMemoryPropertyFlags flags )
{
    VkMemoryAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type( req.memoryTypeBits, flags ),
    };
    VkDeviceMemory memory;
    CHECK( vkAllocateMemory( device, &alloc, NULL, &memory ) );
    return memory;
}

static VkBuffer create_buffer( VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceMemory *memory,
                               void **map )
{
    VkBufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
    };
    VkBuffer buffer;
    CHECK( vkCreateBuffer( device, &info, NULL, &buffer ) );
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements( device, buffer, &req );
    *memory = allocate( req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
    CHECK( vkBindBufferMemory( device, buffer, *memory, 0 ) );
    CHECK( vkMapMemory( device, *memory, 0, VK_WHOLE_SIZE, 0, map ) );
    return buffer;
}

static VkImageView create_view( VkImage image, VkImageViewType type, uint32_t layer, uint32_t count )
{
    VkImageViewCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = type,
        .format = VK_FORMAT_R32_UINT,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, count},
    };
    VkImageView view;
    CHECK( vkCreateImageView( device, &info, NULL, &view ) );
    return view;
}

int main( void )
{
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = (const char *[]){VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME},
    };
    VkInstance instance;
    CHECK( vkCreateInstance( &instance_info, NULL, &instance ) );
    uint32_t count = 1;
    vkEnumeratePhysicalDevices( instance, &count, &physical );
    if (!count) { fprintf( stderr, "no Vulkan device\n" ); return 2; }

    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures( physical, &features );
    if (!features.imageCubeArray) {
        printf( "imageCubeArray not supported\n" );
        return 77;
    }

    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties( physical, NULL, &ext_count, NULL );
    VkExtensionProperties *exts = calloc( ext_count, sizeof(*exts) );
    vkEnumerateDeviceExtensionProperties( physical, NULL, &ext_count, exts );
    const char *names[1];
    uint32_t name_count = 0;
    for (uint32_t i = 0; i < ext_count; i++)
        if (!strcmp( exts[i].extensionName, "VK_KHR_portability_subset" ))
            names[name_count++] = "VK_KHR_portability_subset";
    free( exts );

    float priority = 1;
    VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority,
    };
    VkPhysicalDeviceFeatures enable = {.imageCubeArray = VK_TRUE};
    VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pEnabledFeatures = &enable,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names,
    };
    CHECK( vkCreateDevice( physical, &device_info, NULL, &device ) );
    VkQueue queue;
    vkGetDeviceQueue( device, 0, 0, &queue );

    /* The image, its contents in a staging buffer, and the results buffer. */
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
        .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32_UINT, .extent = {SIZE, SIZE, 1},
        .mipLevels = 1, .arrayLayers = LAYERS, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    };
    VkImage image;
    CHECK( vkCreateImage( device, &image_info, NULL, &image ) );
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements( device, image, &req );
    VkDeviceMemory image_memory = allocate( req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
    CHECK( vkBindImageMemory( device, image, image_memory, 0 ) );

    VkDeviceMemory staging_memory, out_memory;
    uint32_t *staging, *result;
    VkBuffer staging_buffer = create_buffer( SIZE * SIZE * LAYERS * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                             &staging_memory, (void **)&staging );
    for (uint32_t i = 0; i < SIZE * SIZE * LAYERS; i++)
        staging[i] = (i / (SIZE * SIZE)) * 100 + i % (SIZE * SIZE);
    VkBuffer out = create_buffer( RESULTS * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &out_memory,
                                  (void **)&result );
    memset( result, 0xff, RESULTS * 4 );

    VkImageView plain_on_array = create_view( image, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, 1 );
    VkImageView array_on_plain = create_view( image, VK_IMAGE_VIEW_TYPE_2D, 2, 1 );
    VkImageView cube_array = create_view( image, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 0, LAYERS );

    VkSamplerCreateInfo sampler_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    VkSampler sampler;
    CHECK( vkCreateSampler( device, &sampler_info, NULL, &sampler ) );

    /* The pipeline and its descriptors. */
    VkDescriptorSetLayoutBinding bindings[5] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
    };
    VkDescriptorSetLayoutCreateInfo set_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 5, .pBindings = bindings,
    };
    VkDescriptorSetLayout set_layout;
    CHECK( vkCreateDescriptorSetLayout( device, &set_layout_info, NULL, &set_layout ) );
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout,
    };
    VkPipelineLayout layout;
    CHECK( vkCreatePipelineLayout( device, &layout_info, NULL, &layout ) );
    VkShaderModuleCreateInfo module_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(cs_spv), .pCode = cs_spv,
    };
    VkShaderModule module;
    CHECK( vkCreateShaderModule( device, &module_info, NULL, &module ) );
    VkComputePipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
        .layout = layout,
    };
    VkPipeline pipeline;
    CHECK( vkCreateComputePipelines( device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline ) );

    VkDescriptorPoolSize sizes[3] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 3, .pPoolSizes = sizes,
    };
    VkDescriptorPool pool;
    CHECK( vkCreateDescriptorPool( device, &pool_info, NULL, &pool ) );
    VkDescriptorSetAllocateInfo set_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout,
    };
    VkDescriptorSet set;
    CHECK( vkAllocateDescriptorSets( device, &set_info, &set ) );
    VkDescriptorImageInfo images[4] = {
        {sampler, plain_on_array, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, plain_on_array, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, array_on_plain, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, cube_array, VK_IMAGE_LAYOUT_GENERAL},
    };
    VkDescriptorBufferInfo ssbo = {out, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[5];
    for (uint32_t i = 0; i < 5; i++) {
        writes[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i,
            .descriptorCount = 1, .descriptorType = bindings[i].descriptorType,
        };
        if (i < 4) writes[i].pImageInfo = &images[i];
        else writes[i].pBufferInfo = &ssbo;
    }
    vkUpdateDescriptorSets( device, 5, writes, 0, NULL );

    /* Upload, dispatch, read back. */
    VkCommandPoolCreateInfo cmd_pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0,
    };
    VkCommandPool cmd_pool;
    CHECK( vkCreateCommandPool( device, &cmd_pool_info, NULL, &cmd_pool ) );
    VkCommandBufferAllocateInfo cmd_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VkCommandBuffer cmd;
    CHECK( vkAllocateCommandBuffers( device, &cmd_info, &cmd ) );
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK( vkBeginCommandBuffer( cmd, &begin ) );
    VkImageMemoryBarrier to_general = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, LAYERS},
    };
    vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          0, NULL, 0, NULL, 1, &to_general );
    VkBufferImageCopy copy = {
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, LAYERS}, .imageExtent = {SIZE, SIZE, 1},
    };
    vkCmdCopyBufferToImage( cmd, staging_buffer, image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy );
    VkMemoryBarrier uploaded = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                          1, &uploaded, 0, NULL, 0, NULL );
    vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline );
    vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL );
    vkCmdDispatch( cmd, 1, 1, 1 );
    VkMemoryBarrier written = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                          1, &written, 0, NULL, 0, NULL );
    CHECK( vkEndCommandBuffer( cmd ) );
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd,
    };
    CHECK( vkQueueSubmit( queue, 1, &submit, VK_NULL_HANDLE ) );
    CHECK( vkQueueWaitIdle( queue ) );

    /* Layer 1 through the 2D_ARRAY view, layer 2 through the 2D view. The cube direction
     * (-1, -0.25, 0.25) lands on face -X (layer 1) at texel (2, 2). */
    struct { const char *what; uint32_t first, count, expect, step; } checks[] = {
        {"plain sampler2D on a 2D_ARRAY view, texelFetch", 0, 16, 100, 1},
        {"plain image2D on a 2D_ARRAY view, imageLoad", 16, 16, 100, 1},
        {"sampler2DArray on a 2D view, texelFetch", 32, 16, 200, 1},
        {"plain sampler2D on a 2D_ARRAY view, textureLod", 48, 16, 100, 1},
        {"textureSize of the plain sampler2D", 64, 2, SIZE, 0},
        {"imageSize of the plain image2D", 66, 2, SIZE, 0},
        {"textureSize of the sampler2DArray", 68, 2, SIZE, 0},
        {"layers of the sampler2DArray", 70, 1, 1, 0},
        {"samplerCube on a CUBE_ARRAY view", 71, 1, 110, 0},
        {"textureSize of the samplerCube", 72, 1, SIZE, 0},
    };
    int failed = 0;
    for (size_t c = 0; c < sizeof(checks) / sizeof(checks[0]); c++) {
        int bad = 0;
        for (uint32_t i = 0; i < checks[c].count; i++) {
            uint32_t expect = checks[c].expect + i * checks[c].step;
            if (result[checks[c].first + i] != expect) {
                if (!bad) printf( "  %s: [%u] is %u, expected %u\n", checks[c].what, i,
                                  result[checks[c].first + i], expect );
                bad = 1;
            }
        }
        if (!bad) printf( "  %s: ok\n", checks[c].what );
        failed |= bad;
    }

    vkDestroyCommandPool( device, cmd_pool, NULL );
    vkDestroyDescriptorPool( device, pool, NULL );
    vkDestroyPipeline( device, pipeline, NULL );
    vkDestroyShaderModule( device, module, NULL );
    vkDestroyPipelineLayout( device, layout, NULL );
    vkDestroyDescriptorSetLayout( device, set_layout, NULL );
    vkDestroySampler( device, sampler, NULL );
    vkDestroyImageView( device, plain_on_array, NULL );
    vkDestroyImageView( device, array_on_plain, NULL );
    vkDestroyImageView( device, cube_array, NULL );
    vkDestroyImage( device, image, NULL );
    vkDestroyBuffer( device, staging_buffer, NULL );
    vkDestroyBuffer( device, out, NULL );
    vkFreeMemory( device, image_memory, NULL );
    vkFreeMemory( device, staging_memory, NULL );
    vkFreeMemory( device, out_memory, NULL );
    vkDestroyDevice( device, NULL );
    vkDestroyInstance( instance, NULL );
    printf( "%s\n", failed ? "FAIL" : "PASS" );
    return failed;
}
