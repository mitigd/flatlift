#include "d3d_msaa.h"

#include "d3d_internal.h"
#include "diagnostics/log.h"
#include "vulkan/VulkanBridge.h"
#include "shaders/msaa_fullscreen_vert.h"
#include "shaders/msaa_load_color_frag.h"
#include "shaders/msaa_load_depth_frag.h"

#include <algorithm>
#include <cstdlib>
#include <vector>
#include <iostream>

namespace D3DMsaaImpl {

namespace {

bool HasStencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT; }

VkImageAspectFlags DepthAspects(VkFormat f) {
    return VK_IMAGE_ASPECT_DEPTH_BIT | (HasStencil(f) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
}

// Highest sample count <= requested that the colour and depth attachments both support.
VkSampleCountFlagBits PickSamples(uint32_t requested, VkFormat colorFormat, VkFormat depthFormat) {
    VkPhysicalDevice gpu = VulkanBridge::Get().GetPhysicalDevice();
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu, &props);
    VkImageFormatProperties colorProps{}, depthProps{};
    const bool colorOk = vkGetPhysicalDeviceImageFormatProperties(
        gpu, colorFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0, &colorProps) == VK_SUCCESS;
    const bool depthOk = vkGetPhysicalDeviceImageFormatProperties(
        gpu, depthFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 0, &depthProps) == VK_SUCCESS;
    if (!colorOk || !depthOk) return VK_SAMPLE_COUNT_1_BIT;
    const VkSampleCountFlags supported = props.limits.framebufferColorSampleCounts &
                                         props.limits.framebufferDepthSampleCounts &
                                         colorProps.sampleCounts & depthProps.sampleCounts;
    for (uint32_t s = 64; s >= 2; s >>= 1) {
        if (s <= requested && (supported & s)) return (VkSampleCountFlagBits)s;
    }
    return VK_SAMPLE_COUNT_1_BIT;
}

VkImageView MakeView(VkImage image, VkFormat format, VkImageAspectFlags aspects) {
    VkImageViewCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format;
    info.subresourceRange = {aspects, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    vkCreateImageView(VulkanBridge::Get().GetDevice(), &info, nullptr, &view);
    return view;
}

VkRenderPass MakeMainPass(VkFormat colorFormat, VkFormat depthFormat, VkSampleCountFlagBits samples) {
    VkAttachmentDescription att[3] = {};
    // [0] multisampled colour: loaded from the 1x image each scene, resolved at the end.
    att[0].format = colorFormat;
    att[0].samples = samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    // [1] multisampled depth: persists across scenes.
    att[1].format = depthFormat;
    att[1].samples = samples;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].initialLayout = att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    // [2] the 1x colour image, written by the resolve.
    att[2].format = colorFormat;
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[2].initialLayout = att[2].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference resolveRef{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;
    sub.pResolveAttachments = &resolveRef;
    sub.pDepthStencilAttachment = &depthRef;

    const VkPipelineStageFlags depthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkSubpassDependency dep[3] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].dstSubpass = 0;
    dep[1].srcStageMask = dep[1].dstStageMask = depthStages;
    dep[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // The resolve and the depth store must be visible to what follows the pass.
    dep[2].srcSubpass = 0;
    dep[2].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[2].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | depthStages;
    dep[2].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | depthStages;
    dep[2].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[2].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_TRANSFER_READ_BIT;

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 3;
    info.pAttachments = att;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 3;
    info.pDependencies = dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    vkCreateRenderPass(VulkanBridge::Get().GetDevice(), &info, nullptr, &pass);
    return pass;
}

VkRenderPass MakeColorLoadPass(VkFormat colorFormat, VkSampleCountFlagBits samples) {
    VkAttachmentDescription att{};
    att.format = colorFormat;
    att.samples = samples;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; // every pixel is overwritten
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep{};
    dep.srcSubpass = 0;
    dep.dstSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 1;
    info.pAttachments = &att;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    vkCreateRenderPass(VulkanBridge::Get().GetDevice(), &info, nullptr, &pass);
    return pass;
}

VkRenderPass MakeDepthLoadPass(VkFormat depthFormat, VkSampleCountFlagBits samples) {
    VkAttachmentDescription att{};
    att.format = depthFormat;
    att.samples = samples;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; // only the uploaded rows are rewritten
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.pDepthStencilAttachment = &ref;
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = dep[0].dstStageMask = stages;
    dep[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0;
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = dep[1].dstStageMask = stages;
    dep[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 1;
    info.pAttachments = &att;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 2;
    info.pDependencies = dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    vkCreateRenderPass(VulkanBridge::Get().GetDevice(), &info, nullptr, &pass);
    return pass;
}

VkFramebuffer MakeFramebuffer(VkRenderPass pass, const VkImageView* views, uint32_t count,
                              uint32_t width, uint32_t height) {
    VkFramebufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    info.renderPass = pass;
    info.attachmentCount = count;
    info.pAttachments = views;
    info.width = width;
    info.height = height;
    info.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    vkCreateFramebuffer(VulkanBridge::Get().GetDevice(), &info, nullptr, &fb);
    return fb;
}

// Fullscreen-triangle pipeline: colour (colourFrag) or depth-only (depth load).
VkPipeline MakeLoadPipeline(VkRenderPass pass, VkPipelineLayout layout, VkSampleCountFlagBits samples,
                            const std::vector<uint32_t>& fragCode, bool depthOnly) {
    VulkanBridge& vk = VulkanBridge::Get();
    const std::vector<uint32_t> vertCode(std::begin(kMsaaFullscreenVertSpv), std::end(kMsaaFullscreenVertSpv));
    VkShaderModule vert = vk.CreateShaderModule(vertCode);
    VkShaderModule frag = vk.CreateShaderModule(fragCode);
    if (!vert || !frag) return VK_NULL_HANDLE;

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = samples;
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = depthOnly ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = depthOnly ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState blendAtt{};
    blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = depthOnly ? 0 : 1;
    blend.pAttachments = depthOnly ? nullptr : &blendAtt;
    const VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamic;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamicState;
    info.layout = layout;
    info.renderPass = pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    vkCreateGraphicsPipelines(vk.GetDevice(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(vk.GetDevice(), vert, nullptr);
    vkDestroyShaderModule(vk.GetDevice(), frag, nullptr);
    return pipeline;
}

void Destroy(D3DDeviceState* state) {
    D3DMsaa& m = *state->msaa;
    VkDevice dev = VulkanBridge::Get().GetDevice();
    if (m.depthPipeline) vkDestroyPipeline(dev, m.depthPipeline, nullptr);
    if (m.colorPipeline) vkDestroyPipeline(dev, m.colorPipeline, nullptr);
    if (m.pipelineLayout) vkDestroyPipelineLayout(dev, m.pipelineLayout, nullptr);
    if (m.pool) vkDestroyDescriptorPool(dev, m.pool, nullptr);
    if (m.setLayout) vkDestroyDescriptorSetLayout(dev, m.setLayout, nullptr);
    if (m.sampler) vkDestroySampler(dev, m.sampler, nullptr);
    if (m.depthLoadFramebuffer) vkDestroyFramebuffer(dev, m.depthLoadFramebuffer, nullptr);
    if (m.colorLoadFramebuffer) vkDestroyFramebuffer(dev, m.colorLoadFramebuffer, nullptr);
    if (m.depthLoadPass) vkDestroyRenderPass(dev, m.depthLoadPass, nullptr);
    if (m.colorLoadPass) vkDestroyRenderPass(dev, m.colorLoadPass, nullptr);
    if (state->framebuffer) vkDestroyFramebuffer(dev, state->framebuffer, nullptr);
    if (state->renderPass) vkDestroyRenderPass(dev, state->renderPass, nullptr);
    if (m.depthSampleView) vkDestroyImageView(dev, m.depthSampleView, nullptr);
    if (m.depthView) vkDestroyImageView(dev, m.depthView, nullptr);
    if (m.colorView) vkDestroyImageView(dev, m.colorView, nullptr);
    if (m.depthImage) vkDestroyImage(dev, m.depthImage, nullptr);
    if (m.colorImage) vkDestroyImage(dev, m.colorImage, nullptr);
    if (m.depthMemory) vkFreeMemory(dev, m.depthMemory, nullptr);
    if (m.colorMemory) vkFreeMemory(dev, m.colorMemory, nullptr);
    state->framebuffer = VK_NULL_HANDLE;
    state->renderPass = VK_NULL_HANDLE;
    m = D3DMsaa{};
}

void ImageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects,
                  VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
                  VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspects, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void RecordFullscreenPass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, VkPipeline pipeline,
                          VkPipelineLayout layout, VkDescriptorSet set, uint32_t width, uint32_t height,
                          uint32_t rowBegin, uint32_t rowEnd) {
    VkRenderPassBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    begin.renderPass = pass;
    begin.framebuffer = fb;
    begin.renderArea.extent = {width, height};
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
    const VkViewport viewport{0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.offset = {0, (int32_t)rowBegin};
    scissor.extent = {width, rowEnd - rowBegin};
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}

} // namespace

int RequestedSamples() {
    static const int requested = [] {
        const char* v = std::getenv("FL_D3D_MSAA");
        return v ? std::atoi(v) : 0;
    }();
    return requested;
}

bool Init(D3DDeviceState* state) {
    const int requested = RequestedSamples();
    if (requested < 2 || !state->msaa) return false;

    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat depthFormat = vk.FindDepthFormat();
    const VkSampleCountFlagBits samples = PickSamples((uint32_t)requested, colorFormat, depthFormat);
    if (samples == VK_SAMPLE_COUNT_1_BIT) {
        std::cerr << "[D3DMsaa] FL_D3D_MSAA=" << requested << " is not supported by this GPU; rendering without it" << std::endl;
        return false;
    }
    D3DMsaa& m = *state->msaa;
    m.samples = samples;
    const uint32_t w = state->width, h = state->height;

    vk.CreateImage(w, h, colorFormat, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m.colorImage, m.colorMemory, 1, samples);
    vk.CreateImage(w, h, depthFormat, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m.depthImage, m.depthMemory, 1, samples);
    bool ok = m.colorImage && m.depthImage;
    if (ok) {
        m.colorView = MakeView(m.colorImage, colorFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        m.depthView = MakeView(m.depthImage, depthFormat, DepthAspects(depthFormat));
        m.depthSampleView = MakeView(state->depthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
        ok = m.colorView && m.depthView && m.depthSampleView;
    }
    if (ok) {
        state->renderPass = MakeMainPass(colorFormat, depthFormat, samples);
        const VkImageView views[3] = {m.colorView, m.depthView, state->offscreenImageView};
        if (state->renderPass) state->framebuffer = MakeFramebuffer(state->renderPass, views, 3, w, h);
        m.colorLoadPass = MakeColorLoadPass(colorFormat, samples);
        m.depthLoadPass = MakeDepthLoadPass(depthFormat, samples);
        if (m.colorLoadPass) m.colorLoadFramebuffer = MakeFramebuffer(m.colorLoadPass, &m.colorView, 1, w, h);
        if (m.depthLoadPass) m.depthLoadFramebuffer = MakeFramebuffer(m.depthLoadPass, &m.depthView, 1, w, h);
        ok = state->renderPass && state->framebuffer && m.colorLoadFramebuffer && m.depthLoadFramebuffer;
    }
    if (ok) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        li.bindingCount = 1;
        li.pBindings = &binding;
        VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 2;
        pi.poolSizeCount = 1;
        pi.pPoolSizes = &poolSize;
        ok = vkCreateSampler(dev, &si, nullptr, &m.sampler) == VK_SUCCESS &&
             vkCreateDescriptorSetLayout(dev, &li, nullptr, &m.setLayout) == VK_SUCCESS &&
             vkCreateDescriptorPool(dev, &pi, nullptr, &m.pool) == VK_SUCCESS;
    }
    if (ok) {
        VkDescriptorSetLayout layouts[2] = {m.setLayout, m.setLayout};
        VkDescriptorSet sets[2] = {};
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = m.pool;
        ai.descriptorSetCount = 2;
        ai.pSetLayouts = layouts;
        ok = vkAllocateDescriptorSets(dev, &ai, sets) == VK_SUCCESS;
        if (ok) {
            m.colorSet = sets[0];
            m.depthSet = sets[1];
            VkDescriptorImageInfo colorInfo{m.sampler, state->offscreenImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo depthInfo{m.sampler, m.depthSampleView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet writes[2] = {};
            for (int i = 0; i < 2; i++) {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = sets[i];
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            }
            writes[0].pImageInfo = &colorInfo;
            writes[1].pImageInfo = &depthInfo;
            vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);

            VkPipelineLayoutCreateInfo pl{};
            pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            pl.setLayoutCount = 1;
            pl.pSetLayouts = &m.setLayout;
            ok = vkCreatePipelineLayout(dev, &pl, nullptr, &m.pipelineLayout) == VK_SUCCESS;
        }
    }
    if (ok) {
        const std::vector<uint32_t> colorFrag(std::begin(kMsaaLoadColorFragSpv), std::end(kMsaaLoadColorFragSpv));
        const std::vector<uint32_t> depthFrag(std::begin(kMsaaLoadDepthFragSpv), std::end(kMsaaLoadDepthFragSpv));
        m.colorPipeline = MakeLoadPipeline(m.colorLoadPass, m.pipelineLayout, samples, colorFrag, false);
        m.depthPipeline = MakeLoadPipeline(m.depthLoadPass, m.pipelineLayout, samples, depthFrag, true);
        ok = m.colorPipeline && m.depthPipeline;
    }
    if (!ok) {
        std::cerr << "[D3DMsaa] Could not create the multisampled targets; rendering without MSAA" << std::endl;
        Destroy(state);
        return false;
    }
    LOG_INFO << "[D3DMsaa] " << (int)samples << "x MSAA enabled" << std::endl;
    return true;
}

void RecordColorLoad(D3DDeviceState* state, VkCommandBuffer cmd) {
    D3DMsaa& m = *state->msaa;
    ImageBarrier(cmd, state->offscreenImage, VK_IMAGE_ASPECT_COLOR_BIT,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    RecordFullscreenPass(cmd, m.colorLoadPass, m.colorLoadFramebuffer, m.colorPipeline, m.pipelineLayout,
                         m.colorSet, state->width, state->height, 0, state->height);
    ImageBarrier(cmd, state->offscreenImage, VK_IMAGE_ASPECT_COLOR_BIT,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
}

void PrepareDepth(D3DDeviceState* state) {
    D3DMsaa& m = *state->msaa;
    if (m.depthReady) return;
    VulkanBridge& vk = VulkanBridge::Get();
    VkCommandBuffer cmd = vk.BeginSingleTimeCommands();
    ImageBarrier(cmd, m.depthImage, DepthAspects(vk.FindDepthFormat()),
                 VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    vk.EndSingleTimeCommands(cmd);
    m.depthReady = true;
}

void LoadDepthRows(D3DDeviceState* state, uint32_t rowBegin, uint32_t rowEnd) {
    D3DMsaa& m = *state->msaa;
    rowEnd = std::min(rowEnd, state->height);
    if (rowBegin >= rowEnd) return;
    PrepareDepth(state);
    VulkanBridge& vk = VulkanBridge::Get();
    const VkImageAspectFlags aspects = DepthAspects(vk.FindDepthFormat());
    const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkCommandBuffer cmd = vk.BeginSingleTimeCommands();
    ImageBarrier(cmd, state->depthImage, aspects,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                 tests | VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    RecordFullscreenPass(cmd, m.depthLoadPass, m.depthLoadFramebuffer, m.depthPipeline, m.pipelineLayout,
                         m.depthSet, state->width, state->height, rowBegin, rowEnd);
    ImageBarrier(cmd, state->depthImage, aspects,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    vk.EndSingleTimeCommands(cmd);
}

} // namespace D3DMsaaImpl
