#include "VulkanMenu.h"
#include "MenuFrame.h"
#include "shaders/menu_vert.h"
#include "shaders/menu_frag.h"
#include <array>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <cstdio>

namespace {
void check(VkResult r) { if (r != VK_SUCCESS) throw std::runtime_error("Vulkan menu resource creation failed"); }
struct Slot {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory = VK_NULL_HANDLE, imageMemory = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    int width = 0, height = 0;
    uint64_t serial = 0;
};
struct Renderer {
    VkDevice device;
    VkPhysicalDeviceMemoryProperties memory{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::unordered_map<VkImageView, VkFramebuffer> framebuffers;
    std::array<Slot, 2> slots{};
    bool failed = false;
    uint32_t type(uint32_t bits, VkMemoryPropertyFlags flags) {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("Vulkan menu memory type unavailable");
    }
    void allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags, VkDeviceMemory& out) {
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size; ai.memoryTypeIndex = type(req.memoryTypeBits, flags);
        check(vkAllocateMemory(device, &ai, nullptr, &out));
    }
    void forget() {
        for (auto [view, fb] : framebuffers) vkDestroyFramebuffer(device, fb, nullptr);
        framebuffers.clear();
    }
    void destroySlot(Slot& s) {
        if (s.view) vkDestroyImageView(device, s.view, nullptr);
        if (s.image) vkDestroyImage(device, s.image, nullptr);
        if (s.imageMemory) vkFreeMemory(device, s.imageMemory, nullptr);
        if (s.buffer) vkDestroyBuffer(device, s.buffer, nullptr);
        if (s.bufferMemory) vkFreeMemory(device, s.bufferMemory, nullptr);
        auto set = s.set; s = {}; s.set = set;
    }
    void destroyPipeline() {
        forget();
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (pass) vkDestroyRenderPass(device, pass, nullptr);
        pipeline = VK_NULL_HANDLE; pass = VK_NULL_HANDLE;
    }
    ~Renderer() {
        destroyPipeline();
        for (auto& s : slots) destroySlot(s);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
    }
    void init() {
        VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sci.bindingCount = 1; sci.pBindings = &binding;
        check(vkCreateDescriptorSetLayout(device, &sci, nullptr, &setLayout));
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pci.maxSets = 2; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
        check(vkCreateDescriptorPool(device, &pci, nullptr, &pool));
        VkDescriptorSetLayout layouts[]{setLayout, setLayout};
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = pool; dai.descriptorSetCount = 2; dai.pSetLayouts = layouts;
        VkDescriptorSet sets[2]; check(vkAllocateDescriptorSets(device, &dai, sets));
        for (int i = 0; i < 2; ++i) slots[i].set = sets[i];
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(int)};
        VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lci.setLayoutCount = 1; lci.pSetLayouts = &setLayout; lci.pushConstantRangeCount = 1; lci.pPushConstantRanges = &push;
        check(vkCreatePipelineLayout(device, &lci, nullptr, &layout));
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device, &samplerInfo, nullptr, &sampler));
    }
    VkShaderModule shader(const uint32_t *code, size_t bytes) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = bytes; ci.pCode = code;
        VkShaderModule module; check(vkCreateShaderModule(device, &ci, nullptr, &module)); return module;
    }
    void ensurePipeline(VkFormat targetFormat) {
        if (pipeline && format == targetFormat) return;
        // Format changes only occur after the owning presenter waits idle and forgets views.
        destroyPipeline(); format = targetFormat;
        VkAttachmentDescription attachment{};
        attachment.format = format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{}; subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &reference;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
        deps[0].srcStageMask = deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = deps[1].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1; rp.pAttachments = &attachment; rp.subpassCount = 1; rp.pSubpasses = &subpass;
        rp.dependencyCount = 2; rp.pDependencies = deps;
        check(vkCreateRenderPass(device, &rp, nullptr, &pass));
        auto vs = shader(fl_menu_vert, sizeof(fl_menu_vert));
        auto fs = shader(fl_menu_frag, sizeof(fl_menu_frag));
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (auto& s : stages) { s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; s.pName = "main"; }
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vs;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = fs;
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE; blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alphaBlendOp = VK_BLEND_OP_ADD; blend.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = 1; blending.pAttachments = &blend;
        VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
        VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        ci.stageCount = 2; ci.pStages = stages; ci.pVertexInputState = &vertex; ci.pInputAssemblyState = &assembly;
        ci.pViewportState = &viewport; ci.pRasterizationState = &raster; ci.pMultisampleState = &samples;
        ci.pColorBlendState = &blending; ci.pDynamicState = &dynamic; ci.layout = layout; ci.renderPass = pass;
        auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &pipeline);
        vkDestroyShaderModule(device, vs, nullptr); vkDestroyShaderModule(device, fs, nullptr);
        check(result);
    }
    void upload(Slot& s, const FlMenu::Frame& f, VkCommandBuffer cmd) {
        bool fresh = s.width != f.width || s.height != f.height || !s.image;
        if (fresh) {
            destroySlot(s);
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size = f.pixels.size(); bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            check(vkCreateBuffer(device, &bi, nullptr, &s.buffer));
            VkMemoryRequirements req; vkGetBufferMemoryRequirements(device, s.buffer, &req);
            allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, s.bufferMemory);
            check(vkBindBufferMemory(device, s.buffer, s.bufferMemory, 0));
            VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM;
            ii.extent = {uint32_t(f.width), uint32_t(f.height), 1}; ii.mipLevels = ii.arrayLayers = 1;
            ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
            ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            check(vkCreateImage(device, &ii, nullptr, &s.image));
            vkGetImageMemoryRequirements(device, s.image, &req);
            allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, s.imageMemory);
            check(vkBindImageMemory(device, s.image, s.imageMemory, 0));
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = s.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            check(vkCreateImageView(device, &vi, nullptr, &s.view));
            VkDescriptorImageInfo image{sampler, s.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = s.set; write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &image;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
            s.width = f.width; s.height = f.height;
        }
        if (s.serial == f.serial) return;
        void *mapped; check(vkMapMemory(device, s.bufferMemory, 0, f.pixels.size(), 0, &mapped));
        std::memcpy(mapped, f.pixels.data(), f.pixels.size()); vkUnmapMemory(device, s.bufferMemory);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.image = s.image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout = fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcAccessMask = fresh ? 0 : VK_ACCESS_SHADER_READ_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {uint32_t(f.width), uint32_t(f.height), 1};
        vkCmdCopyBufferToImage(cmd, s.buffer, s.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.oldLayout = barrier.newLayout; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
        s.serial = f.serial;
    }
    void record(VkCommandBuffer cmd, VkImageView target, VkFormat fmt, VkExtent2D extent, unsigned index) {
        auto f = FlMenu::Snapshot();
        if (!f || failed || !extent.width || !extent.height) return;
        ensurePipeline(fmt);
        Slot& s = slots.at(index);
        upload(s, *f, cmd);
        auto it = framebuffers.find(target);
        if (it == framebuffers.end()) {
            VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            ci.renderPass = pass; ci.attachmentCount = 1; ci.pAttachments = &target;
            ci.width = extent.width; ci.height = extent.height; ci.layers = 1;
            VkFramebuffer fb; check(vkCreateFramebuffer(device, &ci, nullptr, &fb));
            it = framebuffers.emplace(target, fb).first;
        }
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = pass; begin.framebuffer = it->second; begin.renderArea.extent = extent;
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &s.set, 0, nullptr);
        VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
        VkRect2D scissor{{0, 0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
        int srgb = fmt == VK_FORMAT_B8G8R8A8_SRGB || fmt == VK_FORMAT_R8G8B8A8_SRGB || fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(srgb), &srgb);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }
};
}
extern "C" void *fl_menu_vk_create(VkPhysicalDevice physical, VkDevice device) {
    auto r = new Renderer; r->device = device;
    vkGetPhysicalDeviceMemoryProperties(physical, &r->memory);
    try { r->init(); return r; }
    catch (const std::exception& e) { std::fprintf(stderr, "flatlift: %s\n", e.what()); delete r; return nullptr; }
}
extern "C" void fl_menu_vk_forget_views(void *r) { if (r) static_cast<Renderer *>(r)->forget(); }
extern "C" void fl_menu_vk_destroy(void *r) { delete static_cast<Renderer *>(r); }
extern "C" void fl_menu_vk_record(void *r, VkCommandBuffer cmd, VkImageView target, VkFormat fmt, VkExtent2D extent, unsigned slot) {
    if (!r) return;
    try { static_cast<Renderer *>(r)->record(cmd, target, fmt, extent, slot); }
    catch (const std::exception& e) {
        static_cast<Renderer *>(r)->failed = true;
        std::fprintf(stderr, "flatlift: enhancement overlay disabled: %s\n", e.what());
    }
}
