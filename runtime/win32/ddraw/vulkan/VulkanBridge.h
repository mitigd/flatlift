#pragma once
#include <vulkan/vulkan.h>
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include <mutex>
#include "../../../presentation/VulkanQueue.h"

class Win32Host;
struct SDL_Window;

// The D3D renderer (guest thread) and the DDraw presenter (flush/main thread) share
// one VkQueue. Vulkan requires external synchronisation of vkQueueSubmit,
// vkQueueWaitIdle and vkQueuePresentKHR on it; unsynchronised use hangs the driver.
// Fixed-function state baked into a D3D pipeline: everything Vulkan cannot
// change per draw without dynamic-state extensions.
struct D3DPipelineVariant {
    bool blendEnable = false;
    VkBlendFactor srcFactor = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dstFactor = VK_BLEND_FACTOR_ZERO;
    bool depthTest = true;
    bool depthWrite = true;
    VkCompareOp depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
    // D3DRENDERSTATE_CULLMODE as seen on screen (y down): front faces are the
    // clockwise ones, so D3DCULL_CCW culls the back and D3DCULL_CW the front.
    VkCullModeFlags cullMode = VK_CULL_MODE_NONE;
    // Vertex-shader T&L (d3d7_tnl.vert) on the game's own vertex layout: the
    // binding stride, and per input (position, normal, diffuse, specular, stage
    // 0-2 texture coordinates) its byte offset and format. Stride 0 selects the
    // CPU-transformed path (UnpackedVertex, d3d7_simple.vert).
    uint32_t tnlStride = 0;
    uint32_t tnlOffset[7] = {};
    VkFormat tnlFormat[7] = {};
    // The device's render pass sample count (FL_D3D_MSAA; d3d_msaa.h).
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};

// Fragment push constants for texture stages 0-2 (matches d3d7_simple.frag).
struct D3DStageConstants {
    uint32_t colorOp, colorArg1, colorArg2;
    uint32_t alphaOp, alphaArg1, alphaArg2;
    uint32_t alphaFunc; // D3DCMP_*; 0 = alpha test off
    uint32_t alphaRef;
    uint32_t colorKey; // COLORKEYENABLE and the stage 0 texture has a source colour key
    uint32_t fogEnable; // D3DRENDERSTATE_FOGENABLE
    uint32_t fogColor;  // D3DRENDERSTATE_FOGCOLOR (0x00RRGGBB)
    uint32_t colorOp1, colorArg1_1, colorArg2_1; // stage 1; colorOp1 = D3DTOP_DISABLE skips it
    uint32_t alphaOp1, alphaArg1_1, alphaArg2_1;
    uint32_t tfactor;   // D3DRENDERSTATE_TEXTUREFACTOR (0xAARRGGBB)
    uint32_t colorOp2, colorArg1_2, colorArg2_2; // stage 2
    uint32_t alphaOp2, alphaArg1_2, alphaArg2_2;
    float bumpMat[4];   // the D3DTOP_BUMPENVMAP stage's BUMPENVMAT00, 01, 10, 11
    float bumpLScale, bumpLOffset; // ... and its BUMPENVLSCALE / BUMPENVLOFFSET
    uint32_t specularEnable; // D3DRENDERSTATE_SPECULARENABLE
    uint32_t cubeMask;  // bit n: stage n's texture is a cube map (uploaded as a 6-face atlas)
};
static_assert(sizeof(D3DStageConstants) == 128, "push constants must match d3d7_simple.frag (and fit 128 bytes)");

class VulkanBridge {
public:
    static VulkanBridge& Get() {
        static VulkanBridge instance;
        return instance;
    }

    void Initialize(Win32Host* host);
    void SetWindow(SDL_Window *window) { m_window = window; }
    
    // Host-side helpers
    bool InitVulkan();
    VkSurfaceKHR CreateSurface(void* windowHandle); // SDL_Window* cast to void*

    // gpu=N (FL_GPU=N): index into vkEnumeratePhysicalDevices, or -1 when unset.
    static int PreferredGpuIndex();
    // Physical device names in vkEnumeratePhysicalDevices order (indices 0..N-1 for gpu=N).
    static std::vector<std::string> EnumeratePhysicalDeviceNames();
    // Lower-case hex deviceUUID of physical device `index`, the form DXVK_FILTER_DEVICE_UUID
    // matches. Uses a throwaway instance so DXVK can be pointed at it before it starts.
    static bool GetPhysicalDeviceUUID(int index, std::string& uuidHex);
    float GetMaxSamplerAnisotropy() const { return m_maxSamplerAnisotropy; }

private:
    VulkanBridge() : m_host(nullptr) {}
    Win32Host* m_host;
    SDL_Window *m_window = nullptr;

    // Vulkan State
    VkInstance m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    uint32_t m_graphicsQueueFamilyIndex = 0;
    float m_maxSamplerAnisotropy = 1.0f;
    
    // Offscreen Rendering State
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;

    // Reused host-visible staging buffer for ReadbackImage (grows, never shrinks)
    VkBuffer m_readbackBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_readbackMemory = VK_NULL_HANDLE;
    VkDeviceSize m_readbackCapacity = 0;
    void* m_readbackMapped = nullptr;
    bool m_readbackCoherent = true;
    uint64_t m_readbackGeneration = 0;
    bool EnsureReadbackBuffer(VkDeviceSize size);

    // Reused host-visible staging buffer for UploadImage (grows, never shrinks)
    VkBuffer m_uploadBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_uploadMemory = VK_NULL_HANDLE;
    VkDeviceSize m_uploadCapacity = 0;
    void* m_uploadMapped = nullptr;

    // Staging for RecordColorUpload: separate from m_uploadBuffer, whose synchronous
    // users (UploadDepthImage) run while a scene's recorded copy is still pending.
    VkBuffer m_colorStaging = VK_NULL_HANDLE;
    VkDeviceMemory m_colorStagingMemory = VK_NULL_HANDLE;
    VkDeviceSize m_colorStagingCapacity = 0;
    void* m_colorStagingMapped = nullptr;

public:
    // Helpers
    // Returns 0 (after logging) when nothing matches, or UINT32_MAX if fallbackToZero is false.
    uint32_t FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties, bool fallbackToZero = true);
    void CreateImage(uint32_t width, uint32_t height, VkFormat format, VkImageTiling tiling, VkImageUsageFlags usage, VkMemoryPropertyFlags properties, VkImage& image, VkDeviceMemory& imageMemory, uint32_t mipLevels = 1,
                     VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
    void ReadbackImage(VkImage image, uint32_t width, uint32_t height, std::vector<uint8_t>& outPixels);
    bool ReadbackDepthImage(VkImage image, uint32_t width, uint32_t height,
                            uint8_t* destination, uint32_t bits, uint32_t pitch);
    // Record ReadbackImage's copy into the caller's command buffer (the image is
    // in the render pass's TRANSFER_SRC final layout). After that buffer's submit
    // has completed, ReadbackData returns the RGBA bytes (nullptr on failure).
    bool RecordReadback(VkCommandBuffer cmd, VkImage image, uint32_t width, uint32_t height,
                        bool alreadyTransferSrc = false);
    // Reads an image that is already in TRANSFER_SRC_OPTIMAL (the D3D direct-flip front copy).
    void ReadbackTransferSrcImage(VkImage image, uint32_t width, uint32_t height, std::vector<uint8_t>& outPixels);
    const uint8_t* ReadbackData(VkDeviceSize size);
    // Bumped by every RecordReadback: a recorded copy is still in the readback
    // buffer only while the generation matches the one noted when recording.
    uint64_t ReadbackGeneration() const { return m_readbackGeneration; }
    // Replaces a colour attachment's contents with RGBA8 pixels; leaves it COLOR_ATTACHMENT_OPTIMAL.
    void UploadImage(VkImage image, uint32_t width, uint32_t height, const uint8_t* rgba);
    // Host pointer to at least `size` bytes of colour staging (nullptr on failure). Its
    // contents are read by the next RecordColorUpload's command buffer when it runs, so
    // that buffer must complete before the staging is written again.
    uint8_t* ColorStaging(VkDeviceSize size);
    // Records a copy of `rows` RGBA8 rows from the start of the colour staging into
    // rows [rowBegin, rowBegin + rows) of a COLOR_ATTACHMENT_OPTIMAL image, keeping the
    // other rows; the image is COLOR_ATTACHMENT_OPTIMAL again afterwards. Outside a render pass.
    void RecordColorUpload(VkCommandBuffer cmd, VkImage image, uint32_t width, uint32_t rowBegin, uint32_t rows);
    // Moves a freshly created depth image from UNDEFINED to DEPTH_STENCIL_ATTACHMENT_OPTIMAL.
    void PrepareDepthImage(VkImage image);
    // Replaces a depth image's contents with unsigned 16- or 32-bit z values (the full range maps to
    // 0..1); leaves it DEPTH_STENCIL_ATTACHMENT_OPTIMAL. The image needs TRANSFER_DST usage.
    // Rows [rowBegin, rowEnd) of a width x height z array with sourcePitch bytes per row;
    // preserveOthers keeps the rest of
    // the image (it must already be DEPTH_STENCIL_ATTACHMENT_OPTIMAL).
    void UploadDepthImage(VkImage image, uint32_t width, uint32_t height, const void* zValues,
                          uint32_t rowBegin, uint32_t rowEnd, bool preserveOthers, uint32_t sourceBits, uint32_t sourcePitch);

    void CreateCommandPool();
    VkCommandBuffer BeginSingleTimeCommands();
    void EndSingleTimeCommands(VkCommandBuffer commandBuffer);
    
    // D3D rendering helpers
    VkImageView CreateImageView(VkImage image, VkFormat format, uint32_t mipLevels = 1);
    VkRenderPass CreateRenderPass(VkFormat colorFormat);
    VkFramebuffer CreateFramebuffer(VkRenderPass renderPass, VkImageView imageView, uint32_t width, uint32_t height);
    VkFramebuffer CreateFramebuffer(VkRenderPass renderPass, VkImageView imageView, VkImageView depthImageView, uint32_t width, uint32_t height);
    VkCommandBuffer AllocateCommandBuffer();
    void FreeCommandBuffer(VkCommandBuffer commandBuffer); // one from AllocateCommandBuffer, not in flight
    VkFormat FindDepthFormat();
    
    // Pipeline creation
    VkShaderModule CreateShaderModule(const std::vector<uint32_t>& code);
    // Creates the shared layout into ioLayout on first use, then reuses it.
    VkPipeline CreateGraphicsPipeline(VkRenderPass renderPass, VkPipelineLayout& ioLayout, VkDescriptorSetLayout descSetLayout,
                                      const D3DPipelineVariant& variant,
                                      VkDescriptorSetLayout tnlSetLayout = VK_NULL_HANDLE);
    
    // Getters
    VkInstance GetInstance() { return m_instance; }
    VkPhysicalDevice GetPhysicalDevice() { return m_physicalDevice; }
    VkQueue GetGraphicsQueue() { return m_graphicsQueue; }
    VkDevice GetDevice() { return m_device; }
    uint32_t GetGraphicsQueueFamilyIndex() { return m_graphicsQueueFamilyIndex; }
};
