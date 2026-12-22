#pragma once
// Scene-local MSAA for the D3D device.
//
// The 1x colour and depth images stay the source of truth: guest uploads, the
// readbacks, the direct flip and the presenter all keep using them. Each scene
// loads them into multisampled images with a fullscreen pass (so earlier work and
// guest-written pixels survive), draws into those, and resolves colour back to the
// 1x image when the render pass ends. Depth is kept multisampled across scenes; the
// 1x depth image only stages guest z-buffer uploads, which are copied into the
// multisampled one row range at a time.
#include <vulkan/vulkan.h>
#include <cstdint>

namespace DDraw { struct D3DDeviceState; }

struct D3DMsaa {
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool enabled() const { return samples != VK_SAMPLE_COUNT_1_BIT; }

    VkImage colorImage = VK_NULL_HANDLE;
    VkDeviceMemory colorMemory = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE;
    VkImage depthImage = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory = VK_NULL_HANDLE;
    VkImageView depthView = VK_NULL_HANDLE;       // depth(+stencil) attachment
    VkImageView depthSampleView = VK_NULL_HANDLE; // depth aspect of the 1x depth image
    bool depthReady = false;                      // multisampled depth has a defined layout

    VkRenderPass colorLoadPass = VK_NULL_HANDLE;
    VkRenderPass depthLoadPass = VK_NULL_HANDLE;
    VkFramebuffer colorLoadFramebuffer = VK_NULL_HANDLE;
    VkFramebuffer depthLoadFramebuffer = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet colorSet = VK_NULL_HANDLE;
    VkDescriptorSet depthSet = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline colorPipeline = VK_NULL_HANDLE;
    VkPipeline depthPipeline = VK_NULL_HANDLE;
};

namespace D3DMsaaImpl {
using DDraw::D3DDeviceState;
// FL_D3D_MSAA (0/1 = off, 2, 4, 8, ...), as requested before clamping to the GPU.
int RequestedSamples();
// Clamps FL_D3D_MSAA to what the GPU supports. On success the device state's renderPass
// and framebuffer are the multisampled ones and its pipelines must use msaa->samples. On
// failure nothing is left behind and the caller builds the normal 1x render pass.
bool Init(D3DDeviceState* state);
// Records, outside any render pass, the copy of the 1x colour image into the multisampled one.
void RecordColorLoad(D3DDeviceState* state, VkCommandBuffer cmd);
// Gives the multisampled depth image a defined layout (first scene; it is then cleared).
void PrepareDepth(D3DDeviceState* state);
// Copies rows [rowBegin, rowEnd) of the 1x depth image into the multisampled one.
void LoadDepthRows(D3DDeviceState* state, uint32_t rowBegin, uint32_t rowEnd);
} // namespace D3DMsaaImpl
