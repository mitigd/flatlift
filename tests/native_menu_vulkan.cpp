#include "menu/menu.h"
#include "menu/VulkanMenu.h"
#include "menu/MenuFrame.h"
#include "win32/ddraw/vulkan/VulkanBridge.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

int main() {
    char config[] = "/tmp/flatlift-menu-vk-XXXXXX";
    assert(mkdtemp(config)); setenv("XDG_CONFIG_HOME", config, 1);
    assert(SDL_Init(SDL_INIT_VIDEO));
    SDL_Window *window = SDL_CreateWindow("Native Vulkan menu", 1280, 720, SDL_WINDOW_HIDDEN);
    assert(window);
    fl_menu_init(window, "/test/native.exe", nullptr, nullptr);
    for (auto name : {"Scaling", "Texture filtering", "Zoom", "Host fullscreen", "FSR 1 upscaling", "FXAA", "Brightness", "Gamma"})
        fl_menu_add_choice(name, 0, name, "The game image scales inside the host window. The menu stays at host resolution.",
            "Aspect|Integer|Stretch", 0, "Preview", nullptr, nullptr);
    SDL_Event e{}; e.type = SDL_EVENT_KEY_DOWN; e.key.scancode = SDL_SCANCODE_GRAVE; e.key.mod = SDL_KMOD_RSHIFT;
    fl_menu_event(&e); fl_menu_tick();
    auto f = FlMenu::Snapshot(); assert(f && f->width == 1280 && f->height == 720);
    auto preview = fl_menu_surface(); SDL_SaveBMP(preview, "menu-native-preview.bmp"); SDL_DestroySurface(preview);

    auto& bridge = VulkanBridge::Get();
    if (!bridge.InitVulkan()) { fl_menu_shutdown(); SDL_DestroyWindow(window); SDL_Quit(); return 77; }
    auto device = bridge.GetDevice();
    void *renderer = fl_menu_vk_create(bridge.GetPhysicalDevice(), device); assert(renderer);
    // Two frames in flight, unchanged canvas reuse, resize, and framebuffer recreation.
    for (int size : {1280, 1024}) {
        SDL_SetWindowSize(window, size, 720); fl_menu_tick(); f = FlMenu::Snapshot();
        VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE;
        bridge.CreateImage(size, 720, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, image, memory);
        assert(image);
        auto view = bridge.CreateImageView(image, VK_FORMAT_R8G8B8A8_UNORM); assert(view);
        for (unsigned slot : {0u, 1u, 0u}) {
            auto cmd = bridge.BeginSingleTimeCommands();
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.image = image; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkClearColorValue clear{{0.4f, 0.3f, 0.2f, 1}};
            vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &barrier.subresourceRange);
            barrier.oldLayout = barrier.newLayout; barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            fl_menu_vk_record(renderer, cmd, view, VK_FORMAT_R8G8B8A8_UNORM, {uint32_t(size), 720}, slot);
            bridge.EndSingleTimeCommands(cmd);
            std::vector<uint8_t> pixels; bridge.ReadbackImage(image, size, 720, pixels);
            assert(pixels.size() == size_t(size) * 720 * 4);
            // Check the panel, highlights and glyphs blend over the game color.
            const float background[]{102.0f, 76.5f, 51.0f};
            for (size_t i = 0; i < pixels.size(); i += 4) {
                float alpha = f->pixels[i + 3] / 255.0f;
                for (int c = 0; c < 3; ++c) {
                    float expected = f->pixels[i + c] * alpha + background[c] * (1 - alpha);
                    assert(std::abs(pixels[i + c] - expected) <= 1.5f);
                }
            }
            // An empty point inside the panel must also reveal the game.
            size_t center = (size_t(360) * size + size / 2) * 4;
            assert(f->pixels[center + 3] > 0 && f->pixels[center + 3] < 255);
            // The game remains visible through the dimmer outside the panel.
            assert(pixels[0] > f->pixels[0] && pixels[0] < 102);
        }
        vkDeviceWaitIdle(device); fl_menu_vk_forget_views(renderer);
        vkDestroyImageView(device, view, nullptr); vkDestroyImage(device, image, nullptr); vkFreeMemory(device, memory, nullptr);
    }
    vkDeviceWaitIdle(device); fl_menu_vk_destroy(renderer);
    fl_menu_shutdown(); SDL_DestroyWindow(window); SDL_Quit(); std::filesystem::remove_all(config);
    puts("Native menu Vulkan: real alpha composition, frame slots, snapshot reuse and resize passed");
}
