/* What a Vulkan swapchain's presents return, five with its window hidden and five shown (findings
 * #98: Subnautica 2's vkd3d-proton recreated its swapchain on every present). Prints the surface's
 * capabilities and each result. A program that is not DPI-aware gets a window Wine scales, at
 * Hadron's default 192 DPI, and presenting at the extent the capabilities give should still not
 * answer VK_SUBOPTIMAL_KHR. VKH_DPI_AWARE=1 makes the program DPI-aware first, VKH_HOLD=N keeps
 * the window N seconds at the end.
 * Usage: vk-hidden-swapchain.exe [log file]
 * Build: x86_64-w64-mingw32-clang -O1 -I<Vulkan headers> vk-hidden-swapchain.c -o vk-hidden-swapchain.exe */
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#define _WIN32_WINNT 0x0A00
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <vulkan/vulkan.h>

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkDevice dev;
#define IFN(name) PFN_##name name = (PFN_##name)gipa( inst, #name )

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static int failed;

static void caps_line( const char *when, VkPhysicalDevice pd, VkSurfaceKHR surface )
{
    IFN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    VkSurfaceCapabilitiesKHR c;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR( pd, surface, &c );
    printf( "%s: current %ux%u, min %ux%u, max %ux%u\n", when, c.currentExtent.width, c.currentExtent.height,
            c.minImageExtent.width, c.minImageExtent.height, c.maxImageExtent.width, c.maxImageExtent.height );
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { 0, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, NULL, NULL, NULL, "vkhidden" };
    const char *iext[] = { "VK_KHR_surface", "VK_KHR_win32_surface" }, *dext[] = { "VK_KHR_swapchain" };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "vk-hidden-swapchain", 1, NULL, 0, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 2, iext };
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 1, dext, NULL };
    VkWin32SurfaceCreateInfoKHR sci = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
    VkSurfaceCapabilitiesKHR caps;
    VkPhysicalDevice pd;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSemaphore acquired, rendered;
    VkFence fence;
    VkImage images[8];
    uint32_t count = 1, n, pass, frame, index;
    HMODULE vulkan;
    HWND hwnd;

    if (argc > 1 && !freopen( argv[1], "w", stdout )) return 2;
    /* VKH_DPI_AWARE=1: run as most games do, per-monitor DPI aware. */
    if (getenv( "VKH_DPI_AWARE" ) && !SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ))
        printf( "SetProcessDpiAwarenessContext failed\n" );
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (!(vulkan = LoadLibraryA( "vulkan-1.dll" ))) { printf( "no vulkan-1.dll\n" ); return 1; }
    gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress( vulkan, "vkGetInstanceProcAddr" );
    {
        PFN_vkCreateInstance vkCreateInstance = (PFN_vkCreateInstance)gipa( NULL, "vkCreateInstance" );
        if (vkCreateInstance( &ici, NULL, &inst )) { printf( "vkCreateInstance failed\n" ); return 1; }
    }
    IFN(vkEnumeratePhysicalDevices); IFN(vkCreateWin32SurfaceKHR); IFN(vkCreateDevice); IFN(vkGetDeviceQueue);
    IFN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR); IFN(vkCreateSwapchainKHR); IFN(vkGetSwapchainImagesKHR);
    IFN(vkAcquireNextImageKHR); IFN(vkQueuePresentKHR); IFN(vkCreateCommandPool); IFN(vkAllocateCommandBuffers);
    IFN(vkBeginCommandBuffer); IFN(vkEndCommandBuffer); IFN(vkCmdPipelineBarrier); IFN(vkQueueSubmit);
    IFN(vkCreateSemaphore); IFN(vkCreateFence); IFN(vkWaitForFences); IFN(vkResetFences); IFN(vkResetCommandBuffer);
    IFN(vkDeviceWaitIdle); IFN(vkGetPhysicalDeviceProperties);

    vkEnumeratePhysicalDevices( inst, &count, &pd );
    {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties( pd, &props );
        printf( "device: %s\n", props.deviceName );
    }
    RegisterClassA( &wc );
    hwnd = CreateWindowA( "vkhidden", "Hadron hidden swapchain test", WS_OVERLAPPEDWINDOW, 100, 100, 640, 480,
                          NULL, NULL, wc.hInstance, NULL );
    {
        RECT wr, cr;
        GetWindowRect( hwnd, &wr );
        GetClientRect( hwnd, &cr );
        printf( "screen %dx%d, window %ldx%ld, client %ldx%ld\n", GetSystemMetrics( SM_CXSCREEN ),
                GetSystemMetrics( SM_CYSCREEN ), wr.right - wr.left, wr.bottom - wr.top, cr.right, cr.bottom );
    }
    sci.hinstance = wc.hInstance;
    sci.hwnd = hwnd;
    vkCreateWin32SurfaceKHR( inst, &sci, NULL, &surface );
    vkCreateDevice( pd, &dci, NULL, &dev );
    vkGetDeviceQueue( dev, 0, 0, &queue );
    {
        VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL,
                                        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0 };
        VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, 0,
                                            VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
        VkSemaphoreCreateInfo semi = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        vkCreateCommandPool( dev, &pci, NULL, &pool );
        cai.commandPool = pool;
        vkAllocateCommandBuffers( dev, &cai, &cmd );
        vkCreateSemaphore( dev, &semi, NULL, &acquired );
        vkCreateSemaphore( dev, &semi, NULL, &rendered );
        vkCreateFence( dev, &fci, NULL, &fence );
    }

    for (pass = 0; pass < 2; pass++)
    {
        const char *when = pass ? "shown" : "hidden";
        VkSwapchainCreateInfoKHR swci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };

        if (pass) { ShowWindow( hwnd, SW_SHOW ); UpdateWindow( hwnd ); Sleep( 300 ); }
        caps_line( when, pd, surface );
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR( pd, surface, &caps );
        if (!caps.maxImageExtent.width || !caps.maxImageExtent.height)
        {
            printf( "%s: no swapchain possible (max extent 0), as for a minimised window\n", when );
            continue;
        }
        swci.surface = surface;
        swci.minImageCount = caps.minImageCount;
        swci.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
        swci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        /* What vkd3d-proton does: the current extent, or the program's own size when the surface
         * leaves it to the swapchain (0xFFFFFFFF). */
        swci.imageExtent = caps.currentExtent.width == 0xffffffff ? (VkExtent2D){ 640, 480 } : caps.currentExtent;
        swci.imageArrayLayers = 1;
        swci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        swci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        swci.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR( dev, &swci, NULL, &swapchain )) { printf( "%s: vkCreateSwapchainKHR failed\n", when ); failed++; continue; }
        n = 8;
        vkGetSwapchainImagesKHR( dev, swapchain, &n, images );
        printf( "%s: swapchain %ux%u, %u images\n", when, swci.imageExtent.width, swci.imageExtent.height, n );

        for (frame = 0; frame < 5; frame++)
        {
            VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
            VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
            VkResult acq, pres;

            acq = vkAcquireNextImageKHR( dev, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index );
            if (acq < 0) { printf( "%s frame %u: acquire %d\n", when, frame, acq ); failed++; break; }
            vkResetCommandBuffer( cmd, 0 );
            vkBeginCommandBuffer( cmd, &bi );
            b.dstAccessMask = 0;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = images[index];
            b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                  0, 0, NULL, 0, NULL, 1, &b );
            vkEndCommandBuffer( cmd );
            si.waitSemaphoreCount = 1; si.pWaitSemaphores = &acquired; si.pWaitDstStageMask = &stage;
            si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
            si.signalSemaphoreCount = 1; si.pSignalSemaphores = &rendered;
            vkQueueSubmit( queue, 1, &si, fence );
            pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &rendered;
            pi.swapchainCount = 1; pi.pSwapchains = &swapchain; pi.pImageIndices = &index;
            pres = vkQueuePresentKHR( queue, &pi );
            vkWaitForFences( dev, 1, &fence, VK_TRUE, UINT64_MAX );
            vkResetFences( dev, 1, &fence );
            printf( "%s frame %u: acquire %d, present %d%s\n", when, frame, acq, pres,
                    acq == VK_SUBOPTIMAL_KHR || pres == VK_SUBOPTIMAL_KHR ? " SUBOPTIMAL" : "" );
            if (acq == VK_SUBOPTIMAL_KHR || pres == VK_SUBOPTIMAL_KHR) failed++;
        }
        vkDeviceWaitIdle( dev );
        caps_line( when, pd, surface );
    }
    if (getenv( "VKH_HOLD" )) Sleep( atoi( getenv( "VKH_HOLD" ) ) * 1000 );
    printf( "%d suboptimal or failed\n", failed );
    return failed ? 1 : 0;
}
