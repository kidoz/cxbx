#include "vulkan_backend.h"

#include "vulkan_renderer.h"
#include "../../input/input_swap_clock.h"

// The vendored DirectX SDK basetsd.h shadows the Windows SDK one and does
// not define POINTER_64, which winnt.h requires (same workaround as the
// other windows.h consumers in this tree).
#define POINTER_64 __ptr64

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <string>
#include <cwchar>
#include <memory>
#include <new>
#include <utility>
#include <vector>

#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <volk.h>
#include "frame_profile.h"
#include "renderer_options.h"
#include "vulkan_diagnostics.h"

namespace cxbx
{
namespace d3d8
{
namespace vulkan
{

namespace
{
constexpr const char* kRequiredInstanceExtensions[] = {
    VK_KHR_SURFACE_EXTENSION_NAME,
    VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
};

// External scanout has no dependencies on the previous upload. Each
// slot owns everything the copy submission can still read or signal.
struct UploadFrame
{
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    void* stagingMapped = nullptr;
    VkDeviceSize stagingSize = 0;
    VkSemaphore acquireSemaphore = VK_NULL_HANDLE;
    VkFence uploadComplete = VK_NULL_HANDLE;
    bool uploadPending = false;
};

// The presenter keeps the whole Vulkan object graph alive between frames.
// Calls are externally synchronized by the caller: Initialize happens before
// any present-path thread runs, and present-path frames arrive serialized.
struct PresenterState
{
    bool valid = false;
    bool presenting = false; // logged once on the first successful frame
    bool debugUtils = false; // VK_EXT_debug_utils labels/object names active
    bool resizePending = false;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    unsigned int queueFamily = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D extent = {};
    std::vector<VkImage> swapchainImages;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    std::array<UploadFrame, 2> uploads{};
    std::size_t nextUpload = 0;
    std::vector<VkSemaphore> readyToPresent;
};

PresenterState g_Presenter;

bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name)
{
    return std::ranges::any_of(extensions, [name](const auto& extension)
                               { return std::strcmp(extension.extensionName, name) == 0; });
}

void LogNvidiaExtensions(const char* scope, const std::vector<VkExtensionProperties>& extensions)
{
    for(const auto& extension : extensions)
    {
        if(std::strncmp(extension.extensionName, "VK_NV_", 6) == 0 ||
           std::strncmp(extension.extensionName, "VK_NVX_", 7) == 0)
        {
            printf("VULKAN| advertised %s=%s revision=%u\n", scope, extension.extensionName, extension.specVersion);
        }
    }
}

bool SupportsDebugUtils()
{
    unsigned count = 0;
    if(vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS)
    {
        return false;
    }
    std::vector<VkExtensionProperties> extensions(count);
    if(vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data()) != VK_SUCCESS)
    {
        return false;
    }
    if(diagnostics.enabled)
    {
        LogNvidiaExtensions("instance", extensions);
    }
    return HasExtension(extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
}

struct AdapterSupport
{
    unsigned queueFamily = 0;
    VkBool32 largePoints = VK_FALSE;
    VkBool32 depthClamp = VK_FALSE;
    VkBool32 samplerAnisotropy = VK_FALSE;
    std::vector<VkExtensionProperties> extensions;
};

bool CheckAdapter(VkPhysicalDevice device, AdapterSupport& support)
{
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &features13;
    vkGetPhysicalDeviceFeatures2(device, &features);
    support.largePoints = features.features.largePoints;
    support.depthClamp = features.features.depthClamp;
    support.samplerAnisotropy = features.features.samplerAnisotropy;
    if(!features13.dynamicRendering)
    {
        printf("VULKAN| adapter rejected: missing dynamicRendering\n");
        return false;
    }
    unsigned count = 0;
    if(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS)
    {
        printf("VULKAN| adapter rejected: device extension query failed\n");
        return false;
    }
    support.extensions.resize(count);
    if(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, support.extensions.data()) != VK_SUCCESS ||
       !HasExtension(support.extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
    {
        printf("VULKAN| adapter rejected: VK_KHR_swapchain unavailable\n");
        return false;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for(unsigned i = 0; i < count; ++i)
    {
        VkBool32 present = VK_FALSE;
        if((families[i].queueFlags & VkQueueFlags{ VK_QUEUE_GRAPHICS_BIT }) != 0 &&
           vkGetPhysicalDeviceSurfaceSupportKHR(device, i, g_Presenter.surface, &present) == VK_SUCCESS && present)
        {
            support.queueFamily = i;
            return true;
        }
    }
    printf("VULKAN| adapter rejected: no graphics + present queue\n");
    return false;
}

// The guest can present from a different thread than the window owner.
// Win32 reports the surface extent in the calling thread's DPI context.
struct PresentDpiScope
{
    DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    ~PresentDpiScope()
    {
        if(previous)
        {
            SetThreadDpiAwarenessContext(previous);
        }
    }
};

// Both presentation paths finish under QueueMutex. Keep the longest gap even
// when a stalled title resumes between two log samples.
void RecordPresentProgress()
{
    static const bool enabled = []
    {
        std::size_t size = 0;
        return getenv_s(&size, nullptr, 0, "CXBX_PRESENT_STATS") == 0 && size != 0;
    }();
    if(!enabled)
    {
        return;
    }
    static unsigned long long count = 0, previous = 0, lastReport = 0, longest = 0;
    const auto now = static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                         std::chrono::steady_clock::now().time_since_epoch())
                                                         .count());
    if(count != 0 && now - previous > longest)
    {
        longest = now - previous;
    }
    previous = now;
    ++count;
    if(count <= 3 || now - lastReport >= 500)
    {
        printf("VULKAN| progress count=%llu tick_ms=%llu longest_ms=%llu\n", count, now, longest);
        fflush(stdout);
        lastReport = now;
    }
}

// Count successful presents under QueueMutex. Sample the source, never the
// desktop, so an occluding window cannot become a regression reference.
void CaptureVisualFrame(const void* pixels, unsigned int width,
                        unsigned int height, unsigned int pitch)
{
    // A movie can present through the overlay path without a D3D Swap.
    // Share the visual capture index with controller replay on both paths.
    static unsigned int frame = 0;
    const unsigned int current = frame++;
    HostInput::inputSwapClock.Publish(frame);
    RecordPresentProgress();
    static const std::string selection = []
    {
        char frames[768]{};
        std::size_t size = 0;
        return getenv_s(&size, frames, sizeof(frames), "CXBX_VISUAL_FRAMES") == 0 ? std::string(frames) : std::string{};
    }();
    static const char* next = selection.data();
    const char* end = selection.data() + selection.size();
    if(next == end)
    {
        return;
    }
    unsigned int requested = 0;
    const auto parsed = std::from_chars(next, end, requested);
    if(parsed.ec != std::errc{} || (parsed.ptr != end && *parsed.ptr != ',') ||
       current != requested)
    {
        return;
    }
    next = parsed.ptr == end ? end : parsed.ptr + 1;
    const bool mainTarget = pixels == nullptr;
    if(mainTarget)
    {
        width = RendererTargetWidth();
        height = RendererTargetHeight();
        pitch = width * 4u;
    }
    if(width == 0 || height == 0 || width > 4096 || height > 4096 ||
       pitch < width * 4u || pitch > MAXDWORD / height)
    {
        return;
    }
    std::unique_ptr<unsigned char[]> readback;
    if(mainTarget)
    {
        readback.reset(new(std::nothrow) unsigned char[pitch * height]);
        if(!readback || !RendererReadPresentationTarget(readback.get(), pitch))
        {
            return;
        }
        pixels = readback.get();
    }
    wchar_t path[MAX_PATH] = {};
    const DWORD base = GetTempPathW(MAX_PATH, path);
    if(base == 0 || base >= MAX_PATH ||
       std::swprintf(path + base, MAX_PATH - base, L"cxbx_visual_%u.bmp", current) < 0)
    {
        return;
    }
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = -static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = width * height * 4u;
    BITMAPFILEHEADER header{};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + info.biSizeImage;
    FILE* output = nullptr;
    if(_wfopen_s(&output, path, L"wb") != 0)
    {
        return;
    }
    std::unique_ptr<FILE, decltype(&std::fclose)> file(output, &std::fclose);
    if(std::fwrite(&header, sizeof(header), 1, file.get()) != 1 ||
       std::fwrite(&info, sizeof(info), 1, file.get()) != 1)
    {
        return;
    }
    for(unsigned int y = 0; y < height; ++y)
    {
        const auto* row = static_cast<const unsigned char*>(pixels) + y * pitch;
        if(std::fwrite(row, width * 4u, 1, file.get()) != 1)
        {
            return;
        }
    }
    if(std::fclose(file.release()) == 0)
    {
        printf("VULKAN| visual frame=%u source=%s size=%ux%u\n", current,
               mainTarget ? "target" : "upload", width, height);
        fflush(stdout);
    }
}

// Driver validation callbacks may arrive on different threads. This counter
// is diagnostic only and publishes no renderer state.
std::atomic<unsigned int> g_ValidationErrors{ 0 };

VKAPI_ATTR VkBool32 VKAPI_CALL DebugUtilsCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT* data, void* userData)
{
    (void)types;
    (void)userData;
    if((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0)
    {
        g_ValidationErrors.fetch_add(1, std::memory_order_relaxed);
    }
    printf("VULKAN| validation [%d] %s\n", static_cast<int>(severity),
           data->pMessage != nullptr ? data->pMessage : "");
    fflush(stdout);
    return VK_FALSE;
}

unsigned int FindMemoryType(unsigned int typeBits,
                            VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memoryProperties = {};
    vkGetPhysicalDeviceMemoryProperties(g_Presenter.physicalDevice,
                                        &memoryProperties);
    for(unsigned int i = 0; i < memoryProperties.memoryTypeCount; ++i)
    {
        const bool allowed = (typeBits & (1u << i)) != 0;
        const bool hasProperties =
            (memoryProperties.memoryTypes[i].propertyFlags & properties) ==
            properties;
        if(allowed && hasProperties)
        {
            return i;
        }
    }
    return UINT32_MAX;
}

void ReleaseStaging(UploadFrame& frame)
{
    if(frame.stagingMapped != nullptr)
    {
        vkUnmapMemory(g_Presenter.device, frame.stagingMemory);
        frame.stagingMapped = nullptr;
    }
    if(frame.stagingBuffer != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_Presenter.device, frame.stagingBuffer, nullptr);
        frame.stagingBuffer = VK_NULL_HANDLE;
    }
    if(frame.stagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_Presenter.device, frame.stagingMemory, nullptr);
        frame.stagingMemory = VK_NULL_HANDLE;
    }
    frame.stagingSize = 0;
}

// Releases the per-frame object graph (swapchain, command objects, staging,
// semaphores). Called between swapchain recreations and at shutdown.
void DestroyFrameObjects()
{
    if(g_Presenter.device == VK_NULL_HANDLE)
    {
        g_Presenter.swapchain = VK_NULL_HANDLE;
        g_Presenter.swapchainImages.clear();
        return;
    }
    diagnostics.Check(vkDeviceWaitIdle(g_Presenter.device), "vkDeviceWaitIdle(presenter)");
    for(auto& frame : g_Presenter.uploads)
    {
        if(frame.acquireSemaphore)
        {
            vkDestroySemaphore(g_Presenter.device, frame.acquireSemaphore, nullptr);
        }
        if(frame.uploadComplete)
        {
            vkDestroyFence(g_Presenter.device, frame.uploadComplete, nullptr);
        }
        ReleaseStaging(frame);
        frame = {};
    }
    for(const auto ready : g_Presenter.readyToPresent)
    {
        if(ready)
            vkDestroySemaphore(g_Presenter.device, ready, nullptr);
    }
    g_Presenter.readyToPresent.clear();
    if(g_Presenter.commandPool != VK_NULL_HANDLE)
    {
        vkDestroyCommandPool(g_Presenter.device, g_Presenter.commandPool,
                             nullptr);
        g_Presenter.commandPool = VK_NULL_HANDLE;
    }
    if(g_Presenter.swapchain != VK_NULL_HANDLE)
    {
        vkDestroySwapchainKHR(g_Presenter.device, g_Presenter.swapchain,
                              nullptr);
        g_Presenter.swapchain = VK_NULL_HANDLE;
    }
    g_Presenter.swapchainImages.clear();
}

bool CreateFrameObjects()
{
    VkSurfaceCapabilitiesKHR capabilities = {};
    if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_Presenter.physicalDevice,
                                                 g_Presenter.surface,
                                                 &capabilities) != VK_SUCCESS)
    {
        return false;
    }
    // A minimized Win32 surface can have no drawable area. Keep the
    // renderer alive and defer swapchain creation until the next present.
    if(!capabilities.currentExtent.width || !capabilities.currentExtent.height)
    {
        return true;
    }

    unsigned int formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_Presenter.physicalDevice,
                                         g_Presenter.surface, &formatCount,
                                         nullptr);
    if(formatCount == 0)
    {
        printf("VULKAN| surface reports no formats\n");
        return false;
    }
    VkSurfaceFormatKHR* formats = new VkSurfaceFormatKHR[formatCount];
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_Presenter.physicalDevice,
                                         g_Presenter.surface, &formatCount,
                                         formats);
    const VkSurfaceFormatKHR surfaceFormat = formats[0];
    delete[] formats;

    // Retain FIFO pacing unless the caller requests mailbox and this
    // surface advertises it. Recheck support when rebuilding the swapchain.
    const bool requestMailbox = Enabled("CXBX_VK_MAILBOX");
    bool mailbox = false;
    unsigned int presentModeCount = 0;
    if(vkGetPhysicalDeviceSurfacePresentModesKHR(g_Presenter.physicalDevice, g_Presenter.surface,
                                                 &presentModeCount, nullptr) == VK_SUCCESS &&
       requestMailbox && presentModeCount)
    {
        std::vector<VkPresentModeKHR> modes(presentModeCount);
        if(vkGetPhysicalDeviceSurfacePresentModesKHR(g_Presenter.physicalDevice, g_Presenter.surface,
                                                     &presentModeCount, modes.data()) == VK_SUCCESS)
        {
            modes.resize(presentModeCount);
            mailbox = std::ranges::find(modes, VK_PRESENT_MODE_MAILBOX_KHR) != modes.end();
        }
    }

    VkSwapchainCreateInfoKHR swapchainInfo = {};
    swapchainInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swapchainInfo.surface = g_Presenter.surface;
    swapchainInfo.minImageCount = (std::max)(capabilities.minImageCount, mailbox ? 3u : 2u);
    if(capabilities.maxImageCount != 0 &&
       swapchainInfo.minImageCount > capabilities.maxImageCount)
    {
        swapchainInfo.minImageCount = capabilities.maxImageCount;
    }
    swapchainInfo.imageFormat = surfaceFormat.format;
    swapchainInfo.imageColorSpace = surfaceFormat.colorSpace;
    swapchainInfo.imageExtent = capabilities.currentExtent;
    swapchainInfo.imageArrayLayers = 1;
    swapchainInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    swapchainInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swapchainInfo.preTransform = capabilities.currentTransform;
    swapchainInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swapchainInfo.presentMode = mailbox ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;
    swapchainInfo.clipped = VK_TRUE;

    if(vkCreateSwapchainKHR(g_Presenter.device, &swapchainInfo, nullptr,
                            &g_Presenter.swapchain) != VK_SUCCESS)
    {
        printf("VULKAN| vkCreateSwapchainKHR failed\n");
        return false;
    }
    g_Presenter.swapchainFormat = surfaceFormat.format;
    g_Presenter.extent = capabilities.currentExtent;

    unsigned int imageCount = 0;
    if(vkGetSwapchainImagesKHR(g_Presenter.device, g_Presenter.swapchain,
                               &imageCount, nullptr) != VK_SUCCESS ||
       imageCount == 0)
    {
        printf("VULKAN| vkGetSwapchainImagesKHR returned no images\n");
        return false;
    }
    g_Presenter.swapchainImages.resize(imageCount);
    if(vkGetSwapchainImagesKHR(g_Presenter.device, g_Presenter.swapchain,
                               &imageCount, g_Presenter.swapchainImages.data()) != VK_SUCCESS ||
       !imageCount)
        return false;
    g_Presenter.swapchainImages.resize(imageCount);

    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = g_Presenter.queueFamily;
    if(vkCreateCommandPool(g_Presenter.device, &poolInfo, nullptr,
                           &g_Presenter.commandPool) != VK_SUCCESS)
    {
        printf("VULKAN| command pool creation failed\n");
        return false;
    }
    VkCommandBufferAllocateInfo commandInfo = {};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandInfo.commandPool = g_Presenter.commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VkSemaphoreCreateInfo semaphoreInfo = {};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    for(auto& frame : g_Presenter.uploads)
    {
        if(vkAllocateCommandBuffers(g_Presenter.device, &commandInfo, &frame.commandBuffer) != VK_SUCCESS ||
           vkCreateSemaphore(g_Presenter.device, &semaphoreInfo, nullptr, &frame.acquireSemaphore) != VK_SUCCESS ||
           vkCreateFence(g_Presenter.device, &fenceInfo, nullptr, &frame.uploadComplete) != VK_SUCCESS)
        {
            printf("VULKAN| upload resource creation failed\n");
            return false;
        }
    }

    // The upload fence covers the staging buffer and command buffer. The
    // presentation engine may still be waiting on its semaphore. Only reuse
    // that semaphore after reacquiring the corresponding swapchain image.
    g_Presenter.readyToPresent.resize(imageCount);
    for(auto& ready : g_Presenter.readyToPresent)
    {
        VkSemaphore semaphore = VK_NULL_HANDLE;
        if(vkCreateSemaphore(g_Presenter.device, &semaphoreInfo, nullptr, &semaphore) != VK_SUCCESS)
        {
            printf("VULKAN| present semaphore creation failed\n");
            return false;
        }
        ready = semaphore;
    }

    printf("VULKAN| device ready: %u swapchain image(s), format=%d, "
           "extent=%ux%u, present modes=%u, queue family=%u, requested=%s, present=%s\n",
           imageCount, static_cast<int>(surfaceFormat.format),
           capabilities.currentExtent.width,
           capabilities.currentExtent.height, presentModeCount,
           g_Presenter.queueFamily, requestMailbox ? "mailbox" : "fifo", mailbox ? "mailbox" : "fifo");
    return true;
}

// Allocates (or grows) the host-visible upload buffer used to hand frame
// pixels to the copy queue.
bool EnsureStagingCapacity(UploadFrame& frame, VkDeviceSize needed)
{
    if(frame.stagingSize >= needed)
    {
        return true;
    }
    ReleaseStaging(frame);

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = needed;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if(vkCreateBuffer(g_Presenter.device, &bufferInfo, nullptr,
                      &frame.stagingBuffer) != VK_SUCCESS)
    {
        printf("VULKAN| staging buffer creation failed\n");
        return false;
    }

    VkMemoryRequirements requirements = {};
    vkGetBufferMemoryRequirements(g_Presenter.device, frame.stagingBuffer,
                                  &requirements);
    const unsigned int memoryType = FindMemoryType(
        requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if(memoryType == UINT32_MAX)
    {
        printf("VULKAN| no host-visible memory type for staging\n");
        return false;
    }
    VkMemoryAllocateInfo allocateInfo = {};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if(vkAllocateMemory(g_Presenter.device, &allocateInfo, nullptr,
                        &frame.stagingMemory) != VK_SUCCESS)
    {
        printf("VULKAN| staging memory allocation failed\n");
        return false;
    }
    if(vkBindBufferMemory(g_Presenter.device, frame.stagingBuffer,
                          frame.stagingMemory, 0) != VK_SUCCESS)
    {
        printf("VULKAN| staging buffer bind failed\n");
        return false;
    }
    if(vkMapMemory(g_Presenter.device, frame.stagingMemory, 0, needed, 0,
                   &frame.stagingMapped) != VK_SUCCESS)
    {
        printf("VULKAN| staging memory map failed\n");
        return false;
    }
    frame.stagingSize = needed;
    return true;
}

} // namespace

bool Initialize(const void* nativeWindow, bool validationLayers,
                bool debugUtils)
{
    g_ValidationErrors.store(0, std::memory_order_relaxed);
    if(nativeWindow == nullptr)
    {
        printf("VULKAN| no render window; cannot open a surface\n");
        return false;
    }
    if(volkInitialize() != VK_SUCCESS)
    {
        printf("VULKAN| Vulkan loader unavailable (vulkan-1.dll)\n");
        return false;
    }

    VkApplicationInfo appInfo = {};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "cxbx";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    const char* layerNames[1] = {};
    unsigned int layerCount = 0;
    const char* extensionNames[3] = {};
    unsigned int extensionCount = 0;
    for(const char* name : kRequiredInstanceExtensions)
    {
        extensionNames[extensionCount++] = name;
    }
    diagnostics.Reset(Enabled("CXBX_VK_DIAGNOSTICS"));
    char selection[32]{};
    std::size_t length = 0;
    if(getenv_s(&length, selection, sizeof(selection), "CXBX_VK_TRACE_DRAW") != 0 || length > 1)
    {
        diagnostics.selection = DrawSelection::Parse(selection);
        if(!diagnostics.selection.batch)
        {
            printf("VULKAN| CXBX_VK_TRACE_DRAW requires positive batch:draw numbers\n");
        }
        else
        {
            printf("VULKAN| trace batch=%u draw=%u\n", diagnostics.selection.batch, diagnostics.selection.draw);
        }
    }
    const bool labelsRequested = debugUtils || diagnostics.enabled;

    if(validationLayers)
    {
        constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
        unsigned int available = 0;
        vkEnumerateInstanceLayerProperties(&available, nullptr);
        VkLayerProperties* properties = new VkLayerProperties[available];
        vkEnumerateInstanceLayerProperties(&available, properties);
        bool found = false;
        for(unsigned int i = 0; i < available; ++i)
        {
            if(strcmp(properties[i].layerName, kValidationLayer) == 0)
            {
                found = true;
                break;
            }
        }
        delete[] properties;
        if(found)
        {
            layerNames[layerCount++] = kValidationLayer;
        }
        else
        {
            printf("VULKAN| CXBX_VULKAN_VALIDATE set but %s is not installed\n",
                   kValidationLayer);
        }
    }

    const bool useDebugUtils = (labelsRequested || layerCount != 0) && SupportsDebugUtils();
    if(useDebugUtils)
    {
        extensionNames[extensionCount++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    else if(labelsRequested || layerCount != 0)
    {
        printf("VULKAN| VK_EXT_debug_utils unavailable, labels and validation callback disabled\n");
    }
    g_Presenter.debugUtils = labelsRequested && useDebugUtils;

    VkInstanceCreateInfo instanceInfo = {};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledLayerCount = layerCount;
    instanceInfo.ppEnabledLayerNames = layerNames;
    instanceInfo.enabledExtensionCount = extensionCount;
    instanceInfo.ppEnabledExtensionNames = extensionNames;

    if(vkCreateInstance(&instanceInfo, nullptr, &g_Presenter.instance) !=
       VK_SUCCESS)
    {
        printf("VULKAN| vkCreateInstance failed\n");
        volkFinalize();
        return false;
    }
    volkLoadInstance(g_Presenter.instance);

    if(layerCount != 0 && useDebugUtils)
    {
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo = {};
        messengerInfo.sType =
            VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        messengerInfo.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerInfo.pfnUserCallback = DebugUtilsCallback;
        const auto vkCreateDebugUtilsMessenger =
            reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(g_Presenter.instance,
                                      "vkCreateDebugUtilsMessengerEXT"));
        if(vkCreateDebugUtilsMessenger != nullptr &&
           vkCreateDebugUtilsMessenger(g_Presenter.instance, &messengerInfo,
                                       nullptr,
                                       &g_Presenter.messenger) != VK_SUCCESS)
        {
            g_Presenter.messenger = VK_NULL_HANDLE;
        }
        if(g_Presenter.messenger != VK_NULL_HANDLE)
        {
            printf("VULKAN| Khronos validation active\n");
        }
    }

    VkWin32SurfaceCreateInfoKHR surfaceInfo = {};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.hinstance = GetModuleHandleW(nullptr);
    surfaceInfo.hwnd = static_cast<HWND>(const_cast<void*>(nativeWindow));
    if(vkCreateWin32SurfaceKHR(g_Presenter.instance, &surfaceInfo, nullptr,
                               &g_Presenter.surface) != VK_SUCCESS)
    {
        printf("VULKAN| vkCreateWin32SurfaceKHR failed\n");
        Shutdown();
        return false;
    }

    // Prefer a discrete adapter only among devices that can present to this window.
    AdapterSupport selected;
    unsigned int deviceCount = 0;
    if(vkEnumeratePhysicalDevices(g_Presenter.instance, &deviceCount,
                                  nullptr) != VK_SUCCESS ||
       deviceCount == 0)
    {
        printf("VULKAN| no Vulkan physical devices found\n");
        Shutdown();
        return false;
    }
    std::vector<VkPhysicalDevice> devices(deviceCount);
    if(vkEnumeratePhysicalDevices(g_Presenter.instance, &deviceCount, devices.data()) != VK_SUCCESS)
    {
        printf("VULKAN| physical device enumeration failed\n");
        Shutdown();
        return false;
    }
    VkPhysicalDeviceProperties deviceProperties = {};
    for(unsigned int i = 0; i < deviceCount; ++i)
    {
        VkPhysicalDeviceProperties candidate = {};
        vkGetPhysicalDeviceProperties(devices[i], &candidate);
        printf("VULKAN| adapter: %s api=%u.%u.%u vendor=0x%X device=0x%X%s\n",
               candidate.deviceName,
               VK_API_VERSION_MAJOR(candidate.apiVersion),
               VK_API_VERSION_MINOR(candidate.apiVersion),
               VK_API_VERSION_PATCH(candidate.apiVersion), candidate.vendorID,
               candidate.deviceID,
               candidate.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
                   ? " (discrete)"
                   : "");
        if(candidate.apiVersion < VK_API_VERSION_1_3)
        {
            continue;
        }
        AdapterSupport support;
        if(!CheckAdapter(devices[i], support))
        {
            continue;
        }
        if(g_Presenter.physicalDevice == VK_NULL_HANDLE ||
           (candidate.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
            deviceProperties.deviceType !=
                VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU))
        {
            g_Presenter.physicalDevice = devices[i];
            deviceProperties = candidate;
            selected = std::move(support);
        }
    }
    if(g_Presenter.physicalDevice == VK_NULL_HANDLE)
    {
        printf("VULKAN| no compatible Vulkan 1.3 graphics + present adapter\n");
        Shutdown();
        return false;
    }

    const unsigned queueFamily = selected.queueFamily;
    g_Presenter.queueFamily = queueFamily;
    const bool checkpoints = HasExtension(selected.extensions, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    if(diagnostics.enabled)
    {
        VkPhysicalDeviceDriverProperties driver{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
            .driverID = VK_DRIVER_ID_MAX_ENUM,
        };
        VkPhysicalDeviceProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties.pNext = &driver;
        vkGetPhysicalDeviceProperties2(g_Presenter.physicalDevice, &properties);
        printf("VULKAN| selected=%s driver=%s info=%s raw=0x%X queue=%u dynamicRendering=1 largePoints=%u\n",
               deviceProperties.deviceName, driver.driverName, driver.driverInfo, deviceProperties.driverVersion,
               queueFamily, selected.largePoints);
        printf("VULKAN| process_bits=%zu device_fault_ext=%u device_fault_khr=%u memory_budget=%u\n",
               sizeof(void*) * 8, HasExtension(selected.extensions, VK_EXT_DEVICE_FAULT_EXTENSION_NAME),
               HasExtension(selected.extensions, VK_KHR_DEVICE_FAULT_EXTENSION_NAME),
               HasExtension(selected.extensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME));
        LogNvidiaExtensions("device", selected.extensions);
    }

    const float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    const char* deviceExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME };
    const bool requestCheckpoints = diagnostics.enabled && checkpoints;
    // The fixed-function render path records into dynamic rendering
    // instances (P2), which is a Vulkan 1.3 feature that must be enabled.
    VkPhysicalDeviceVulkan13Features vulkan13Features = {};
    vulkan13Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    vulkan13Features.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures enabled = {};
    enabled.largePoints = selected.largePoints;
    enabled.depthClamp = selected.depthClamp;
    enabled.samplerAnisotropy = selected.samplerAnisotropy;
    VkDeviceCreateInfo deviceInfo = {};
    deviceInfo.pEnabledFeatures = &enabled;
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.pNext = &vulkan13Features;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = requestCheckpoints ? 2 : 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;

    const VkResult created = vkCreateDevice(g_Presenter.physicalDevice, &deviceInfo, nullptr, &g_Presenter.device);
    if(created != VK_SUCCESS)
    {
        printf("VULKAN| vkCreateDevice failed (%d)\n", static_cast<int>(created));
        Shutdown();
        return false;
    }
    volkLoadDevice(g_Presenter.device);
    if(g_Presenter.debugUtils && (vkSetDebugUtilsObjectNameEXT == nullptr ||
                                  vkCmdBeginDebugUtilsLabelEXT == nullptr ||
                                  vkCmdEndDebugUtilsLabelEXT == nullptr ||
                                  vkCmdInsertDebugUtilsLabelEXT == nullptr))
    {
        // 32-bit ICDs may not export the debug-utils entry points even when
        // the extension is requested (the same x86 story as the validation
        // layer); degrade to unlabeled captures instead of crashing.
        printf("VULKAN| driver lacks debug-utils entry points; labels disabled\n");
        g_Presenter.debugUtils = false;
    }
    vkGetDeviceQueue(g_Presenter.device, queueFamily, 0, &g_Presenter.queue);

    diagnostics.queue = g_Presenter.queue;
    if(requestCheckpoints && vkCmdSetCheckpointNV && vkGetQueueCheckpointDataNV)
    {
        diagnostics.insert = vkCmdSetCheckpointNV;
        diagnostics.query = vkGetQueueCheckpointDataNV;
    }
    if(labelsRequested)
    {
        printf("VULKAN| diagnostics=%u labels=%u nv_checkpoints_supported=%u nv_checkpoints_active=%u\n",
               diagnostics.enabled, g_Presenter.debugUtils, checkpoints, diagnostics.insert != nullptr);
        fflush(stdout);
    }

    // Bring the render target up with the presenter's surface extent; the
    // HLE corrects it to the device backbuffer size via SetTargetSize
    // before the first draw.
    if(!RendererInitialize(g_Presenter.device, g_Presenter.physicalDevice,
                           g_Presenter.queue, queueFamily,
                           640, 480, g_Presenter.debugUtils))
    {
        printf("VULKAN| renderer init failed; present-only mode\n");
    }

    if(diagnostics.lost || !CreateFrameObjects())
    {
        Shutdown();
        return false;
    }

    g_Presenter.valid = true;
    printf("VULKAN| presenter ready; the backend owns the window surface\n");
    return true;
}

void CopyScanout(const void* pixels, unsigned width, unsigned height, unsigned pitch,
                 std::uint32_t* out, unsigned copyWidth, unsigned copyHeight)
{
    const auto area = FitPresentArea(width, height, copyWidth, copyHeight);
    if(area.width != copyWidth || area.height != copyHeight)
    {
        std::memset(out, 0, static_cast<size_t>(copyWidth) * copyHeight * sizeof(*out));
    }
    // Compute the pixel-center mapping once per column. A fixed-size
    // block also handles wide displays without allocating per frame.
    constexpr unsigned block = 1024;
    unsigned columns[block];
    for(unsigned first = 0; first < area.width; first += block)
    {
        const unsigned count = (std::min)(area.width - first, block);
        if(area.width != width)
        {
            for(unsigned x = 0; x < count; ++x)
                columns[x] = static_cast<unsigned>((2ull * (first + x) + 1) * width / (2ull * area.width));
        }
        // The staging allocation can be write-combined. Never read a
        // previously written row from it, even when scaling duplicates rows.
        for(unsigned y = 0; y < area.height; ++y)
        {
            const auto srcY = static_cast<unsigned>((2ull * y + 1) * height / (2ull * area.height));
            const auto* row = static_cast<const char*>(pixels) + static_cast<size_t>(srcY) * pitch;
            auto* dst = out + (area.y + y) * copyWidth + area.x + first;
            if(area.width == width)
                std::memcpy(dst, row + first * sizeof(*dst), count * sizeof(*dst));
            else
                for(unsigned x = 0; x < count; ++x)
                    std::memcpy(dst + x, row + columns[x] * sizeof(*dst), sizeof(*dst));
        }
    }
}

static bool FinishUpload(UploadFrame& frame)
{
    if(!frame.uploadPending)
    {
        return true;
    }
    const auto waitStart = profile.Start();
    if(!diagnostics.Check(vkWaitForFences(g_Presenter.device, 1, &frame.uploadComplete, VK_TRUE, UINT64_MAX), "vkWaitForFences(upload)") ||
       !diagnostics.Check(vkResetFences(g_Presenter.device, 1, &frame.uploadComplete), "vkResetFences(upload)"))
    {
        return false;
    }

    profile.Stop(profile.costs.wait, waitStart);
    frame.uploadPending = false;
    return true;
}

static bool PresentFrameInternal(const void* pixels, unsigned int width,
                                 unsigned int height, unsigned int pitch,
                                 bool forceExternalFrame, PresentPacing* pacing)
{
    const std::lock_guard lock(QueueMutex);
    if(!g_Presenter.valid)
    {
        return false;
    }

    // Retire only the slot being reused. The render path borrows this
    // slot's acquire semaphore and retires it with the renderer fence.
    auto& frame = g_Presenter.uploads[g_Presenter.nextUpload];
    if(diagnostics.lost || !FinishUpload(frame) || !RendererFinishPresentation())
    {
        g_Presenter.valid = false;
        return false;
    }
    const PresentDpiScope dpi;
    // Render path: the renderer owns the frame content; the caller's
    // pixels are ignored and the render target is the present source. A
    // raw-NV2A title never feeds that renderer, so its scanout snapshot is
    // presented as an external frame instead.
    const bool renderPath = !forceExternalFrame && RendererValid();
    if(!renderPath && (pixels == nullptr || width == 0 || height == 0 ||
                       pitch == 0))
    {
        return false;
    }

    if(!renderPath && (width > pitch / 4 || height > SIZE_MAX / pitch))
    {
        return false;
    }

    // One bounded recreation attempt: an out-of-date swapchain is rebuilt
    // and the frame is retried; anything else hands presentation back to
    // d3d8. Failures after a successful acquire latch the presenter off, so
    // a consumed semaphore can never be signaled twice.
    if(g_Presenter.resizePending)
    {
        VkSurfaceCapabilitiesKHR caps;
        if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_Presenter.physicalDevice,
                                                     g_Presenter.surface, &caps) == VK_SUCCESS &&
           caps.currentExtent.width && caps.currentExtent.height &&
           (caps.currentExtent.width != g_Presenter.extent.width ||
            caps.currentExtent.height != g_Presenter.extent.height))
        {
            DestroyFrameObjects();
            if(!CreateFrameObjects())
            {
                g_Presenter.valid = false;
                return false;
            }
        }
        g_Presenter.resizePending = false;
    }
    const auto acquireStart = profile.Start();
    bool recreated = false;
    unsigned int imageIndex = 0;
    VkResult acquired = VK_INCOMPLETE;
    for(int attempt = 0; attempt < 2; ++attempt)
    {
        if(g_Presenter.swapchain == VK_NULL_HANDLE)
        {
            if(!CreateFrameObjects())
            {
                g_Presenter.valid = false;
                return false;
            }
            if(g_Presenter.swapchain == VK_NULL_HANDLE)
            {
                return true;
            }
        }
        acquired = vkAcquireNextImageKHR(g_Presenter.device,
                                         g_Presenter.swapchain, UINT64_MAX,
                                         frame.acquireSemaphore,
                                         VK_NULL_HANDLE, &imageIndex);
        if(acquired == VK_ERROR_OUT_OF_DATE_KHR && !recreated)
        {
            recreated = true;
            DestroyFrameObjects();
            continue;
        }
        break;
    }
    if(acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
    {
        diagnostics.Report(acquired, "vkAcquireNextImageKHR");
        if(acquired == VK_ERROR_DEVICE_LOST)
        {
            g_Presenter.valid = false;
        }
        return false;
    }

    profile.Stop(profile.costs.acquire, acquireStart);
    if(renderPath)
    {
        // Submit the pending render batch, copy the target into the
        // acquired swapchain image (renderer transitions it to present
        // source), then hand the image to the presentation engine.
        if(!RendererCopyToSwapchain(g_Presenter.swapchainImages[imageIndex],
                                    g_Presenter.extent.width,
                                    g_Presenter.extent.height,
                                    frame.acquireSemaphore, g_Presenter.readyToPresent[imageIndex], pacing))
        {
            g_Presenter.valid = false;
            return false;
        }

        VkPresentInfoKHR renderPresent = {};
        renderPresent.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        renderPresent.waitSemaphoreCount = 1;
        renderPresent.pWaitSemaphores = &g_Presenter.readyToPresent[imageIndex];
        renderPresent.swapchainCount = 1;
        renderPresent.pSwapchains = &g_Presenter.swapchain;
        renderPresent.pImageIndices = &imageIndex;
        const auto presentStart = profile.Start();
        const VkResult presentedRender =
            vkQueuePresentKHR(g_Presenter.queue, &renderPresent);
        if(presentedRender == VK_ERROR_OUT_OF_DATE_KHR)
        {
            DestroyFrameObjects();
            if(!CreateFrameObjects())
            {
                g_Presenter.valid = false;
                return false;
            }
            return true;
        }
        if(presentedRender != VK_SUCCESS && presentedRender != VK_SUBOPTIMAL_KHR)
        {
            diagnostics.Report(presentedRender, "vkQueuePresentKHR(render)");
            g_Presenter.valid = false;
            return false;
        }
        if(!g_Presenter.presenting)
        {
            g_Presenter.presenting = true;
            printf("VULKAN| presenting the render target via swapchain\n");
        }
        g_Presenter.resizePending = acquired == VK_SUBOPTIMAL_KHR || presentedRender == VK_SUBOPTIMAL_KHR;
        profile.Stop(profile.costs.present, presentStart);
        profile.Presented();
        CaptureVisualFrame(nullptr, 0, 0, 0);
        return true;
    }

    // The acquired extent may have changed on retry. Fit raw scanout to it
    // without modifying the guest buffer or the visual reference capture.
    const auto copyWidth = g_Presenter.extent.width;
    const auto copyHeight = g_Presenter.extent.height;
    const VkDeviceSize needed = static_cast<VkDeviceSize>(copyWidth) * copyHeight * 4;
    if(needed > SIZE_MAX || !EnsureStagingCapacity(frame, needed))
    {
        g_Presenter.valid = false;
        return false;
    }
    const auto copyStart = profile.Start();
    CopyScanout(pixels, width, height, pitch, static_cast<std::uint32_t*>(frame.stagingMapped),
                copyWidth, copyHeight);
    FrameProfile::Duration copyTime{};
    profile.Stop(copyTime, copyStart);

    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(!diagnostics.Check(vkResetCommandBuffer(frame.commandBuffer, 0), "vkResetCommandBuffer(upload)") ||
       !diagnostics.Check(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo), "vkBeginCommandBuffer(upload)"))
    {
        g_Presenter.valid = false;
        return false;
    }

    profile.BeginSubmission(frame.commandBuffer);

    // The acquired image's layout is discardable, so the source layout is
    // recorded as UNDEFINED (discard) whatever the presentation engine left.
    VkImageMemoryBarrier toTransfer = {};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.srcAccessMask = 0;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = g_Presenter.swapchainImages[imageIndex];
    toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toTransfer.subresourceRange.levelCount = 1;
    toTransfer.subresourceRange.layerCount = 1;
    // The layout transition must also wait for acquisition at the transfer
    // stage, even when discarding the previous image contents.
    vkCmdPipelineBarrier(frame.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toTransfer);

    VkBufferImageCopy region = {};
    region.bufferOffset = 0;
    region.bufferRowLength = copyWidth;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = { 0, 0, 0 };
    region.imageExtent = { copyWidth, copyHeight, 1 };
    diagnostics.Mark(frame.commandBuffer, "scanout");
    vkCmdCopyBufferToImage(frame.commandBuffer, frame.stagingBuffer,
                           g_Presenter.swapchainImages[imageIndex],
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier toPresent = toTransfer;
    toPresent.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toPresent.dstAccessMask = 0;
    toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(frame.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toPresent);
    profile.EndSubmission(frame.commandBuffer);
    if(!diagnostics.Check(vkEndCommandBuffer(frame.commandBuffer), "vkEndCommandBuffer(upload)"))
    {
        g_Presenter.valid = false;
        return false;
    }

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &frame.acquireSemaphore;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &frame.commandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &g_Presenter.readyToPresent[imageIndex];
    if(!diagnostics.Check(vkQueueSubmit(g_Presenter.queue, 1, &submitInfo, frame.uploadComplete), "vkQueueSubmit(upload)"))
    {
        g_Presenter.valid = false;
        return false;
    }

    VkPresentInfoKHR presentInfo = {};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &g_Presenter.readyToPresent[imageIndex];
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &g_Presenter.swapchain;
    presentInfo.pImageIndices = &imageIndex;
    const auto presentStart = profile.Start();
    const VkResult presented = vkQueuePresentKHR(g_Presenter.queue, &presentInfo);
    if(presented == VK_ERROR_OUT_OF_DATE_KHR)
    {
        // The submitted frame lands or is discarded harmlessly; recreate so
        // the next frame has a current swapchain.
        DestroyFrameObjects();
        if(!CreateFrameObjects())
        {
            g_Presenter.valid = false;
            return false;
        }
        return true;
    }
    if(presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR)
    {
        diagnostics.Report(presented, "vkQueuePresentKHR(upload)");
        g_Presenter.valid = false;
        return false;
    }

    profile.Stop(profile.costs.present, presentStart);
    frame.uploadPending = true;
    g_Presenter.nextUpload = (g_Presenter.nextUpload + 1) % g_Presenter.uploads.size();
    if(profile.enabled && !FinishUpload(frame))
    {
        g_Presenter.valid = false;
        return false;
    }

    if(!g_Presenter.presenting)
    {
        g_Presenter.presenting = true;
        printf("VULKAN| presenting via swapchain (frame upload %ux%u)\n", width,
               height);
    }
    g_Presenter.resizePending = acquired == VK_SUBOPTIMAL_KHR || presented == VK_SUBOPTIMAL_KHR;
    if(profile.enabled)
    {
        profile.Collect(g_Presenter.device, false);
        printf("VKSCANOUT| v=1 frame=%u width=%u height=%u copy=%lld\n",
               profile.frame, width, height,
               std::chrono::duration_cast<std::chrono::microseconds>(copyTime).count());
        profile.Presented();
    }
    CaptureVisualFrame(pixels, width, height, pitch);
    return true;
}

bool PresentFrame(const void* pixels, unsigned int width, unsigned int height,
                  unsigned int pitch, PresentPacing* pacing)
{
    return PresentFrameInternal(pixels, width, height, pitch, false, pacing);
}

bool PresentExternalFrame(const void* pixels, unsigned int width,
                          unsigned int height, unsigned int pitch)
{
    return PresentFrameInternal(pixels, width, height, pitch, true, nullptr);
}

bool PresenterValid()
{
    return g_Presenter.valid;
}

unsigned int ValidationErrorCount()
{
    return g_ValidationErrors.load(std::memory_order_relaxed);
}

void SetTargetSize(unsigned int width, unsigned int height)
{
    if(!g_Presenter.valid || width == 0 || height == 0)
    {
        return;
    }
    if(!RendererValid())
    {
        if(!RendererInitialize(g_Presenter.device, g_Presenter.physicalDevice,
                               g_Presenter.queue, g_Presenter.queueFamily,
                               width, height, g_Presenter.debugUtils))
        {
            printf("VULKAN| renderer init failed at target size %ux%u; "
                   "present-only mode\n",
                   width, height);
        }
        return;
    }
    // A live renderer with different dimensions is a mode change P2 does not
    // handle mid-session; titles set the size before the first draw, so this
    // path is diagnostic-only in practice.
    printf("VULKAN| SetTargetSize(%ux%u) ignored: renderer already running\n",
           width, height);
}

void Shutdown()
{
    if(g_Presenter.instance == VK_NULL_HANDLE)
    {
        return;
    }
    DestroyFrameObjects();
    RendererShutdown();
    if(g_Presenter.device != VK_NULL_HANDLE)
    {
        vkDestroyDevice(g_Presenter.device, nullptr);
        g_Presenter.device = VK_NULL_HANDLE;
    }
    if(g_Presenter.messenger != VK_NULL_HANDLE)
    {
        const auto vkDestroyDebugUtilsMessenger =
            reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(g_Presenter.instance,
                                      "vkDestroyDebugUtilsMessengerEXT"));
        if(vkDestroyDebugUtilsMessenger != nullptr)
        {
            vkDestroyDebugUtilsMessenger(g_Presenter.instance,
                                         g_Presenter.messenger, nullptr);
        }
        g_Presenter.messenger = VK_NULL_HANDLE;
    }
    if(g_Presenter.surface != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(g_Presenter.instance, g_Presenter.surface, nullptr);
        g_Presenter.surface = VK_NULL_HANDLE;
    }
    if(g_Presenter.instance != VK_NULL_HANDLE)
    {
        vkDestroyInstance(g_Presenter.instance, nullptr);
        g_Presenter.instance = VK_NULL_HANDLE;
    }
    g_Presenter.physicalDevice = VK_NULL_HANDLE;
    diagnostics.Reset(false);
    g_Presenter.queue = VK_NULL_HANDLE;
    g_Presenter.valid = false;
    g_Presenter.presenting = false;
    g_Presenter.resizePending = false;
    volkFinalize();
}

} // namespace vulkan
} // namespace d3d8
} // namespace cxbx
