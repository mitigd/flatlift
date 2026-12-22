#include "d3d_gpublt.h"

#include "d3d_internal.h"
#include "diagnostics/log.h"
#include "vulkan/VulkanBridge.h"
#include "host.h"
#include "shaders/msaa_fullscreen_vert.h"
#include "shaders/gpublt_frag.h"
#include "shaders/front_quantize16_comp.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>

namespace D3DGpuBltImpl {

namespace {

// Process-wide pipeline objects, built on first use (they outlive every device, like
// the VulkanBridge device itself).
struct Globals {
    bool tried = false, ok = false;
    VkRenderPass pass = VK_NULL_HANDLE;           // the 1x RGBA8 colour image, LOAD/STORE
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;       // source sets, freed with their source

    bool quantTried = false, quantOk = false;
    VkDescriptorSetLayout quantSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout quantLayout = VK_NULL_HANDLE;
    VkPipeline quantPipeline = VK_NULL_HANDLE;
    VkDescriptorPool quantPool = VK_NULL_HANDLE;
    VkDescriptorSet quantSet = VK_NULL_HANDLE;
} g;
std::mutex g_initMutex;

struct Push {
    int32_t dstOrigin[2];
    int32_t srcOrigin[2];
    uint32_t keyLow, keyHigh;
    uint32_t flags;
};

VkRenderPass MakePass() {
    VkAttachmentDescription att{};
    att.format = VK_FORMAT_R8G8B8A8_UNORM;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // The colour image's layout between scenes (see CopyToFront).
    att.initialLayout = att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    // After the scene that drew the target (an earlier submit), before what reads it next
    // (a scene, a readback copy, the front copy).
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0;
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_TRANSFER_READ_BIT;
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

VkPipeline MakePipeline(VkRenderPass pass, VkPipelineLayout layout) {
    VulkanBridge& vk = VulkanBridge::Get();
    const std::vector<uint32_t> vertCode(std::begin(kMsaaFullscreenVertSpv), std::end(kMsaaFullscreenVertSpv));
    const std::vector<uint32_t> fragCode(std::begin(kGpuBltFragSpv), std::end(kGpuBltFragSpv));
    VkShaderModule vert = vk.CreateShaderModule(vertCode);
    VkShaderModule frag = vk.CreateShaderModule(fragCode);
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vert && frag) {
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
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{};
        depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAtt;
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
        vkCreateGraphicsPipelines(vk.GetDevice(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    }
    if (vert) vkDestroyShaderModule(vk.GetDevice(), vert, nullptr);
    if (frag) vkDestroyShaderModule(vk.GetDevice(), frag, nullptr);
    return pipeline;
}

bool InitGlobals() {
    std::lock_guard<std::mutex> lock(g_initMutex);
    if (g.tried) return g.ok;
    g.tried = true;
    VkDevice dev = VulkanBridge::Get().GetDevice();
    if (!dev) return false;

    g.pass = MakePass();

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &g.setLayout);

    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = g.setLayout ? 1 : 0;
    layoutInfo.pSetLayouts = &g.setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    if (g.setLayout) vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &g.pipelineLayout);

    if (g.pass && g.pipelineLayout) g.pipeline = MakePipeline(g.pass, g.pipelineLayout);

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(dev, &samplerInfo, nullptr, &g.sampler);

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets = 1024;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    vkCreateDescriptorPool(dev, &poolInfo, nullptr, &g.pool);

    g.ok = g.pass && g.setLayout && g.pipelineLayout && g.pipeline && g.sampler && g.pool;
    if (!g.ok) std::cerr << "[D3DGpuBlt] Could not create the GPU Blt pipeline; Blts stay on the CPU" << std::endl;
    return g.ok;
}

bool InitQuantize() {
    std::lock_guard<std::mutex> lock(g_initMutex);
    if (g.quantTried) return g.quantOk;
    g.quantTried = true;
    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    if (!dev) return false;

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &g.quantSetLayout);

    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 3 * sizeof(uint32_t)};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &g.quantSetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    if (g.quantSetLayout) vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &g.quantLayout);

    const std::vector<uint32_t> code(std::begin(kFrontQuantize16CompSpv), std::end(kFrontQuantize16CompSpv));
    VkShaderModule module = vk.CreateShaderModule(code);
    if (module && g.quantLayout) {
        VkComputePipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = g.quantLayout;
        vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &g.quantPipeline);
    }
    if (module) vkDestroyShaderModule(dev, module, nullptr);

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    vkCreateDescriptorPool(dev, &poolInfo, nullptr, &g.quantPool);
    if (g.quantPool && g.quantSetLayout) {
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = g.quantPool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &g.quantSetLayout;
        vkAllocateDescriptorSets(dev, &alloc, &g.quantSet);
    }
    g.quantOk = g.quantPipeline && g.quantSet;
    if (!g.quantOk) std::cerr << "[D3DGpuBlt] Could not create the 16-bit front quantize pipeline" << std::endl;
    return g.quantOk;
}

void ImageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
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
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void FreeSource(D3DGpuBlt::Source& s) {
    VkDevice dev = VulkanBridge::Get().GetDevice();
    if (s.set) vkFreeDescriptorSets(dev, g.pool, 1, &s.set);
    if (s.view) vkDestroyImageView(dev, s.view, nullptr);
    if (s.image) vkDestroyImage(dev, s.image, nullptr);
    if (s.memory) vkFreeMemory(dev, s.memory, nullptr);
    if (s.stagingMapped) vkUnmapMemory(dev, s.stagingMemory);
    if (s.staging) vkDestroyBuffer(dev, s.staging, nullptr);
    if (s.stagingMemory) vkFreeMemory(dev, s.stagingMemory, nullptr);
    s = D3DGpuBlt::Source{};
}

bool CreateSource(D3DGpuBlt::Source& s, uint32_t w, uint32_t h) {
    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    s.w = w;
    s.h = h;
    vk.CreateImage(w, h, VK_FORMAT_R16_UINT, VK_IMAGE_TILING_OPTIMAL,
                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, s.image, s.memory);
    if (!s.image) return false;
    s.view = vk.CreateImageView(s.image, VK_FORMAT_R16_UINT);
    if (!s.view) return false;

    VkBufferCreateInfo bufInfo{};
    bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufInfo.size = (VkDeviceSize)w * h * 2;
    bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(dev, &bufInfo, nullptr, &s.staging) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(dev, s.staging, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = vk.FindMemoryType(req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, false);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(dev, &alloc, nullptr, &s.stagingMemory) != VK_SUCCESS) return false;
    vkBindBufferMemory(dev, s.staging, s.stagingMemory, 0);
    if (vkMapMemory(dev, s.stagingMemory, 0, bufInfo.size, 0, &s.stagingMapped) != VK_SUCCESS) {
        s.stagingMapped = nullptr;
        return false;
    }

    VkDescriptorSetAllocateInfo setAlloc{};
    setAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    setAlloc.descriptorPool = g.pool;
    setAlloc.descriptorSetCount = 1;
    setAlloc.pSetLayouts = &g.setLayout;
    if (vkAllocateDescriptorSets(dev, &setAlloc, &s.set) != VK_SUCCESS) {
        s.set = VK_NULL_HANDLE;
        return false;
    }
    VkDescriptorImageInfo imageInfo{g.sampler, s.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = s.set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
    return true;
}

// Sources not drawn from for this many Blts are freed (at a point where no submission
// can still read them). Keeps sprites a game cycles through without growing forever.
constexpr uint64_t kSourceIdleBlts = 4096;

void EvictIdleSources(D3DGpuBlt& b) {
    for (auto it = b.sources.begin(); it != b.sources.end();) {
        if (b.useCounter - it->second.lastUse > kSourceIdleBlts) {
            FreeSource(it->second);
            it = b.sources.erase(it);
        } else {
            ++it;
        }
    }
}

bool BeginRecording(D3DDeviceState* state) {
    D3DGpuBlt& b = *state->gpuBlt;
    if (b.recording) return true;
    if (b.pending && !Wait(state)) return false;
    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    if (!b.cmd) b.cmd = vk.AllocateCommandBuffer();
    if (!b.fence) {
        VkFenceCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(dev, &fi, nullptr, &b.fence) != VK_SUCCESS) b.fence = VK_NULL_HANDLE;
    }
    if (!b.cmd || !b.fence) return false;
    // The framebuffer follows the colour image (GrowTargetImages replaces it).
    if (!b.framebuffer || b.framebufferView != state->offscreenImageView ||
        b.framebufferW != state->imageWidth || b.framebufferH != state->imageHeight) {
        if (b.framebuffer) vkDestroyFramebuffer(dev, b.framebuffer, nullptr);
        b.framebuffer = vk.CreateFramebuffer(g.pass, state->offscreenImageView, state->imageWidth, state->imageHeight);
        b.framebufferView = state->offscreenImageView;
        b.framebufferW = state->imageWidth;
        b.framebufferH = state->imageHeight;
        if (!b.framebuffer) return false;
    }
    if (vkResetCommandBuffer(b.cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(b.cmd, &bi) != VK_SUCCESS) return false;
    b.recording = true;
    b.passOpen = false;
    for (auto& [addr, s] : b.sources) s.usedInRecording = s.uploadInRecording = false;
    return true;
}

void EndPass(D3DGpuBlt& b) {
    if (!b.passOpen) return;
    vkCmdEndRenderPass(b.cmd);
    b.passOpen = false;
}

} // namespace

bool Enabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("FL_DDRAW_GPU_BLT");
        return !(v && v[0] == '0');
    }();
    return enabled;
}

bool Record(D3DDeviceState* state, const Request& req) {
    if (!Enabled() || !state || !req.src || req.rects.empty() || !InitGlobals()) return false;
    DDraw::InternalSurface* src = req.src;
    DDraw::Guest* engine = DDraw::Host::GetEngine();
    if (src->bpp != 16 || !src->guestBufferAddr || !engine || src->width == 0 || src->height == 0 ||
        src->pitch < src->width * 2 || !state->offscreenImageView) return false;
    const uint8_t* pixels = engine->GetPointer(src->guestBufferAddr);
    if (!pixels) return false;
    if (!state->gpuBlt) state->gpuBlt = new D3DGpuBlt;
    D3DGpuBlt& b = *state->gpuBlt;

    D3DGpuBlt::Source* s = nullptr;
    auto found = b.sources.find(req.srcAddr);
    if (found != b.sources.end()) {
        s = &found->second;
        s->lastUse = ++b.useCounter; // before any Wait: its eviction pass must keep this one
        if (s->w != src->width || s->h != src->height) {
            // Same address, different surface: free the old copy where nothing uses it.
            if (s->usedInRecording || b.pending) {
                Flush(state);
                if (!Wait(state)) return false;
            }
            FreeSource(*s);
            b.sources.erase(req.srcAddr);
            s = nullptr;
        }
    }
    if (!s) {
        D3DGpuBlt::Source fresh;
        if (!CreateSource(fresh, src->width, src->height)) {
            FreeSource(fresh);
            return false;
        }
        s = &(b.sources[req.srcAddr] = fresh);
        s->lastUse = ++b.useCounter;
    }
    const bool needsUpload = !s->uploaded || s->uniqueness != src->uniquenessValue;
    // The staging buffer is host-written now: a recorded or in-flight copy from it must
    // have run first.
    if (needsUpload && (s->uploadInRecording || b.pending)) {
        Flush(state);
        if (!Wait(state)) return false;
    }
    if (!BeginRecording(state)) return false;

    if (needsUpload) {
        uint8_t* staging = (uint8_t*)s->stagingMapped;
        for (uint32_t y = 0; y < s->h; y++)
            std::memcpy(staging + (size_t)y * s->w * 2, pixels + (size_t)y * src->pitch, (size_t)s->w * 2);
        EndPass(b);
        // Earlier draws in this command buffer (or earlier submits) may still sample it.
        ImageBarrier(b.cmd, s->image, s->uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {s->w, s->h, 1};
        vkCmdCopyBufferToImage(b.cmd, s->staging, s->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        ImageBarrier(b.cmd, s->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        s->uploaded = true;
        s->uniqueness = src->uniquenessValue;
        s->uploadInRecording = true;
    }

    if (!b.passOpen) {
        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = g.pass;
        rp.framebuffer = b.framebuffer;
        rp.renderArea.extent = {state->width, state->height};
        vkCmdBeginRenderPass(b.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(b.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline);
        VkViewport viewport{0.0f, 0.0f, (float)state->width, (float)state->height, 0.0f, 1.0f};
        vkCmdSetViewport(b.cmd, 0, 1, &viewport);
        b.passOpen = true;
    }
    vkCmdBindDescriptorSets(b.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipelineLayout, 0, 1, &s->set, 0, nullptr);
    Push push{{req.dstX, req.dstY}, {req.srcX, req.srcY}, req.keyLow, req.keyHigh,
              (req.useKey ? 1u : 0u) | (req.is555 ? 2u : 0u)};
    vkCmdPushConstants(b.cmd, g.pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    for (const Rect& r : req.rects) {
        VkRect2D scissor{{r.x, r.y}, {(uint32_t)r.w, (uint32_t)r.h}};
        vkCmdSetScissor(b.cmd, 0, 1, &scissor);
        vkCmdDraw(b.cmd, 3, 1, 0, 0);
    }
    s->usedInRecording = true;
    return true;
}

void Flush(D3DDeviceState* state) {
    if (!state || !state->gpuBlt || !state->gpuBlt->recording) return;
    D3DGpuBlt& b = *state->gpuBlt;
    EndPass(b);
    b.recording = false;
    if (vkEndCommandBuffer(b.cmd) != VK_SUCCESS) {
        std::cerr << "[D3DGpuBlt] Failed to end the 2D pass" << std::endl;
        return;
    }
    VkDevice dev = VulkanBridge::Get().GetDevice();
    vkResetFences(dev, 1, &b.fence);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &b.cmd;
    std::lock_guard<std::recursive_mutex> ql(VulkanQueueMutex());
    if (vkQueueSubmit(VulkanBridge::Get().GetGraphicsQueue(), 1, &si, b.fence) != VK_SUCCESS) {
        std::cerr << "[D3DGpuBlt] 2D pass submit failed" << std::endl;
        return;
    }
    b.pending = true;
}

bool Wait(D3DDeviceState* state) {
    if (!state || !state->gpuBlt) return true;
    D3DGpuBlt& b = *state->gpuBlt;
    Flush(state);
    if (!b.pending) return true;
    VkDevice dev = VulkanBridge::Get().GetDevice();
    if (vkWaitForFences(dev, 1, &b.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        std::cerr << "[D3DGpuBlt] 2D pass fence wait failed" << std::endl;
        return false;
    }
    b.pending = false;
    for (auto& [addr, s] : b.sources) s.usedInRecording = s.uploadInRecording = false;
    EvictIdleSources(b);
    return true;
}

void Destroy(D3DDeviceState* state) {
    if (!state || !state->gpuBlt) return;
    D3DGpuBlt& b = *state->gpuBlt;
    VulkanBridge& vk = VulkanBridge::Get();
    VkDevice dev = vk.GetDevice();
    if (dev) {
        if (b.recording) { // never submitted: just end it
            EndPass(b);
            vkEndCommandBuffer(b.cmd);
            b.recording = false;
        }
        if (b.pending) vkWaitForFences(dev, 1, &b.fence, VK_TRUE, UINT64_MAX);
        for (auto& [addr, s] : b.sources) FreeSource(s);
        if (b.framebuffer) vkDestroyFramebuffer(dev, b.framebuffer, nullptr);
        if (b.fence) vkDestroyFence(dev, b.fence, nullptr);
        if (b.cmd) vk.FreeCommandBuffer(b.cmd);
    }
    delete state->gpuBlt;
    state->gpuBlt = nullptr;
}

bool RecordQuantize16(VkCommandBuffer cmd, VkImageView view, uint32_t w, uint32_t h, bool is555) {
    if (!InitQuantize() || !view) return false;
    VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = g.quantSet;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(VulkanBridge::Get().GetDevice(), 1, &write, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.quantPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.quantLayout, 0, 1, &g.quantSet, 0, nullptr);
    const uint32_t push[3] = {w, h, is555 ? 1u : 0u};
    vkCmdPushConstants(cmd, g.quantLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    vkCmdDispatch(cmd, (w + 15) / 16, (h + 15) / 16, 1);
    return true;
}

} // namespace D3DGpuBltImpl
