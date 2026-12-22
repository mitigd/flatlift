#pragma once
// DirectDraw Blts into a D3D render target done on the GPU (plain and colour-keyed 1:1 copies of a 16-bit surface), and the quantization that lets
// a 16-bit flip chain use the direct flip.
//
// A render target whose newest pixels are on the GPU (EndScene left them there) would
// otherwise be read back, blitted on the CPU and presented from guest memory. Here the
// Blt is recorded as a quad into the device's "2D pass", a command buffer of its own that
// is submitted after the scene that drew the target and before anything that reads it:
// WaitForScene (BeginScene, every CPU access through OnRenderTargetAccess, resizes) flushes
// and waits for it, and TryDirectFlip flushes it before copying the frame out. Guest memory
// stays stale until a CPU reader materializes it, exactly as for 3D rendering.
#include <vulkan/vulkan.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace DDraw { struct D3DDeviceState; struct InternalSurface; }

struct D3DGpuBlt {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool recording = false; // cmd begun and not yet submitted
    bool passOpen = false;  // the 2D render pass is open in cmd
    bool pending = false;   // submitted; the fence has not been waited for
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkImageView framebufferView = VK_NULL_HANDLE; // offscreenImageView it was made for
    uint32_t framebufferW = 0, framebufferH = 0;

    // Raw copy of a source surface, re-uploaded when its uniquenessValue changes.
    struct Source {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkBuffer staging = VK_NULL_HANDLE;
        VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
        void* stagingMapped = nullptr;
        uint32_t w = 0, h = 0;
        uint32_t uniqueness = 0;
        bool uploaded = false;       // image holds the surface's pixels at `uniqueness`
        bool usedInRecording = false;
        bool uploadInRecording = false; // cmd copies from staging: staging must not change
        uint64_t lastUse = 0;
    };
    std::unordered_map<uint32_t, Source> sources; // by source surface guest address
    uint64_t useCounter = 0;
};

namespace D3DGpuBltImpl {
using DDraw::D3DDeviceState;

// FL_DDRAW_GPU_BLT=0: every Blt takes the CPU path.
bool Enabled();

struct Rect { int32_t x, y, w, h; };
struct Request {
    DDraw::InternalSurface* src = nullptr;
    uint32_t srcAddr = 0;
    int32_t srcX = 0, srcY = 0; // source pixel that maps to dest (dstX, dstY)
    int32_t dstX = 0, dstY = 0;
    std::vector<Rect> rects;    // dest rects, clipped to the target and the clip list
    bool useKey = false;
    uint32_t keyLow = 0, keyHigh = 0;
    bool is555 = false;         // render target (and source) pixel format
};

// Records the Blt into the device's 2D pass. False: nothing was recorded (CPU path).
bool Record(D3DDeviceState* state, const Request& req);
// Submits the 2D pass without waiting. No-op when nothing is recorded.
void Flush(D3DDeviceState* state);
// Flush, then wait for the 2D pass to finish.
bool Wait(D3DDeviceState* state);
// Frees the device's 2D-pass resources (waits first).
void Destroy(D3DDeviceState* state);

// Records, on an image in VK_IMAGE_LAYOUT_GENERAL, the 565/555 quantization of the GPU
// front copy of a 16-bit flip chain. The descriptor is rewritten each call: the caller
// must have waited for the previous submission that used it.
bool RecordQuantize16(VkCommandBuffer cmd, VkImageView view, uint32_t w, uint32_t h, bool is555);
} // namespace D3DGpuBltImpl
