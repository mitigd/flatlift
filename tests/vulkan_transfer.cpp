#include "win32/ddraw/vulkan/VulkanBridge.h"
#include <cassert>
#include <cstdio>

int main() {
    auto& bridge = VulkanBridge::Get();
    if (!bridge.InitVulkan()) {
        std::fprintf(stderr, "Vulkan device unavailable in this environment\n");
        return 77;
    }
    for (uint32_t width : {3u, 64u}) {
        const uint32_t height = 5;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        bridge.CreateImage(width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, image, memory);
        assert(image && memory);
        std::vector<uint8_t> pixels(width * height * 4), result;
        for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = (uint8_t)(i * 37 + 11);
        bridge.UploadImage(image, width, height, pixels.data());
        bridge.ReadbackImage(image, width, height, result);
        assert(result == pixels);
        /* The staging and readback buffers are reused; changed data must be visible. */
        for (auto& value : pixels) value ^= 0xa5;
        bridge.UploadImage(image, width, height, pixels.data());
        bridge.ReadbackImage(image, width, height, result);
        assert(result == pixels);
        vkDestroyImage(bridge.GetDevice(), image, nullptr);
        vkFreeMemory(bridge.GetDevice(), memory, nullptr);
    }
    puts("Vulkan: real image upload/readback and staging reuse passed");
}
