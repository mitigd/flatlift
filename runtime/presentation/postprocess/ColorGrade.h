#pragma once
// Per-game color grade (brightness, contrast, gamma, saturation, vibrance),
// set from the overlay's Display panel and saved in the game's config, and the
// ambient fill: letterbox / pillarbox bars around a game that doesn't fill the
// screen (a 4:3 game on a 16:9 display) show a blurred, dimmed copy of the game
// instead of black.
//
// ColorGrade::Pass rewrites a presented swapchain image in place: it copies the
// image to a scratch image and draws a fullscreen pass back into it. Both
// presenters (our DDraw Vulkan presenter and the DXVK overlay hook) run it
// before drawing the overlay, so the overlay itself stays ungraded.
#include <vulkan/vulkan.h>
#include <functional>
#include <unordered_map>
#include <vector>

namespace ColorGrade {

struct Params {
    float brightness = 0.0f;   // -0.5 .. 0.5
    float contrast   = 1.0f;   //  0.5 .. 2.0
    float gamma      = 1.0f;   //  0.5 .. 2.5 (>1 brightens mid tones)
    float saturation = 1.0f;   //  0.0 .. 2.0
    float vibrance   = 0.0f;   // -1.0 .. 1.0

    bool IsNeutral() const;
    void Clamp();
};

// Thread-safe: the panel writes from the main thread, presenters read from
// their submission threads.
void SetParams(const Params& p);
Params GetParams();
bool IsActive();   // params are not neutral

// Ambient fill of the bars around the game image (per game, on by default).
struct AmbientParams {
    float intensity  = 0.55f;   // 0.00 .. 1.00
    float blur       = 0.20f;   // 0.05 .. 2.00
    float saturation = 0.80f;   // 0.00 .. 1.50
    float shadow     = 0.55f;   // 0.00 .. 1.00
    float vignette   = 0.35f;   // 0.00 .. 1.00

    void Clamp();
};

void SetAmbientFill(bool on);
bool AmbientFill();
void SetAmbientParams(const AmbientParams& p);
AmbientParams GetAmbientParams();

// Where the game image sits in the presented frame, as fractions of the frame
// (0..1, may reach past the edges). For presenters that can't see the
// placement themselves: the DXVK hook reads what the D3D8/9 Present computed.
struct ContentRect { float x0 = 0, y0 = 0, x1 = 1, y1 = 1; };
void SetPresentedContent(const ContentRect& r);
void ClearPresentedContent();      // placement unknown (game-chosen rectangle)
bool PresentedContent(ContentRect& r);

// The bars a game image at `content` (target pixels) leaves on a frame of
// `extent` are worth filling: off-screen parts are ignored, slivers don't count.
bool HasBars(const VkRect2D& content, VkExtent2D extent);

class Pass {
public:
    Pass() = default;
    ~Pass() = default;   // Shutdown() must be called while the device is alive
    Pass(const Pass&) = delete;
    Pass& operator=(const Pass&) = delete;

    // Grade `image` (extent/format of the swapchain) in place, and fill the
    // bars around `content` (the game image in target pixels; null = unknown,
    // no fill) when the ambient fill is on.
    // On entry the image is in `layout`, last touched at `srcStage`/`srcAccess`.
    // The image needs TRANSFER_SRC and COLOR_ATTACHMENT usage.
    // Returns true when recorded: the image is then in COLOR_ATTACHMENT_OPTIMAL,
    // with its writes visible to later color-attachment loads/stores.
    // Returns false when inactive or on failure: nothing recorded, layout unchanged.
    bool Record(VkDevice device, const VkPhysicalDeviceMemoryProperties& memProps,
                VkCommandBuffer cmd, VkImage image, VkImageView view,
                VkFormat format, VkExtent2D extent, const VkRect2D* content,
                VkImageLayout layout, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess);

    // Would Record() draw anything for a frame with this placement?
    static bool Wanted(const VkRect2D* content, VkExtent2D extent);

    // A swapchain image view is about to be destroyed (its frame must be done).
    void ForgetView(VkImageView view);
    // All swapchain views are about to be destroyed (device idle).
    void ForgetAllViews();
    // Destroy everything. The device must be idle with respect to our work.
    void Shutdown();

private:
    bool EnsurePipeline(VkFormat format);
    bool EnsureScratch(const VkPhysicalDeviceMemoryProperties& memProps, VkFormat format, VkExtent2D extent);
    void RecordMips(VkCommandBuffer cmd);
    VkFramebuffer FramebufferFor(VkImageView view, VkExtent2D extent);
    void Defer(std::function<void()> fn);
    void AgeDeferred();

    VkDevice m_device = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;

    VkImage m_scratch = VK_NULL_HANDLE;
    VkDeviceMemory m_scratchMemory = VK_NULL_HANDLE;
    VkImageView m_scratchView = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkFormat m_scratchFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D m_scratchExtent{};
    uint32_t m_scratchMips = 1;   // the ambient fill blurs from the coarse levels

    struct Fb { VkFramebuffer fb; VkExtent2D extent; };
    std::unordered_map<VkImageView, Fb> m_framebuffers;

    // Resources still possibly used by frames in flight; destroyed a few
    // Record() calls later (both presenters wait for older frames by then).
    struct Deferred { std::function<void()> fn; int age; };
    std::vector<Deferred> m_deferred;
};

} // namespace ColorGrade
