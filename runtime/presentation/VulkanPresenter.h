#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vulkan/vulkan.h>
#include <vector>
#include <functional>
#include <atomic>
#include "postprocess/ColorGrade.h"

struct SDL_Window;
struct VulkanPresentDevice {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t queueFamily;
};

// Same scale modes as the source Desktop; presentation no longer needs the app.
enum class ScaleMode { None, Stretch, Integer, Aspect };

// Callback for frame timing — set by main.cpp.
// Called after each successful vkQueuePresentKHR.
extern void (*g_nativeFramePresentedCallback)();

class VulkanPresenter {
public:
    VulkanPresenter();
    ~VulkanPresenter();

    // Device/queue are borrowed; the backend retains their ownership and lifetime.
    bool Initialize(SDL_Window* window, uint32_t width, uint32_t height, const VulkanPresentDevice& device);
    void Shutdown();
    bool IsInitialized() const { return m_initialized; }
    // Serialized with presentation: UI changes never race the guest's Vulkan work.
    enum class MenuOption { Scale, Filter, Zoom, Buffering, Fsr, Fxaa, FrameRate };
    void SetMenuOption(MenuOption option, int value);

    // Overlay compositing (call after init, before present). The callback owns
    // the UI context and any frame-consumption notification; the presenter
    // retains its original layout transitions and holds the supplied mutex.
    void SetOverlayCallback(std::function<void(VkCommandBuffer, VkImageView, VkExtent2D)> draw, std::mutex* mutex) {
        m_overlayDraw = std::move(draw); m_nkMutex = mutex;
    }
    void SetScaleMode(ScaleMode mode) { m_scaleMode = mode; }
    void SetZoom(float zoom) { m_zoom = zoom; }
    void SetFrameLimiter(std::function<void()> wait) { m_waitForFrameSlot = std::move(wait); }
    VkRenderPass GetOverlayRenderPass() const { return m_overlayRenderPass; }

    // Vulkan object accessors (for overlay init).
    VkInstance       GetVkInstance()       const { return m_instance; }
    VkDevice         GetVkDevice()         const { return m_device; }
    VkPhysicalDevice GetVkPhysicalDevice() const { return m_physicalDevice; }
    VkQueue          GetVkQueue()          const { return m_queue; }
    uint32_t         GetVkQueueFamily()    const { return m_queueFamilyIndex; }
    VkCommandPool    GetVkCmdPool()        const { return m_commandPool; }


    // Texture filter mode for swapchain blit (VK_FILTER_NEAREST or VK_FILTER_LINEAR).
    void SetFilterMode(VkFilter mode) { m_filterMode = mode; }
    // Sharp bilinear: nearest-upscale by the largest whole factor that fits,
    // then bilinear the remaining (<2x) step. Overrides m_filterMode.
    void SetSharpBilinear(bool enabled) { m_sharpBilinear = enabled; }
    // AMD FidelityFX Super Resolution 1 (EASU + RCAS). Overrides m_filterMode.
    void SetFsr1(bool enabled) { m_fsr1Enabled = enabled; }
    void SetFsr1Sharpness(float stops) { m_fsr1Sharpness = stops; }
    void SetFxaa(bool enabled) { m_fxaaEnabled = enabled; }
    void SetFxaaPreset(int preset) { m_fxaaPreset = preset; }
    void SetFxaaPreserveText(bool enabled) { m_fxaaPreserveText = enabled; }
    void SetPresentVsync(bool enabled) {
        m_presentVsync = enabled;
        if (enabled && m_bufferMode == 3) {
            m_bufferMode = 1; // Triple Buffering (VSync)
        } else if (!enabled) {
            m_bufferMode = 3; // Immediate (No VSync)
        }
    }
    // Screen buffering mode:
    //   0 = Double Buffering (VSync / FIFO, 2 images)
    //   1 = Triple Buffering (VSync / FIFO, 3 images)
    //   2 = Fast VSync (Mailbox, 3 images; falls back to FIFO)
    //   3 = Immediate (No VSync; falls back to FIFO Relaxed / FIFO)
    void SetBufferMode(int mode) {
        if (mode < 0 || mode > 3) mode = 1;
        m_bufferMode = mode;
        m_presentVsync = (mode != 3);
    }
    int GetBufferMode() const { return m_bufferMode; }
    uint32_t GetActiveSwapchainImageCount() const { return m_swapchainImageCount; }
    VkPresentModeKHR GetActivePresentMode() const { return m_activePresentMode; }

    // Set SDL desktop pixels to composite on top of DDraw content.
    // Call from main loop after rendering desktop, before present.
    // Pass nullptr/zero to clear.
    void SetSdlDesktop(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t pitch,
                        int32_t dstX = 0, int32_t dstY = 0,
                        uint32_t canvasW = 0, uint32_t canvasH = 0);
    void ClearSdlDesktop() { SetSdlDesktop(nullptr, 0, 0, 0, 0, 0); }
    bool HasSdlDesktop() const { return !m_sdlDesktopPixels.empty(); }

    // The last presented frame: which source rectangle (frame pixels, after
    // zoom) landed on which swapchain rectangle. Overlay UI placed against
    // the guest picture maps through it.
    struct ContentMapping {
        bool valid = false;
        float srcX = 0, srcY = 0, srcW = 0, srcH = 0;
        float dstX = 0, dstY = 0, dstW = 0, dstH = 0;
        float outputW = 0, outputH = 0, frameW = 0, frameH = 0;
        bool WindowToCanvas(int windowW, int windowH, int canvasW, int canvasH,
                            float x, float y, float& cx, float& cy) const;
        bool CanvasToWindow(int windowW, int windowH, int canvasW, int canvasH,
                            float x, float y, float& wx, float& wy) const;
    };
    bool GetContentMapping(ContentMapping& out);

    // Present pre-converted BGRA pixels (32bpp, existing path).
    bool PresentBGRA(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, bool isUpdate = true);

    // Presents a GPU copy of a D3D frame (RGBA8, TRANSFER_SRC_OPTIMAL, left that way)
    // without reading it back: blits it to the swapchain on the shared queue.
    bool PresentGpuImage(VkImage src, uint32_t width, uint32_t height, bool isUpdate = true,
                         VkImageView srcView = VK_NULL_HANDLE);

    // GPU compute-based present — uploads raw surface data + palette, runs
    // a compute shader to convert to RGBA, blits to swapchain.
    // Avoids CPU-side pixel conversion for 8bpp/16bpp surfaces.
    bool PresentRawSurface(const uint8_t* rawPixels,       // raw surface bytes
                           const uint32_t* palette,        // resolved palette[256] 0xAABBGGRR or nullptr
                           uint32_t width, uint32_t height,
                           uint32_t pitch,                 // bytes per row of rawPixels
                           uint32_t bpp,                   // 8 or 16 (32 uses PresentBGRA path)
                           uint32_t rMask, uint32_t gMask, uint32_t bMask,
                           bool hasPalette,
                           bool isUpdate = true);

private:
    bool RecordBlitAndPresent(VkCommandBuffer cmd, uint32_t imageIndex, VkImage srcImage,
                              VkImageView srcView, uint32_t width, uint32_t height, VkFence fence,
                              bool isUpdate, bool srcIsRenderTarget);
    bool CreateSwapchain(uint32_t width, uint32_t height);
    uint32_t FindMemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const;
    void DestroySwapchain();
    bool EnsureStaging(size_t sizeBytes);
    bool EnsureUploadImage(uint32_t width, uint32_t height);
    void DestroyUploadImage();

    // Compute pipeline
    bool InitCompute();
    void ShutdownCompute();
    bool EnsureComputeOutputImage(uint32_t width, uint32_t height);

    bool RecreateIfNeeded(uint32_t width, uint32_t height, bool force = false);

    // Composite overlay onto swapchain image (must be called inside active command buffer).
    // Expects image in TRANSFER_DST_OPTIMAL, leaves in COLOR_ATTACHMENT_OPTIMAL.
    // `fromLayout` is TRANSFER_DST_OPTIMAL (after the blit) or COLOR_ATTACHMENT_OPTIMAL (after the color grade).
    void CompositeOverlay(VkImage target, VkImageView targetView, uint32_t imageIndex, VkCommandBuffer cmd,
                          VkImageLayout fromLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    // After the blit and SDL desktop composite (swapchain image in TRANSFER_DST):
    // apply the color grade, then draw the overlay. Returns the image's layout.
    VkImageLayout GradeAndCompositeOverlay(uint32_t imageIndex, VkCommandBuffer cmd);

    // Composite SDL desktop pixels onto swapchain (MessageBox, dialogs).
    // Must be called inside active command buffer after DDraw blit.
    // Expects swapchain in TRANSFER_DST_OPTIMAL, leaves it unchanged.
    void CompositeSdlDesktop(uint32_t imageIndex, VkCommandBuffer cmd, const VkImageBlit& gameBlit);

private:
    SDL_Window* m_window;
    VkInstance m_instance;
    VkPhysicalDevice m_physicalDevice;
    VkDevice m_device;
    VkQueue m_queue;
    uint32_t m_queueFamilyIndex;

    VkSurfaceKHR m_surface;
    VkSwapchainKHR m_swapchain;
    VkFormat m_swapchainFormat;
    VkExtent2D m_swapchainExtent;
    VkImage m_swapchainImages[4];
    VkImageView m_swapchainImageViews[4];
    uint32_t m_swapchainImageCount;

    VkCommandPool m_commandPool;
    VkCommandBuffer m_commandBuffers[2];
    VkSemaphore m_imageAvailable;
    VkSemaphore m_renderFinished;
    VkFence m_inFlightFences[2];
    int m_curFrame = 0;

    // Staging buffer (upload raw pixels CPU→GPU) — shared, double-buffered fences
    // serialize access. GPU work is trivial (<1ms) so the race window is tiny.
    VkBuffer m_stagingBuffer;
    VkDeviceMemory m_stagingMemory;
    size_t m_stagingSize;

    // Upload image — used by PresentBGRA (32bpp direct buffer→image copy)
    VkImage m_uploadImage;
    VkDeviceMemory m_uploadMemory;
    VkImageView m_uploadView = VK_NULL_HANDLE;
    uint32_t m_uploadWidth;
    uint32_t m_uploadHeight;

    // SDL desktop overlay — composited on top of DDraw content
    std::vector<uint8_t> m_sdlDesktopPixels;
    uint32_t m_sdlDesktopW = 0;
    uint32_t m_sdlDesktopH = 0;
    uint32_t m_sdlDesktopPitch = 0;
    int32_t m_sdlDesktopDstX = 0;
    int32_t m_sdlDesktopDstY = 0;
    uint32_t m_sdlDesktopCanvasW = 0;
    uint32_t m_sdlDesktopCanvasH = 0;
    bool m_sdlDesktopDirty = false;
    VkImage m_sdlDesktopImage = VK_NULL_HANDLE;
    VkDeviceMemory m_sdlDesktopMemory = VK_NULL_HANDLE;
    uint32_t m_sdlDesktopImgW = 0;
    uint32_t m_sdlDesktopImgH = 0;
    VkImageLayout m_sdlDesktopLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;

    // --- Compute pipeline (GPU-side conversion for 8/16bpp) ---
    bool m_computeInitialized;
    VkPipeline m_computePipeline;
    VkPipelineLayout m_computeLayout;
    VkDescriptorSetLayout m_computeDescSetLayout;
    VkDescriptorPool m_computeDescPool;
    VkDescriptorSet m_computeDescSet;

    VkBuffer m_paletteBuffer;       // staging/host-visible palette data (256 uint32)
    VkDeviceMemory m_paletteMemory;

    VkImage m_computeOutputImage;   // compute shader writes RGBA here
    VkDeviceMemory m_computeOutputMemory;
    VkImageView m_computeOutputView;
    uint32_t m_computeOutputW;
    uint32_t m_computeOutputH;

    std::function<void(VkCommandBuffer, VkImageView, VkExtent2D)> m_overlayDraw;
    std::function<void()> m_waitForFrameSlot;
    ScaleMode m_scaleMode = ScaleMode::Aspect;
    float m_zoom = 1.0f;
    std::mutex* m_nkMutex = nullptr;  // Mutex guarding overlay context (from OverlayManager)
    VkRenderPass m_overlayRenderPass = VK_NULL_HANDLE;

    // Per-game color grade (overlay Display panel), applied before the overlay.
    ColorGrade::Pass m_colorGrade;
    void* m_nativeMenu = nullptr;
    int m_menuFrameRate = 0;
    uint64_t m_menuLastFrame = 0;
    void WaitMenuFrame();
    VkPhysicalDeviceMemoryProperties m_memProps{};
    bool m_swapchainCanGrade = false;   // swapchain has TRANSFER_SRC + COLOR_ATTACHMENT usage
    // Where this frame's game image landed on the swapchain image (after zoom),
    // for the ambient fill of the bars around it.
    VkRect2D m_contentRect{};
    void NoteContentMapping(const VkImageBlit& blit, uint32_t width, uint32_t height);
    std::mutex m_contentMapMutex;
    ContentMapping m_contentMap;

    std::atomic<bool> m_initialized;
    std::mutex m_presentMutex;
    VkFilter m_filterMode = VK_FILTER_NEAREST;
    bool m_sharpBilinear = false;
    bool m_fsr1Enabled = false;
    float m_fsr1Sharpness = 0.2f;
    bool m_fxaaEnabled = false;
    int m_fxaaPreset = 1;
    bool m_fxaaPreserveText = true;
    bool m_presentVsync = true;
    bool m_swapchainVsync = true;
    int m_bufferMode = 1;
    int m_swapchainBufferMode = 1;
    VkPresentModeKHR m_activePresentMode = VK_PRESENT_MODE_FIFO_KHR;

    // Integer-prescaled intermediate for sharp bilinear (shared by the frames
    // in flight, like m_uploadImage).
    VkImage m_sharpImage = VK_NULL_HANDLE;
    VkDeviceMemory m_sharpMemory = VK_NULL_HANDLE;
    uint32_t m_sharpW = 0;
    uint32_t m_sharpH = 0;
    bool EnsureSharpImage(uint32_t width, uint32_t height);
    void DestroySharpImage();

    // AMD FidelityFX FSR 1 (EASU + RCAS) compute resources.
    bool m_fsr1Initialized = false;
    VkSampler m_fsrSampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_fsrEasuDescLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_fsrRcasDescLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_fsrEasuPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_fsrRcasPipeLayout = VK_NULL_HANDLE;
    VkPipeline m_fsrEasuPipeline = VK_NULL_HANDLE;
    VkPipeline m_fsrRcasPipeline = VK_NULL_HANDLE;
    VkDescriptorPool m_fsrDescPool = VK_NULL_HANDLE;
    VkDescriptorSet m_fsrEasuDescSets[2] = {};
    VkDescriptorSet m_fsrRcasDescSets[2] = {};
    VkBuffer m_fsrEasuUbo[2] = {};
    VkDeviceMemory m_fsrEasuUboMem[2] = {};
    VkBuffer m_fsrRcasUbo[2] = {};
    VkDeviceMemory m_fsrRcasUboMem[2] = {};
    VkImage m_fsrInterImage = VK_NULL_HANDLE;
    VkDeviceMemory m_fsrInterMem = VK_NULL_HANDLE;
    VkImageView m_fsrInterView = VK_NULL_HANDLE;
    VkImage m_fsrOutImage = VK_NULL_HANDLE;
    VkDeviceMemory m_fsrOutMem = VK_NULL_HANDLE;
    VkImageView m_fsrOutView = VK_NULL_HANDLE;
    uint32_t m_fsrImgW = 0;
    uint32_t m_fsrImgH = 0;

    // Pre-upscale FXAA 3.11 compute resources (shares m_fsrSampler & m_fsrDescPool).
    VkDescriptorSetLayout m_fxaaDescLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_fxaaPipeLayout = VK_NULL_HANDLE;
    VkPipeline m_fxaaPipeline = VK_NULL_HANDLE;
    VkDescriptorSet m_fxaaDescSets[2] = {};
    VkImage m_fxaaImage = VK_NULL_HANDLE;
    VkDeviceMemory m_fxaaMem = VK_NULL_HANDLE;
    VkImageView m_fxaaView = VK_NULL_HANDLE;
    uint32_t m_fxaaImgW = 0;
    uint32_t m_fxaaImgH = 0;

    bool InitFsr1();
    void ShutdownFsr1();
    bool EnsureFsr1Images(uint32_t width, uint32_t height);
    bool EnsureFxaaImage(uint32_t width, uint32_t height);
    void DestroyFsr1Images();
    void DestroyFxaaImage();

    // Scale src (TRANSFER_SRC layout, srcW x srcH of content) onto dst (TRANSFER_DST)
    // per `blit`, using the configured filter, sharp bilinear, or FSR 1.
    // texW/texH: src's allocated extent when it is larger than the content (a reused
    // image holding the frame in its top-left corner); 0 = same as srcW/srcH.
    void BlitScaled(VkCommandBuffer cmd, VkImage src, VkImageView srcView,
                    uint32_t srcW, uint32_t srcH,
                    VkImage dst, const VkImageBlit& blit,
                    uint32_t texW = 0, uint32_t texH = 0);
};

extern VulkanPresenter g_vulkanPresenter;
