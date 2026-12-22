#include "VulkanBridge.h"
#include "../diagnostics/log.h"
#include "../diagnostics/PerfCounters.h"
#include "DepthConversion.h"
#include "../shaders/d3d7_tnl_vert.h"
#include "../shaders/d3d7_simple_frag.h"
#include <iostream>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <unordered_map>
#include <mutex>
#include <cmath>
#include <SDL3/SDL_vulkan.h>

void VulkanBridge::Initialize(Win32Host* host) {
    m_host = host;
}

bool VulkanBridge::InitVulkan() {
    if (m_instance != VK_NULL_HANDLE) return true;

    LOG_INFO << "[VulkanBridge] Initializing Vulkan..." << std::endl;

    // Get SDL Extensions
    Uint32 extensionCount = 0;
    SDL_Window* s_window = m_window;
    std::vector<const char*> extensions;
    const char* const* sdlExtensions = s_window ? SDL_Vulkan_GetInstanceExtensions(&extensionCount) : nullptr;
    if (sdlExtensions) {
        extensions.assign(sdlExtensions, sdlExtensions + extensionCount);
    } else {
        if (s_window) {
            // SDL2 may strip SDL_WINDOW_VULKAN when an SDL_Renderer recreates
            // the window as OpenGL (or, on some platforms, software). The D3D7
            // path renders offscreen, so fall back to the loader's available
            // surface extensions.
            LOG_INFO << "[VulkanBridge] Window is not Vulkan-capable (" << SDL_GetError()
                     << "); using loader instance extensions" << std::endl;
            uint32_t available = 0;
            vkEnumerateInstanceExtensionProperties(nullptr, &available, nullptr);
            std::vector<VkExtensionProperties> props(available);
            vkEnumerateInstanceExtensionProperties(nullptr, &available, props.data());
            static const char* const kSurfaceExtensions[] = {
                "VK_KHR_surface", "VK_KHR_wayland_surface", "VK_KHR_xlib_surface",
                "VK_KHR_xcb_surface", "VK_KHR_win32_surface",
            };
            for (const char* wanted : kSurfaceExtensions) {
                for (const auto& p : props) {
                    if (std::strcmp(p.extensionName, wanted) == 0) {
                        extensions.push_back(wanted);
                        break;
                    }
                }
            }
            extensionCount = (unsigned int)extensions.size();
        } else {
            // --child-pipe processes have no SDL_Window of their own. This
            // renderer only creates offscreen images and reads them back; the
            // child sends the resulting framebuffer to its parent over Desktop
            // IPC, so it needs no window-system instance extensions.
            LOG_INFO << "[VulkanBridge] No local SDL window; initializing offscreen Vulkan" << std::endl;
        }
    }

    VkApplicationInfo appInfo = {};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Flatlift";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "Flatlift";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledExtensionCount = extensionCount;
    createInfo.ppEnabledExtensionNames = extensions.data();
    createInfo.enabledLayerCount = 0;

    VkResult res = vkCreateInstance(&createInfo, nullptr, &m_instance);
    if (res != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] vkCreateInstance failed! Res=" << res << std::endl;
        return false;
    }

    // Pick Physical Device
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr);
    if (deviceCount == 0) {
        std::cerr << "[VulkanBridge] No Vulkan devices found!" << std::endl;
        return false;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, devices.data());
    const int preferred = PreferredGpuIndex();
    if (preferred >= (int)deviceCount) {
        std::cerr << "[VulkanBridge] gpu=" << preferred << " out of range (" << deviceCount
                 << " devices); using device 0" << std::endl;
    }
    m_physicalDevice = devices[preferred >= 0 && preferred < (int)deviceCount ? preferred : 0];

    // Find Queue Family
    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, nullptr);
    std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, queueFamilies.data());

    for (uint32_t i = 0; i < queueFamilyCount; i++) {
        if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            m_graphicsQueueFamilyIndex = i;
            break;
        }
    }
    VkPhysicalDeviceProperties physicalProperties{};
    vkGetPhysicalDeviceProperties(m_physicalDevice, &physicalProperties);
    VkPhysicalDeviceFeatures supportedFeatures{};
    vkGetPhysicalDeviceFeatures(m_physicalDevice, &supportedFeatures);
    VkPhysicalDeviceFeatures enabledFeatures{};
    if (supportedFeatures.samplerAnisotropy) {
        enabledFeatures.samplerAnisotropy = VK_TRUE;
        m_maxSamplerAnisotropy = physicalProperties.limits.maxSamplerAnisotropy;
    } else {
        m_maxSamplerAnisotropy = 1.0f;
    }
    LOG_INFO << "[VulkanBridge] Physical device: " << physicalProperties.deviceName
             << " graphics queue family=" << m_graphicsQueueFamilyIndex
             << " maxAnisotropy=" << m_maxSamplerAnisotropy << std::endl;

    // Create Device
    float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueCreateInfo = {};
    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = m_graphicsQueueFamilyIndex;
    queueCreateInfo.queueCount = 1;
    queueCreateInfo.pQueuePriorities = &queuePriority;

    VkDeviceCreateInfo deviceCreateInfo = {};
    deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;
    deviceCreateInfo.queueCreateInfoCount = 1;
    deviceCreateInfo.pEnabledFeatures = &enabledFeatures;
    
    // The D3D7 bridge renders into offscreen images and copies pixels back to
    // the guest surface. Swapchain support is only needed by window presenters.
    const char* deviceExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    if (s_window) {
        deviceCreateInfo.enabledExtensionCount = 1;
        deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions;
    }

    res = vkCreateDevice(m_physicalDevice, &deviceCreateInfo, nullptr, &m_device);
    if (res != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] vkCreateDevice failed! Res=" << res << std::endl;
        return false;
    }

    vkGetDeviceQueue(m_device, m_graphicsQueueFamilyIndex, 0, &m_graphicsQueue);
    
    CreateCommandPool();
    
    LOG_INFO << "[VulkanBridge] Vulkan Initialized Successfully!" << std::endl;
    return true;
}

int VulkanBridge::PreferredGpuIndex() {
    const char* v = std::getenv("FL_GPU");
    if (!v || !*v) return -1;
    char* end = nullptr;
    const long index = std::strtol(v, &end, 10);
    return (end != v && index >= 0) ? (int)index : -1;
}

std::vector<std::string> VulkanBridge::EnumeratePhysicalDeviceNames() {
    std::vector<std::string> names;
    VkApplicationInfo appInfo = {};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&createInfo, nullptr, &instance) != VK_SUCCESS) return names;

    uint32_t deviceCount = 0;
    if (vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr) == VK_SUCCESS && deviceCount > 0) {
        std::vector<VkPhysicalDevice> devices(deviceCount);
        if (vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data()) == VK_SUCCESS) {
            names.reserve(deviceCount);
            for (uint32_t i = 0; i < deviceCount; ++i) {
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(devices[i], &props);
                names.emplace_back(props.deviceName);
            }
        }
    }
    vkDestroyInstance(instance, nullptr);
    return names;
}

bool VulkanBridge::GetPhysicalDeviceUUID(int index, std::string& uuidHex) {
    if (index < 0) return false;
    VkApplicationInfo appInfo = {};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&createInfo, nullptr, &instance) != VK_SUCCESS) return false;

    bool found = false;
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());
    if (index < (int)deviceCount) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(devices[index], &props);
        if (props.apiVersion >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceIDProperties idProps{};
            idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            VkPhysicalDeviceProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            props2.pNext = &idProps;
            vkGetPhysicalDeviceProperties2(devices[index], &props2);
            static const char kHex[] = "0123456789abcdef";
            uuidHex.clear();
            for (uint8_t b : idProps.deviceUUID) {
                uuidHex += kHex[b >> 4];
                uuidHex += kHex[b & 15];
            }
            found = true;
        }
    }
    vkDestroyInstance(instance, nullptr);
    return found;
}

VkSurfaceKHR VulkanBridge::CreateSurface(void* windowHandle) {
    if (!m_instance) return VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface((SDL_Window*)windowHandle, m_instance, nullptr, &surface)) {
        std::cerr << "[VulkanBridge] Failed to create surface: " << SDL_GetError() << std::endl;
        return VK_NULL_HANDLE;
    }
    return surface;
}

uint32_t VulkanBridge::FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties, bool fallbackToZero) {
    if (!m_physicalDevice) return 0;
    
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProperties);
    
    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    
    if (!fallbackToZero) return UINT32_MAX;
    std::cerr << "[VulkanBridge] Failed to find suitable memory type!" << std::endl;
    return 0;
}

void VulkanBridge::CreateImage(uint32_t width, uint32_t height, VkFormat format, VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties, VkImage& image, VkDeviceMemory& imageMemory, uint32_t mipLevels,
                               VkSampleCountFlagBits samples) {
    if (!m_device) return;
    
    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = mipLevels;
    imageInfo.arrayLayers = 1;
    imageInfo.format = format;
    imageInfo.tiling = tiling;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = usage;
    imageInfo.samples = samples;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    
    if (vkCreateImage(m_device, &imageInfo, nullptr, &image) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] failed to create image!" << std::endl;
        return;
    }
    
    VkMemoryRequirements memRequirements;
    vkGetImageMemoryRequirements(m_device, image, &memRequirements);
    
    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits, properties);
    
    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &imageMemory) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] failed to allocate image memory!" << std::endl;
        return;
    }
    
    vkBindImageMemory(m_device, image, imageMemory, 0);
}

void VulkanBridge::CreateCommandPool() {
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = m_graphicsQueueFamilyIndex;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; 
    
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] failed to create command pool!" << std::endl;
    }
}

VkCommandBuffer VulkanBridge::BeginSingleTimeCommands() {
    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = m_commandPool;
    allocInfo.commandBufferCount = 1;
    
    VkCommandBuffer commandBuffer;
    vkAllocateCommandBuffers(m_device, &allocInfo, &commandBuffer);
    
    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    
    vkBeginCommandBuffer(commandBuffer, &beginInfo);
    
    return commandBuffer;
}

void VulkanBridge::EndSingleTimeCommands(VkCommandBuffer commandBuffer) {
    vkEndCommandBuffer(commandBuffer);
    
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    
    {
        std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex());
        vkQueueSubmit(m_graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
        g_enginePerf.queueIdleWaits.fetch_add(1, std::memory_order_relaxed);
        vkQueueWaitIdle(m_graphicsQueue);
    }
    
    vkFreeCommandBuffers(m_device, m_commandPool, 1, &commandBuffer);
}

bool VulkanBridge::EnsureReadbackBuffer(VkDeviceSize imageSize) {
    if (m_readbackCapacity >= imageSize && m_readbackBuffer != VK_NULL_HANDLE) return true;
    // Staging buffer is kept mapped between frames; only a larger image regrows it.
    if (m_readbackBuffer != VK_NULL_HANDLE) {
        // A submitted scene may still copy into the old buffer.
        {
            std::lock_guard<std::recursive_mutex> qlock(VulkanQueueMutex());
            g_enginePerf.queueIdleWaits.fetch_add(1, std::memory_order_relaxed);
            vkQueueWaitIdle(m_graphicsQueue);
        }
        vkUnmapMemory(m_device, m_readbackMemory);
        vkDestroyBuffer(m_device, m_readbackBuffer, nullptr);
        vkFreeMemory(m_device, m_readbackMemory, nullptr);
        m_readbackBuffer = VK_NULL_HANDLE;
        m_readbackMemory = VK_NULL_HANDLE;
        m_readbackMapped = nullptr;
        m_readbackCapacity = 0;
    }

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = imageSize;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_readbackBuffer) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create readback buffer!" << std::endl;
        m_readbackBuffer = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryRequirements memRequirements;
    vkGetBufferMemoryRequirements(m_device, m_readbackBuffer, &memRequirements);

    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    // Prefer cached system memory: the first HOST_VISIBLE type is often the
    // device-local BAR heap, and reading a frame back through it is slow.
    allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, false);
    if (allocInfo.memoryTypeIndex == UINT32_MAX) {
        allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    // A cached type need not be coherent: ReadbackData then invalidates before reading.
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
    m_readbackCoherent = allocInfo.memoryTypeIndex < memProps.memoryTypeCount &&
        (memProps.memoryTypes[allocInfo.memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_readbackMemory) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to allocate readback memory!" << std::endl;
        vkDestroyBuffer(m_device, m_readbackBuffer, nullptr);
        m_readbackBuffer = VK_NULL_HANDLE;
        m_readbackMemory = VK_NULL_HANDLE;
        return false;
    }

    vkBindBufferMemory(m_device, m_readbackBuffer, m_readbackMemory, 0);
    vkMapMemory(m_device, m_readbackMemory, 0, VK_WHOLE_SIZE, 0, &m_readbackMapped);
    m_readbackCapacity = imageSize;
    return m_readbackMapped != nullptr;
}

bool VulkanBridge::RecordReadback(VkCommandBuffer commandBuffer, VkImage image, uint32_t width, uint32_t height,
                                  bool alreadyTransferSrc) {
    if (!m_device || !commandBuffer || !image) return false;
    if (!EnsureReadbackBuffer((VkDeviceSize)width * height * 4)) return false;

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; // render pass's final layout
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    if (!alreadyTransferSrc)
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region = {};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {width, height, 1};

    vkCmdCopyImageToBuffer(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readbackBuffer, 1, &region);

    // Make the copy visible to host reads once the submit completes.
    VkBufferMemoryBarrier hostBarrier = {};
    hostBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    hostBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    hostBarrier.buffer = m_readbackBuffer;
    hostBarrier.offset = 0;
    hostBarrier.size = VK_WHOLE_SIZE;

    // Transition back (Optional, effectively)
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    if (alreadyTransferSrc) {
        // The image stays in TRANSFER_SRC_OPTIMAL.
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 0, nullptr, 1, &hostBarrier, 0, nullptr);
    } else {
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                             0, 0, nullptr, 1, &hostBarrier, 1, &barrier);
    }
    ++m_readbackGeneration;
    return true;
}

const uint8_t* VulkanBridge::ReadbackData(VkDeviceSize size) {
    if (!m_readbackMapped || size > m_readbackCapacity) return nullptr;
    if (!m_readbackCoherent) {
        VkMappedMemoryRange range = {};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = m_readbackMemory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        vkInvalidateMappedMemoryRanges(m_device, 1, &range);
    }
    return (const uint8_t*)m_readbackMapped;
}

void VulkanBridge::ReadbackImage(VkImage image, uint32_t width, uint32_t height, std::vector<uint8_t>& outPixels) {
    if (!m_device) return;
    const VkDeviceSize imageSize = (VkDeviceSize)width * height * 4;
    if (!EnsureReadbackBuffer(imageSize)) return;
    VkCommandBuffer commandBuffer = BeginSingleTimeCommands();
    const bool recorded = RecordReadback(commandBuffer, image, width, height);
    EndSingleTimeCommands(commandBuffer);
    const uint8_t* data = recorded ? ReadbackData(imageSize) : nullptr;
    if (!data) return;
    outPixels.resize(imageSize);
    memcpy(outPixels.data(), data, (size_t)imageSize);
}

void VulkanBridge::ReadbackTransferSrcImage(VkImage image, uint32_t width, uint32_t height, std::vector<uint8_t>& outPixels) {
    if (!m_device) return;
    const VkDeviceSize imageSize = (VkDeviceSize)width * height * 4;
    if (!EnsureReadbackBuffer(imageSize)) return;
    VkCommandBuffer commandBuffer = BeginSingleTimeCommands();
    const bool recorded = RecordReadback(commandBuffer, image, width, height, true);
    EndSingleTimeCommands(commandBuffer);
    const uint8_t* data = recorded ? ReadbackData(imageSize) : nullptr;
    if (!data) return;
    outPixels.resize(imageSize);
    memcpy(outPixels.data(), data, (size_t)imageSize);
}

bool VulkanBridge::ReadbackDepthImage(VkImage image, uint32_t width, uint32_t height,
                                     uint8_t* destination, uint32_t bits, uint32_t pitch) {
    if (!m_device || !image || !destination || (bits != 16 && bits != 32) ||
        (uint64_t)pitch < (uint64_t)width * (bits / 8)) return false;
    const VkFormat format = FindDepthFormat();
    const size_t texel = format == VK_FORMAT_D16_UNORM ? 2 : 4;
    const VkDeviceSize size = (VkDeviceSize)width * height * texel;
    if (!EnsureReadbackBuffer(size)) return false;
    VkCommandBuffer cmd = BeginSingleTimeCommands();
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
        (format == VK_FORMAT_D24_UNORM_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    barrier.subresourceRange.levelCount = barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readbackBuffer, 1, &region);
    VkBufferMemoryBarrier host{};
    host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    host.buffer = m_readbackBuffer;
    host.size = VK_WHOLE_SIZE;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, stages | VK_PIPELINE_STAGE_HOST_BIT,
                         0, 0, nullptr, 1, &host, 1, &barrier);
    // This buffer is shared with colour readbacks: invalidate their saved generation.
    ++m_readbackGeneration;
    EndSingleTimeCommands(cmd);
    const uint8_t* src = ReadbackData(size);
    if (!src) return false;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t)y * width + x;
            double depth;
            if (format == VK_FORMAT_D16_UNORM) {
                uint16_t raw;
                memcpy(&raw, src + i * 2, 2);
                depth = raw / 65535.0;
            } else if (format == VK_FORMAT_D24_UNORM_S8_UINT) {
                uint32_t raw;
                memcpy(&raw, src + i * 4, 4);
                depth = (raw & 0xFFFFFFu) / 16777215.0;
            } else {
                float raw;
                memcpy(&raw, src + i * 4, 4);
                depth = raw;
            }
            uint8_t* out = destination + (size_t)y * pitch + (size_t)x * (bits / 8);
            if (bits == 16) {
                const uint16_t raw = DepthConversion::FromNormalized<uint16_t>(depth);
                memcpy(out, &raw, 2);
            } else {
                const uint32_t raw = DepthConversion::FromNormalized<uint32_t>(depth);
                memcpy(out, &raw, 4);
            }
        }
    }
    return true;
}

uint8_t* VulkanBridge::ColorStaging(VkDeviceSize size) {
    if (!m_device || !size) return nullptr;
    if (m_colorStagingCapacity < size) {
        if (m_colorStaging != VK_NULL_HANDLE) {
            vkUnmapMemory(m_device, m_colorStagingMemory);
            vkDestroyBuffer(m_device, m_colorStaging, nullptr);
            vkFreeMemory(m_device, m_colorStagingMemory, nullptr);
            m_colorStaging = VK_NULL_HANDLE;
            m_colorStagingMemory = VK_NULL_HANDLE;
            m_colorStagingMapped = nullptr;
            m_colorStagingCapacity = 0;
        }
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = size;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_colorStaging) != VK_SUCCESS) {
            m_colorStaging = VK_NULL_HANDLE;
            return nullptr;
        }
        VkMemoryRequirements memRequirements;
        vkGetBufferMemoryRequirements(m_device, m_colorStaging, &memRequirements);
        VkMemoryAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memRequirements.size;
        allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_colorStagingMemory) != VK_SUCCESS) {
            vkDestroyBuffer(m_device, m_colorStaging, nullptr);
            m_colorStaging = VK_NULL_HANDLE;
            m_colorStagingMemory = VK_NULL_HANDLE;
            return nullptr;
        }
        vkBindBufferMemory(m_device, m_colorStaging, m_colorStagingMemory, 0);
        vkMapMemory(m_device, m_colorStagingMemory, 0, size, 0, &m_colorStagingMapped);
        m_colorStagingCapacity = size;
    }
    return static_cast<uint8_t*>(m_colorStagingMapped);
}

void VulkanBridge::RecordColorUpload(VkCommandBuffer cmd, VkImage image, uint32_t width, uint32_t rowBegin, uint32_t rows) {
    if (!cmd || !image || !rows || m_colorStaging == VK_NULL_HANDLE ||
        (VkDeviceSize)width * rows * 4 > m_colorStagingCapacity) return;
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; // other rows are kept
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, (int32_t)rowBegin, 0};
    region.imageExtent = {width, rows, 1};
    vkCmdCopyBufferToImage(cmd, m_colorStaging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void VulkanBridge::UploadImage(VkImage image, uint32_t width, uint32_t height, const uint8_t* rgba) {
    if (!m_device || !image || !rgba) return;

    VkDeviceSize imageSize = (VkDeviceSize)width * height * 4;
    if (m_uploadCapacity < imageSize) {
        if (m_uploadBuffer != VK_NULL_HANDLE) {
            vkUnmapMemory(m_device, m_uploadMemory);
            vkDestroyBuffer(m_device, m_uploadBuffer, nullptr);
            vkFreeMemory(m_device, m_uploadMemory, nullptr);
            m_uploadBuffer = VK_NULL_HANDLE;
            m_uploadMemory = VK_NULL_HANDLE;
            m_uploadMapped = nullptr;
            m_uploadCapacity = 0;
        }

        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = imageSize;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_uploadBuffer) != VK_SUCCESS) {
            std::cerr << "[VulkanBridge] Failed to create upload buffer!" << std::endl;
            m_uploadBuffer = VK_NULL_HANDLE;
            return;
        }

        VkMemoryRequirements memRequirements;
        vkGetBufferMemoryRequirements(m_device, m_uploadBuffer, &memRequirements);
        VkMemoryAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memRequirements.size;
        allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_uploadMemory) != VK_SUCCESS) {
            std::cerr << "[VulkanBridge] Failed to allocate upload memory!" << std::endl;
            vkDestroyBuffer(m_device, m_uploadBuffer, nullptr);
            m_uploadBuffer = VK_NULL_HANDLE;
            m_uploadMemory = VK_NULL_HANDLE;
            return;
        }
        vkBindBufferMemory(m_device, m_uploadBuffer, m_uploadMemory, 0);
        vkMapMemory(m_device, m_uploadMemory, 0, imageSize, 0, &m_uploadMapped);
        m_uploadCapacity = imageSize;
    }
    memcpy(m_uploadMapped, rgba, (size_t)imageSize);

    VkCommandBuffer commandBuffer = BeginSingleTimeCommands();

    // Old contents are replaced wholesale, so the source layout doesn't matter.
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(commandBuffer, m_uploadBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    EndSingleTimeCommands(commandBuffer);
}

void VulkanBridge::PrepareDepthImage(VkImage image) {
    if (!m_device || !image) return;
    VkFormat depthFormat = FindDepthFormat();
    bool hasStencil = depthFormat == VK_FORMAT_D24_UNORM_S8_UINT;

    VkCommandBuffer commandBuffer = BeginSingleTimeCommands();
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    EndSingleTimeCommands(commandBuffer);
}

void VulkanBridge::UploadDepthImage(VkImage image, uint32_t width, uint32_t height, const void* zValues,
                                    uint32_t rowBegin, uint32_t rowEnd, bool preserveOthers, uint32_t sourceBits, uint32_t sourcePitch) {
    if (!m_device || !image || !zValues || (sourceBits != 16 && sourceBits != 32)) return;
    const bool perf = PerfReportEnabled();
    const uint64_t startNs = perf ? PerfNowNs() : 0;
    rowEnd = std::min(rowEnd, height);
    if (rowBegin >= rowEnd) return;
    if (!preserveOthers) { rowBegin = 0; rowEnd = height; }
    if ((uint64_t)sourcePitch < (uint64_t)width * (sourceBits / 8)) return;
    const uint32_t rows = rowEnd - rowBegin;
    const auto* src = static_cast<const uint8_t*>(zValues) + (size_t)rowBegin * sourcePitch;
    height = rows;
    VkFormat depthFormat = FindDepthFormat();
    bool hasStencil = depthFormat == VK_FORMAT_D24_UNORM_S8_UINT;

    // Buffer layout for the depth aspect: D16 = uint16, D24 = uint32 (low 24 bits), D32F = float.
    const size_t count = (size_t)width * height;
    const size_t texel = depthFormat == VK_FORMAT_D16_UNORM ? 2 : 4;
    VkDeviceSize imageSize = (VkDeviceSize)count * texel;
    if (m_uploadCapacity < imageSize) {
        if (m_uploadBuffer != VK_NULL_HANDLE) {
            vkUnmapMemory(m_device, m_uploadMemory);
            vkDestroyBuffer(m_device, m_uploadBuffer, nullptr);
            vkFreeMemory(m_device, m_uploadMemory, nullptr);
            m_uploadBuffer = VK_NULL_HANDLE;
            m_uploadMemory = VK_NULL_HANDLE;
            m_uploadMapped = nullptr;
            m_uploadCapacity = 0;
        }
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = imageSize;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_uploadBuffer) != VK_SUCCESS) {
            m_uploadBuffer = VK_NULL_HANDLE;
            return;
        }
        VkMemoryRequirements memRequirements;
        vkGetBufferMemoryRequirements(m_device, m_uploadBuffer, &memRequirements);
        VkMemoryAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memRequirements.size;
        allocInfo.memoryTypeIndex = FindMemoryType(memRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_uploadMemory) != VK_SUCCESS) {
            vkDestroyBuffer(m_device, m_uploadBuffer, nullptr);
            m_uploadBuffer = VK_NULL_HANDLE;
            m_uploadMemory = VK_NULL_HANDLE;
            return;
        }
        vkBindBufferMemory(m_device, m_uploadBuffer, m_uploadMemory, 0);
        vkMapMemory(m_device, m_uploadMemory, 0, imageSize, 0, &m_uploadMapped);
        m_uploadCapacity = imageSize;
    }

    const uint64_t allocatedNs = perf ? PerfNowNs() : 0;
    uint8_t* dst = static_cast<uint8_t*>(m_uploadMapped);
    if (depthFormat == VK_FORMAT_D32_SFLOAT) {
        // Convert in cached RAM, then stream a single copy to mapped GPU memory.
        // The generic loop's variable-size memcpy per pixel prevented vectorization
        // and performed poorly when writing the mapped allocation directly.
        thread_local std::vector<float> converted;
        converted.resize(count);
        if (sourceBits == 32)
            DepthConversion::RowsToFloat<uint32_t>(src, converted.data(), width, rows, sourcePitch);
        else
            DepthConversion::RowsToFloat<uint16_t>(src, converted.data(), width, rows, sourcePitch);
        memcpy(dst, converted.data(), count * sizeof(float));
    } else if (sourceBits == 16 && depthFormat == VK_FORMAT_D16_UNORM) {
        for (uint32_t y = 0; y < rows; ++y)
            memcpy(dst + (size_t)y * width * 2, src + (size_t)y * sourcePitch, (size_t)width * 2);
    } else for (size_t i = 0; i < count; i++) {
        uint32_t raw = 0;
        memcpy(&raw, src + (i / width) * sourcePitch + (i % width) * (sourceBits / 8), sourceBits / 8);
        const uint64_t maxZ = sourceBits == 32 ? 0xFFFFFFFFull : 0xFFFFull;
        if (depthFormat == VK_FORMAT_D16_UNORM) {
            const uint16_t v = (uint16_t)(((uint64_t)raw * 0xFFFF + maxZ / 2) / maxZ);
            memcpy(dst + i * 2, &v, 2);
        } else if (depthFormat == VK_FORMAT_D24_UNORM_S8_UINT) {
            const uint32_t v = (uint32_t)(((uint64_t)raw * 0xFFFFFF + maxZ / 2) / maxZ);
            memcpy(dst + i * 4, &v, 4);
        } else {
            const float v = (float)((double)raw / (double)maxZ);
            memcpy(dst + i * 4, &v, 4);
        }
    }

    const uint64_t convertedNs = perf ? PerfNowNs() : 0;
    VkCommandBuffer commandBuffer = BeginSingleTimeCommands();
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = preserveOthers ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                       : VK_IMAGE_LAYOUT_UNDEFINED; // UNDEFINED: every texel replaced
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = preserveOthers
        ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    const VkPipelineStageFlags depthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(commandBuffer, preserveOthers ? depthStages : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, (int32_t)rowBegin, 0};
    region.imageExtent = {width, rows, 1};
    vkCmdCopyBufferToImage(commandBuffer, m_uploadBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, depthStages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    const uint64_t recordedNs = perf ? PerfNowNs() : 0;
    EndSingleTimeCommands(commandBuffer);
    if (perf) {
        const uint64_t endNs = PerfNowNs();
        static uint64_t windowNs = startNs, calls = 0, pixels = 0;
        static uint64_t allocNs = 0, convertNs = 0, recordNs = 0, submitWaitNs = 0;
        ++calls;
        pixels += count;
        allocNs += allocatedNs - startNs;
        convertNs += convertedNs - allocatedNs;
        recordNs += recordedNs - convertedNs;
        submitWaitNs += endNs - recordedNs;
        if (endNs - windowNs >= 2000000000ull) {
            const double denom = 1e6 * calls;
            std::fprintf(stderr, "[DEPTH PERF] uploads=%llu sourceBits=%u gpuFormat=%d pixels/upload=%.0f ms/upload: alloc=%.3f convert=%.3f record=%.3f submitWait=%.3f\n",
                (unsigned long long)calls, sourceBits, (int)depthFormat, (double)pixels / calls,
                allocNs / denom, convertNs / denom, recordNs / denom, submitWaitNs / denom);
            windowNs = endNs;
            calls = pixels = allocNs = convertNs = recordNs = submitWaitNs = 0;
        }
    }
}

// --- D3D Rendering Helpers ---

VkImageView VulkanBridge::CreateImageView(VkImage image, VkFormat format, uint32_t mipLevels) {
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = mipLevels;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;

    VkImageView imageView;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create image view" << std::endl;
        return VK_NULL_HANDLE;
    }

    return imageView;
}

VkFormat VulkanBridge::FindDepthFormat() {
    VkFormat candidates[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM };
    for (auto fmt : candidates) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(m_physicalDevice, fmt, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            return fmt;
        }
    }
    return VK_FORMAT_D16_UNORM; // fallback, universally supported
}

VkRenderPass VulkanBridge::CreateRenderPass(VkFormat colorFormat) {
    // Depth attachment
    VkFormat depthFormat = FindDepthFormat();

    VkAttachmentDescription attachments[2] = {};

    // Color attachment [0]
    attachments[0].format = colorFormat;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    // Both attachments LOAD: a D3D render target and z-buffer keep their contents
    // across BeginScene/EndScene and only change on an explicit Clear. BeginScene
    // brings the colour image in as COLOR_ATTACHMENT_OPTIMAL (ReadbackImage/UploadImage
    // leave it there) and the depth image stays DEPTH_STENCIL_ATTACHMENT_OPTIMAL.
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    // Depth attachment [1]
    attachments[1].format = depthFormat;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthAttachmentRef{};
    depthAttachmentRef.attachment = 1;
    depthAttachmentRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    VkSubpassDependency dependencies[2] = {};
    // Color dependency
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].srcAccessMask = 0;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    // Depth dependency
    dependencies[1].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].dstSubpass = 0;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].srcAccessMask = 0;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 2;
    renderPassInfo.pAttachments = attachments;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 2;
    renderPassInfo.pDependencies = dependencies;

    VkRenderPass renderPass;
    if (vkCreateRenderPass(m_device, &renderPassInfo, nullptr, &renderPass) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create render pass" << std::endl;
        return VK_NULL_HANDLE;
    }

    return renderPass;
}

VkFramebuffer VulkanBridge::CreateFramebuffer(VkRenderPass renderPass, VkImageView imageView, uint32_t width, uint32_t height) {
    VkImageView attachments[] = {imageView};

    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = renderPass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = attachments;
    framebufferInfo.width = width;
    framebufferInfo.height = height;
    framebufferInfo.layers = 1;

    VkFramebuffer framebuffer;
    if (vkCreateFramebuffer(m_device, &framebufferInfo, nullptr, &framebuffer) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create framebuffer" << std::endl;
        return VK_NULL_HANDLE;
    }

    return framebuffer;
}

VkFramebuffer VulkanBridge::CreateFramebuffer(VkRenderPass renderPass, VkImageView imageView, VkImageView depthImageView, uint32_t width, uint32_t height) {
    VkImageView attachments[] = {imageView, depthImageView};

    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = renderPass;
    framebufferInfo.attachmentCount = 2;
    framebufferInfo.pAttachments = attachments;
    framebufferInfo.width = width;
    framebufferInfo.height = height;
    framebufferInfo.layers = 1;

    VkFramebuffer framebuffer;
    if (vkCreateFramebuffer(m_device, &framebufferInfo, nullptr, &framebuffer) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create framebuffer (with depth)" << std::endl;
        return VK_NULL_HANDLE;
    }

    return framebuffer;
}

VkCommandBuffer VulkanBridge::AllocateCommandBuffer() {
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = m_commandPool;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer commandBuffer;
    if (vkAllocateCommandBuffers(m_device, &allocInfo, &commandBuffer) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to allocate command buffer" << std::endl;
        return VK_NULL_HANDLE;
    }

    return commandBuffer;
}

void VulkanBridge::FreeCommandBuffer(VkCommandBuffer commandBuffer) {
    if (commandBuffer && m_device && m_commandPool) vkFreeCommandBuffers(m_device, m_commandPool, 1, &commandBuffer);
}

// --- Graphics Pipeline Creation ---

VkShaderModule VulkanBridge::CreateShaderModule(const std::vector<uint32_t>& code) {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size() * sizeof(uint32_t);
    createInfo.pCode = code.data();

    VkShaderModule shaderModule;
    if (vkCreateShaderModule(m_device, &createInfo, nullptr, &shaderModule) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create shader module" << std::endl;
        return VK_NULL_HANDLE;
    }

    return shaderModule;
}

// tnlSetLayout is used only when ioLayout is still to be created.
VkPipeline VulkanBridge::CreateGraphicsPipeline(VkRenderPass renderPass, VkPipelineLayout& ioLayout, VkDescriptorSetLayout descSetLayout,
                                               const D3DPipelineVariant& variant, VkDescriptorSetLayout tnlSetLayout) {
    // Vertex shader SPIR-V from shaders/d3d7_simple.vert, built with
    // glslc --target-env=vulkan1.0 (no -O)
    std::vector<uint32_t> vertShaderCode = {
        0x07230203, 0x00010000, 0x000D000B, 0x00000032, 0x00000000, 0x00020011, 0x00000001, 0x0006000B,
        0x00000001, 0x4C534C47, 0x6474732E, 0x3035342E, 0x00000000, 0x0003000E, 0x00000000, 0x00000001,
        0x0015000F, 0x00000000, 0x00000004, 0x6E69616D, 0x00000000, 0x0000000D, 0x00000011, 0x00000015,
        0x00000016, 0x0000001A, 0x0000001C, 0x0000001F, 0x00000021, 0x00000023, 0x00000024, 0x00000026,
        0x00000027, 0x00000029, 0x0000002A, 0x0000002E, 0x00000030, 0x00030003, 0x00000002, 0x000001C2,
        0x000A0004, 0x475F4C47, 0x4C474F4F, 0x70635F45, 0x74735F70, 0x5F656C79, 0x656E696C, 0x7269645F,
        0x69746365, 0x00006576, 0x00080004, 0x475F4C47, 0x4C474F4F, 0x6E695F45, 0x64756C63, 0x69645F65,
        0x74636572, 0x00657669, 0x00040005, 0x00000004, 0x6E69616D, 0x00000000, 0x00060005, 0x0000000B,
        0x505F6C67, 0x65567265, 0x78657472, 0x00000000, 0x00060006, 0x0000000B, 0x00000000, 0x505F6C67,
        0x7469736F, 0x006E6F69, 0x00070006, 0x0000000B, 0x00000001, 0x505F6C67, 0x746E696F, 0x657A6953,
        0x00000000, 0x00070006, 0x0000000B, 0x00000002, 0x435F6C67, 0x4470696C, 0x61747369, 0x0065636E,
        0x00070006, 0x0000000B, 0x00000003, 0x435F6C67, 0x446C6C75, 0x61747369, 0x0065636E, 0x00030005,
        0x0000000D, 0x00000000, 0x00050005, 0x00000011, 0x6F506E69, 0x69746973, 0x00006E6F, 0x00050005,
        0x00000015, 0x67617266, 0x6F6C6F43, 0x00000072, 0x00040005, 0x00000016, 0x6F436E69, 0x00726F6C,
        0x00060005, 0x0000001A, 0x67617266, 0x43786554, 0x64726F6F, 0x00000000, 0x00050005, 0x0000001C,
        0x65546E69, 0x6F6F4378, 0x00006472, 0x00040005, 0x0000001F, 0x67617266, 0x00676F46, 0x00040005,
        0x00000021, 0x6F466E69, 0x00000067, 0x00060005, 0x00000023, 0x67617266, 0x43786554, 0x64726F6F,
        0x00000031, 0x00050005, 0x00000024, 0x65546E69, 0x6F6F4378, 0x00316472, 0x00060005, 0x00000026,
        0x67617266, 0x43786554, 0x64726F6F, 0x00000032, 0x00050005, 0x00000027, 0x65546E69, 0x6F6F4378,
        0x00326472, 0x00060005, 0x00000029, 0x67617266, 0x63657053, 0x72616C75, 0x00000000, 0x00050005,
        0x0000002A, 0x70536E69, 0x6C756365, 0x00007261, 0x00050005, 0x0000002E, 0x67617266, 0x51786554,
        0x00000000, 0x00040005, 0x00000030, 0x65546E69, 0x00005178, 0x00030047, 0x0000000B, 0x00000002,
        0x00050048, 0x0000000B, 0x00000000, 0x0000000B, 0x00000000, 0x00050048, 0x0000000B, 0x00000001,
        0x0000000B, 0x00000001, 0x00050048, 0x0000000B, 0x00000002, 0x0000000B, 0x00000003, 0x00050048,
        0x0000000B, 0x00000003, 0x0000000B, 0x00000004, 0x00040047, 0x00000011, 0x0000001E, 0x00000000,
        0x00040047, 0x00000015, 0x0000001E, 0x00000000, 0x00040047, 0x00000016, 0x0000001E, 0x00000001,
        0x00040047, 0x0000001A, 0x0000001E, 0x00000001, 0x00040047, 0x0000001C, 0x0000001E, 0x00000002,
        0x00040047, 0x0000001F, 0x0000001E, 0x00000002, 0x00040047, 0x00000021, 0x0000001E, 0x00000003,
        0x00040047, 0x00000023, 0x0000001E, 0x00000003, 0x00040047, 0x00000024, 0x0000001E, 0x00000004,
        0x00040047, 0x00000026, 0x0000001E, 0x00000004, 0x00040047, 0x00000027, 0x0000001E, 0x00000005,
        0x00040047, 0x00000029, 0x0000001E, 0x00000005, 0x00040047, 0x0000002A, 0x0000001E, 0x00000006,
        0x00040047, 0x0000002E, 0x0000001E, 0x00000006, 0x00040047, 0x00000030, 0x0000001E, 0x00000007,
        0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
        0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008, 0x00000020, 0x00000000,
        0x0004002B, 0x00000008, 0x00000009, 0x00000001, 0x0004001C, 0x0000000A, 0x00000006, 0x00000009,
        0x0006001E, 0x0000000B, 0x00000007, 0x00000006, 0x0000000A, 0x0000000A, 0x00040020, 0x0000000C,
        0x00000003, 0x0000000B, 0x0004003B, 0x0000000C, 0x0000000D, 0x00000003, 0x00040015, 0x0000000E,
        0x00000020, 0x00000001, 0x0004002B, 0x0000000E, 0x0000000F, 0x00000000, 0x00040020, 0x00000010,
        0x00000001, 0x00000007, 0x0004003B, 0x00000010, 0x00000011, 0x00000001, 0x00040020, 0x00000013,
        0x00000003, 0x00000007, 0x0004003B, 0x00000013, 0x00000015, 0x00000003, 0x0004003B, 0x00000010,
        0x00000016, 0x00000001, 0x00040017, 0x00000018, 0x00000006, 0x00000002, 0x00040020, 0x00000019,
        0x00000003, 0x00000018, 0x0004003B, 0x00000019, 0x0000001A, 0x00000003, 0x00040020, 0x0000001B,
        0x00000001, 0x00000018, 0x0004003B, 0x0000001B, 0x0000001C, 0x00000001, 0x00040020, 0x0000001E,
        0x00000003, 0x00000006, 0x0004003B, 0x0000001E, 0x0000001F, 0x00000003, 0x00040020, 0x00000020,
        0x00000001, 0x00000006, 0x0004003B, 0x00000020, 0x00000021, 0x00000001, 0x0004003B, 0x00000019,
        0x00000023, 0x00000003, 0x0004003B, 0x0000001B, 0x00000024, 0x00000001, 0x0004003B, 0x00000019,
        0x00000026, 0x00000003, 0x0004003B, 0x0000001B, 0x00000027, 0x00000001, 0x0004003B, 0x00000013,
        0x00000029, 0x00000003, 0x0004003B, 0x00000010, 0x0000002A, 0x00000001, 0x00040017, 0x0000002C,
        0x00000006, 0x00000003, 0x00040020, 0x0000002D, 0x00000003, 0x0000002C, 0x0004003B, 0x0000002D,
        0x0000002E, 0x00000003, 0x00040020, 0x0000002F, 0x00000001, 0x0000002C, 0x0004003B, 0x0000002F,
        0x00000030, 0x00000001, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200F8,
        0x00000005, 0x0004003D, 0x00000007, 0x00000012, 0x00000011, 0x00050041, 0x00000013, 0x00000014,
        0x0000000D, 0x0000000F, 0x0003003E, 0x00000014, 0x00000012, 0x0004003D, 0x00000007, 0x00000017,
        0x00000016, 0x0003003E, 0x00000015, 0x00000017, 0x0004003D, 0x00000018, 0x0000001D, 0x0000001C,
        0x0003003E, 0x0000001A, 0x0000001D, 0x0004003D, 0x00000006, 0x00000022, 0x00000021, 0x0003003E,
        0x0000001F, 0x00000022, 0x0004003D, 0x00000018, 0x00000025, 0x00000024, 0x0003003E, 0x00000023,
        0x00000025, 0x0004003D, 0x00000018, 0x00000028, 0x00000027, 0x0003003E, 0x00000026, 0x00000028,
        0x0004003D, 0x00000007, 0x0000002B, 0x0000002A, 0x0003003E, 0x00000029, 0x0000002B, 0x0004003D,
        0x0000002C, 0x00000031, 0x00000030, 0x0003003E, 0x0000002E, 0x00000031, 0x000100FD, 0x00010038
    };

    // Fragment shader SPIR-V: shaders/d3d7_simple.frag, built by tools/embed-shaders.sh.
    std::vector<uint32_t> fragShaderCode(std::begin(kD3D7SimpleFragSpv), std::end(kD3D7SimpleFragSpv));

    const bool tnl = variant.tnlStride != 0;
    if (tnl) vertShaderCode.assign(std::begin(kD3D7TnlVertSpv), std::end(kD3D7TnlVertSpv));
    VkShaderModule vertShader = CreateShaderModule(vertShaderCode);
    VkShaderModule fragShader = CreateShaderModule(fragShaderCode);

    VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
    vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertShaderStageInfo.module = vertShader;
    vertShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
    fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragShaderStageInfo.module = fragShader;
    fragShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

    // Vertex input: position (16 bytes) + color (4 bytes) + texture coords (8 bytes) + fog (4 bytes)
    // + stage 1 and stage 2 texture coords (8 bytes each) + specular (4 bytes)
    // + per-stage projected-coordinate divisors (12 bytes) = 64 bytes
    VkVertexInputBindingDescription bindingDescription{};
    bindingDescription.binding = 0;
    bindingDescription.stride = 64; // must match UnpackedVertex in d3d_internal.cpp
    bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributeDescriptions[8]{};
    // Position (xyzrhw)
    attributeDescriptions[0].binding = 0;
    attributeDescriptions[0].location = 0;
    attributeDescriptions[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attributeDescriptions[0].offset = 0;
    // Color (ARGB as R8G8B8A8)
    attributeDescriptions[1].binding = 0;
    attributeDescriptions[1].location = 1;
    attributeDescriptions[1].format = VK_FORMAT_R8G8B8A8_UNORM;
    attributeDescriptions[1].offset = 16;
    // Texture Coordinates (uv)
    attributeDescriptions[2].binding = 0;
    attributeDescriptions[2].location = 2;
    attributeDescriptions[2].format = VK_FORMAT_R32G32_SFLOAT;
    attributeDescriptions[2].offset = 20;
    // Fog factor (1 = unfogged)
    attributeDescriptions[3].binding = 0;
    attributeDescriptions[3].location = 3;
    attributeDescriptions[3].format = VK_FORMAT_R32_SFLOAT;
    attributeDescriptions[3].offset = 28;
    // Stage 1 texture coordinates
    attributeDescriptions[4].binding = 0;
    attributeDescriptions[4].location = 4;
    attributeDescriptions[4].format = VK_FORMAT_R32G32_SFLOAT;
    attributeDescriptions[4].offset = 32;
    // Stage 2 texture coordinates
    attributeDescriptions[5].binding = 0;
    attributeDescriptions[5].location = 5;
    attributeDescriptions[5].format = VK_FORMAT_R32G32_SFLOAT;
    attributeDescriptions[5].offset = 40;
    // Specular colour (as the diffuse)
    attributeDescriptions[6].binding = 0;
    attributeDescriptions[6].location = 6;
    attributeDescriptions[6].format = VK_FORMAT_R8G8B8A8_UNORM;
    attributeDescriptions[6].offset = 48;
    // Projected texture coordinate divisors, one per stage
    attributeDescriptions[7].binding = 0;
    attributeDescriptions[7].location = 7;
    attributeDescriptions[7].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescriptions[7].offset = 52;

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = 8;
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions;
    if (tnl) {
        bindingDescription.stride = variant.tnlStride;
        for (uint32_t i = 0; i < 7; i++) {
            attributeDescriptions[i].binding = 0;
            attributeDescriptions[i].location = i;
            attributeDescriptions[i].format = variant.tnlFormat[i];
            attributeDescriptions[i].offset = variant.tnlOffset[i];
        }
        vertexInputInfo.vertexAttributeDescriptionCount = 7;
    }

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = variant.cullMode;
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = variant.samples;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = variant.blendEnable ? VK_TRUE : VK_FALSE;
    colorBlendAttachment.srcColorBlendFactor = variant.srcFactor;
    colorBlendAttachment.dstColorBlendFactor = variant.dstFactor;
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.srcAlphaBlendFactor = variant.srcFactor;
    colorBlendAttachment.dstAlphaBlendFactor = variant.dstFactor;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = variant.depthTest ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = variant.depthWrite ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp = variant.depthCompare;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;
    depthStencil.minDepthBounds = 0.0f;
    depthStencil.maxDepthBounds = 1.0f;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    if (ioLayout == VK_NULL_HANDLE) {
        VkPushConstantRange stage0Range{};
        stage0Range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        stage0Range.offset = 0;
        stage0Range.size = sizeof(D3DStageConstants);

        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        // Set n holds texture stage n's texture: one sampler each. Set 3 holds the
        // vertex-shader T&L constants (shared layout, so both paths stay compatible).
        const VkDescriptorSetLayout setLayouts[4] = {descSetLayout, descSetLayout, descSetLayout, tnlSetLayout};
        if (descSetLayout != VK_NULL_HANDLE) {
            pipelineLayoutInfo.setLayoutCount = tnlSetLayout != VK_NULL_HANDLE ? 4 : 3;
            pipelineLayoutInfo.pSetLayouts = setLayouts;
        }
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &stage0Range;

        if (vkCreatePipelineLayout(m_device, &pipelineLayoutInfo, nullptr, &ioLayout) != VK_SUCCESS) {
            std::cerr << "[VulkanBridge] Failed to create pipeline layout" << std::endl;
            ioLayout = VK_NULL_HANDLE;
            vkDestroyShaderModule(m_device, vertShader, nullptr);
            vkDestroyShaderModule(m_device, fragShader, nullptr);
            return VK_NULL_HANDLE;
        }
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = ioLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline pipeline;
    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS) {
        std::cerr << "[VulkanBridge] Failed to create graphics pipeline" << std::endl;
        vkDestroyShaderModule(m_device, vertShader, nullptr);
        vkDestroyShaderModule(m_device, fragShader, nullptr);
        return VK_NULL_HANDLE;
    }

    vkDestroyShaderModule(m_device, vertShader, nullptr);
    vkDestroyShaderModule(m_device, fragShader, nullptr);

    return pipeline;
}
