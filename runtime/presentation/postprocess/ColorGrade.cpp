#include "ColorGrade.h"
#include "../../win32/ddraw/diagnostics/log.h"
#include "../../win32/ddraw/shaders/msaa_fullscreen_vert.h"
#include "../shaders/color_grade_frag.h"
#include <algorithm>
#include <cmath>
#include <atomic>
#include <mutex>

namespace ColorGrade {

namespace {
std::mutex g_paramMutex;
Params g_params;
AmbientParams g_ambientParams;
std::atomic<bool> g_ambientFill{ true };
ContentRect g_presented;          // guarded by g_paramMutex
bool g_presentedKnown = false;

// Matches the push-constant block of color_grade.frag.
struct PushConstants {
    float content[4];   // x0, y0, x1, y1 in target pixels
    float brightness;
    float contrast;
    float gamma;
    float saturation;
    float vibrance;
    uint32_t srgbTarget;
    uint32_t flags;
    float blurLod;
    float ambientIntensity;
    float ambientSaturation;
    float ambientShadow;
    float ambientVignette;
};
static_assert(sizeof(PushConstants) == 64, "push constants must match color_grade.frag");
constexpr uint32_t kFlagGrade = 1;
constexpr uint32_t kFlagAmbient = 2;

// The fill's blur samples a mip chain built with linear blits; these formats
// must support that (Vulkan's required format features).
bool CanBlitLinear(VkFormat f) {
    switch (f) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return true;
    default:
        return false;
    }
}

// Levels down to about 1/128 of the frame: enough for the widest blur.
uint32_t MipCount(VkExtent2D e) {
    uint32_t n = 1;
    for (uint32_t m = std::max(e.width, e.height); m > 1 && n < 8; m >>= 1) ++n;
    return n;
}

VkRect2D ClipTo(const VkRect2D& r, VkExtent2D e) {
    const int64_t x0 = std::clamp<int64_t>(r.offset.x, 0, e.width);
    const int64_t y0 = std::clamp<int64_t>(r.offset.y, 0, e.height);
    const int64_t x1 = std::clamp<int64_t>(int64_t(r.offset.x) + r.extent.width, 0, e.width);
    const int64_t y1 = std::clamp<int64_t>(int64_t(r.offset.y) + r.extent.height, 0, e.height);
    return { { int32_t(x0), int32_t(y0) }, { uint32_t(std::max<int64_t>(0, x1 - x0)),
                                             uint32_t(std::max<int64_t>(0, y1 - y0)) } };
}

constexpr int kDeferFrames = 6;

bool IsSrgb(VkFormat f) {
    switch (f) {
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
        return true;
    default:
        return false;
    }
}

int FindMemoryType(const VkPhysicalDeviceMemoryProperties& props, uint32_t typeBits,
                   VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want)
            return (int)i;
    return -1;
}

VkShaderModule MakeModule(VkDevice d, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(d, &ci, nullptr, &m);
    return m;
}
} // namespace

bool Params::IsNeutral() const {
    auto eq = [](float a, float b) { return std::fabs(a - b) < 0.005f; };
    return eq(brightness, 0.0f) && eq(contrast, 1.0f) && eq(gamma, 1.0f) &&
           eq(saturation, 1.0f) && eq(vibrance, 0.0f);
}

void Params::Clamp() {
    auto fix = [](float& v, float lo, float hi, float def) {
        if (!std::isfinite(v)) v = def;
        v = std::clamp(v, lo, hi);
    };
    fix(brightness, -0.5f, 0.5f, 0.0f);
    fix(contrast, 0.5f, 2.0f, 1.0f);
    fix(gamma, 0.5f, 2.5f, 1.0f);
    fix(saturation, 0.0f, 2.0f, 1.0f);
    fix(vibrance, -1.0f, 1.0f, 0.0f);
}

void SetParams(const Params& p) {
    Params c = p;
    c.Clamp();
    std::lock_guard<std::mutex> lock(g_paramMutex);
    g_params = c;
}

Params GetParams() {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    return g_params;
}

bool IsActive() { return !GetParams().IsNeutral(); }

void SetAmbientFill(bool on) { g_ambientFill.store(on, std::memory_order_relaxed); }
bool AmbientFill() { return g_ambientFill.load(std::memory_order_relaxed); }

void AmbientParams::Clamp() {
    auto fix = [](float& v, float lo, float hi, float def) {
        if (!std::isfinite(v)) v = def;
        v = std::clamp(v, lo, hi);
    };
    fix(intensity, 0.0f, 1.0f, 0.55f);
    fix(blur, 0.05f, 2.0f, 0.20f);
    fix(saturation, 0.0f, 1.5f, 0.8f);
    fix(shadow, 0.0f, 1.0f, 0.55f);
    fix(vignette, 0.0f, 1.0f, 0.35f);
}

void SetAmbientParams(const AmbientParams& p) {
    AmbientParams c = p;
    c.Clamp();
    std::lock_guard<std::mutex> lock(g_paramMutex);
    g_ambientParams = c;
}

AmbientParams GetAmbientParams() {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    return g_ambientParams;
}

void SetPresentedContent(const ContentRect& r) {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    g_presented = r;
    g_presentedKnown = true;
}

void ClearPresentedContent() {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    g_presentedKnown = false;
}

bool PresentedContent(ContentRect& r) {
    std::lock_guard<std::mutex> lock(g_paramMutex);
    r = g_presented;
    return g_presentedKnown;
}

bool HasBars(const VkRect2D& content, VkExtent2D extent) {
    if (extent.width == 0 || extent.height == 0) return false;
    const VkRect2D v = ClipTo(content, extent);
    // A game too small to sample from, or bars thinner than 2% of the frame
    // (rounding, a few rows of a nearly matching aspect), aren't worth it.
    if (v.extent.width < 16 || v.extent.height < 16) return false;
    return v.extent.width * 50ull < extent.width * 49ull ||
           v.extent.height * 50ull < extent.height * 49ull;
}

bool Pass::Wanted(const VkRect2D* content, VkExtent2D extent) {
    if (IsActive()) return true;
    return AmbientFill() && content && HasBars(*content, extent);
}

// ── Pass ────────────────────────────────────────────────────────────────

void Pass::Defer(std::function<void()> fn) { m_deferred.push_back({ std::move(fn), 0 }); }

void Pass::AgeDeferred() {
    for (auto it = m_deferred.begin(); it != m_deferred.end();) {
        if (++it->age > kDeferFrames) {
            it->fn();
            it = m_deferred.erase(it);
        } else {
            ++it;
        }
    }
}

bool Pass::EnsurePipeline(VkFormat format) {
    VkDevice d = m_device;
    if (m_pipeline && m_format == format) return true;

    // Format changed: retire the old pass and everything made for it.
    if (m_pipeline || m_renderPass) {
        VkPipeline pipe = m_pipeline;
        VkRenderPass rp = m_renderPass;
        std::vector<VkFramebuffer> fbs;
        for (auto& [view, fb] : m_framebuffers) fbs.push_back(fb.fb);
        m_framebuffers.clear();
        Defer([d, pipe, rp, fbs]() {
            for (VkFramebuffer fb : fbs) vkDestroyFramebuffer(d, fb, nullptr);
            if (pipe) vkDestroyPipeline(d, pipe, nullptr);
            if (rp) vkDestroyRenderPass(d, rp, nullptr);
        });
        m_pipeline = VK_NULL_HANDLE;
        m_renderPass = VK_NULL_HANDLE;
    }
    m_format = format;

    if (!m_setLayout) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = 0;
        b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = 1;
        ci.pBindings = &b;
        if (vkCreateDescriptorSetLayout(d, &ci, nullptr, &m_setLayout) != VK_SUCCESS) return false;
    }
    if (!m_pool) {
        VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 };
        VkDescriptorPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        ci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        ci.maxSets = 8;
        ci.poolSizeCount = 1;
        ci.pPoolSizes = &size;
        if (vkCreateDescriptorPool(d, &ci, nullptr, &m_pool) != VK_SUCCESS) return false;
    }
    if (!m_sampler) {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        // The grade reads with texelFetch (no filtering); the fill's blur
        // samples the coarse levels trilinearly.
        ci.magFilter = VK_FILTER_LINEAR;
        ci.minFilter = VK_FILTER_LINEAR;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(d, &ci, nullptr, &m_sampler) != VK_SUCCESS) return false;
    }
    if (!m_layout) {
        VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants) };
        VkPipelineLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        ci.setLayoutCount = 1;
        ci.pSetLayouts = &m_setLayout;
        ci.pushConstantRangeCount = 1;
        ci.pPushConstantRanges = &range;
        if (vkCreatePipelineLayout(d, &ci, nullptr, &m_layout) != VK_SUCCESS) return false;
    }

    // Every pixel is rewritten, so the old contents needn't be loaded.
    VkAttachmentDescription ad{};
    ad.format = format;
    ad.samples = VK_SAMPLE_COUNT_1_BIT;
    ad.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ad.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ad.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ad.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    ad.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ad.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ar{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &ar;
    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments = &ad;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sp;
    if (vkCreateRenderPass(d, &rpci, nullptr, &m_renderPass) != VK_SUCCESS) return false;

    VkShaderModule vs = MakeModule(d, kMsaaFullscreenVertSpv, sizeof(kMsaaFullscreenVertSpv));
    VkShaderModule fs = MakeModule(d, kColorGradeFragSpv, sizeof(kColorGradeFragSpv));
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(d, vs, nullptr);
        if (fs) vkDestroyShaderModule(d, fs, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pci.stageCount = 2;
    pci.pStages = stages;
    pci.pVertexInputState = &vi;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState = &ms;
    pci.pColorBlendState = &cb;
    pci.pDynamicState = &ds;
    pci.layout = m_layout;
    pci.renderPass = m_renderPass;
    pci.subpass = 0;
    VkResult r = vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pci, nullptr, &m_pipeline);
    vkDestroyShaderModule(d, vs, nullptr);
    vkDestroyShaderModule(d, fs, nullptr);
    if (r != VK_SUCCESS) {
        m_pipeline = VK_NULL_HANDLE;
        return false;
    }
    LOG_INFO << "[ColorGrade] Pipeline ready for format " << format << std::endl;
    return true;
}

bool Pass::EnsureScratch(const VkPhysicalDeviceMemoryProperties& memProps, VkFormat format,
                         VkExtent2D extent) {
    VkDevice d = m_device;
    if (m_scratch && m_scratchFormat == format &&
        m_scratchExtent.width == extent.width && m_scratchExtent.height == extent.height)
        return true;

    if (m_scratch) {
        VkImage img = m_scratch;
        VkDeviceMemory mem = m_scratchMemory;
        VkImageView view = m_scratchView;
        VkDescriptorSet set = m_set;
        VkDescriptorPool pool = m_pool;
        Defer([d, img, mem, view, set, pool]() {
            if (set) vkFreeDescriptorSets(d, pool, 1, &set);
            if (view) vkDestroyImageView(d, view, nullptr);
            if (img) vkDestroyImage(d, img, nullptr);
            if (mem) vkFreeMemory(d, mem, nullptr);
        });
        m_scratch = VK_NULL_HANDLE;
        m_scratchMemory = VK_NULL_HANDLE;
        m_scratchView = VK_NULL_HANDLE;
        m_set = VK_NULL_HANDLE;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = { extent.width, extent.height, 1 };
    // Mip levels for the fill's blur, built by blits from level 0.
    const uint32_t mips = CanBlitLinear(format) ? MipCount(extent) : 1;
    ici.mipLevels = mips;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                (mips > 1 ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d, &ici, nullptr, &m_scratch) != VK_SUCCESS) {
        m_scratch = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(d, m_scratch, &req);
    int type = FindMemoryType(memProps, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type < 0) type = FindMemoryType(memProps, req.memoryTypeBits, 0);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = (uint32_t)std::max(type, 0);
    if (type < 0 || vkAllocateMemory(d, &mai, nullptr, &m_scratchMemory) != VK_SUCCESS) {
        vkDestroyImage(d, m_scratch, nullptr);
        m_scratch = VK_NULL_HANDLE;
        m_scratchMemory = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(d, m_scratch, m_scratchMemory, 0);

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = m_scratch;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = m_pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &m_setLayout;
    if (vkCreateImageView(d, &vci, nullptr, &m_scratchView) != VK_SUCCESS ||
        vkAllocateDescriptorSets(d, &dai, &m_set) != VK_SUCCESS) {
        if (m_scratchView) vkDestroyImageView(d, m_scratchView, nullptr);
        vkDestroyImage(d, m_scratch, nullptr);
        vkFreeMemory(d, m_scratchMemory, nullptr);
        m_scratch = VK_NULL_HANDLE;
        m_scratchMemory = VK_NULL_HANDLE;
        m_scratchView = VK_NULL_HANDLE;
        m_set = VK_NULL_HANDLE;
        return false;
    }

    VkDescriptorImageInfo dii{ m_sampler, m_scratchView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = m_set;
    w.dstBinding = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &dii;
    vkUpdateDescriptorSets(d, 1, &w, 0, nullptr);

    m_scratchFormat = format;
    m_scratchExtent = extent;
    m_scratchMips = mips;
    return true;
}

// Level 0 holds the frame (TRANSFER_DST); halve it down the chain. Leaves every
// level in TRANSFER_SRC except the last, still TRANSFER_DST.
void Pass::RecordMips(VkCommandBuffer cmd) {
    int32_t w = (int32_t)m_scratchExtent.width, h = (int32_t)m_scratchExtent.height;
    for (uint32_t level = 1; level < m_scratchMips; ++level) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = m_scratch;
        b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 1, 0, 1 };
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &b);
        const int32_t nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        VkImageBlit blit{};
        blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1 };
        blit.srcOffsets[1] = { w, h, 1 };
        blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
        blit.dstOffsets[1] = { nw, nh, 1 };
        vkCmdBlitImage(cmd, m_scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       m_scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        w = nw;
        h = nh;
    }
}

VkFramebuffer Pass::FramebufferFor(VkImageView view, VkExtent2D extent) {
    auto it = m_framebuffers.find(view);
    if (it != m_framebuffers.end()) {
        if (it->second.extent.width == extent.width && it->second.extent.height == extent.height)
            return it->second.fb;
        VkDevice d = m_device;
        VkFramebuffer old = it->second.fb;
        Defer([d, old]() { vkDestroyFramebuffer(d, old, nullptr); });
        m_framebuffers.erase(it);
    }
    VkFramebufferCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fci.renderPass = m_renderPass;
    fci.attachmentCount = 1;
    fci.pAttachments = &view;
    fci.width = extent.width;
    fci.height = extent.height;
    fci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (vkCreateFramebuffer(m_device, &fci, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    m_framebuffers[view] = { fb, extent };
    return fb;
}

bool Pass::Record(VkDevice device, const VkPhysicalDeviceMemoryProperties& memProps,
                  VkCommandBuffer cmd, VkImage image, VkImageView view,
                  VkFormat format, VkExtent2D extent, const VkRect2D* content,
                  VkImageLayout layout, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess) {
    if (m_device && m_device != device) Shutdown();
    m_device = device;
    AgeDeferred();

    const Params params = GetParams();
    const bool grade = !params.IsNeutral();
    bool ambient = AmbientFill() && content && HasBars(*content, extent) && CanBlitLinear(format);
    if ((!grade && !ambient) || !cmd || !image || !view || extent.width == 0 || extent.height == 0)
        return false;

    if (!EnsurePipeline(format) || !EnsureScratch(memProps, format, extent)) {
        static bool s_logged = false;
        if (!s_logged) {
            LOG_ERROR << "[ColorGrade] Could not set up the post pass; presenting the frame as is" << std::endl;
            s_logged = true;
        }
        return false;
    }
    VkFramebuffer fb = FramebufferFor(view, extent);
    if (!fb) return false;
    if (m_scratchMips < 2) ambient = false;
    if (!grade && !ambient) return false;

    const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to,
                       VkAccessFlags srcA, VkAccessFlags dstA) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = range;
        b.srcAccessMask = srcA;
        b.dstAccessMask = dstA;
        return b;
    };

    const VkImageSubresourceRange allMips{ VK_IMAGE_ASPECT_COLOR_BIT, 0, m_scratchMips, 0, 1 };

    // 1. Target → TRANSFER_SRC; scratch → TRANSFER_DST (after any earlier
    //    frame's shader reads of it: one scratch is shared by frames in flight).
    {
        VkImageMemoryBarrier b[2] = {
            barrier(image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, srcAccess, VK_ACCESS_TRANSFER_READ_BIT),
            barrier(m_scratch, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                    VK_ACCESS_TRANSFER_WRITE_BIT),
        };
        b[1].subresourceRange = allMips;
        vkCmdPipelineBarrier(cmd, srcStage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    }

    // 2. Copy the frame out.
    VkImageCopy copy{};
    copy.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.extent = { extent.width, extent.height, 1 };
    vkCmdCopyImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   m_scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    // 2b. For the fill, the blur's mip chain. The levels below the last end
    //     up TRANSFER_SRC; without the fill they all stay TRANSFER_DST
    //     (the grade reads only level 0, the others hold nothing).
    if (ambient) RecordMips(cmd);
    const uint32_t srcLevels = ambient ? m_scratchMips - 1 : 0;

    // 3. Scratch → sampled; target → color attachment.
    {
        VkImageMemoryBarrier b[3] = {
            barrier(m_scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
            barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
            barrier(m_scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT),
        };
        b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, srcLevels, m_scratchMips - srcLevels, 0, 1 };
        b[2].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, std::max(srcLevels, 1u), 0, 1 };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             0, 0, nullptr, 0, nullptr, srcLevels ? 3 : 2, b);
    }

    // 4. Draw the graded frame back.
    VkRenderPassBeginInfo rbi{};
    rbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rbi.renderPass = m_renderPass;
    rbi.framebuffer = fb;
    rbi.renderArea.extent = extent;
    vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
    VkViewport vp{ 0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f };
    VkRect2D sc{ { 0, 0 }, extent };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &m_set, 0, nullptr);
    PushConstants pc{};
    pc.content[0] = 0.0f;
    pc.content[1] = 0.0f;
    pc.content[2] = (float)extent.width;
    pc.content[3] = (float)extent.height;
    pc.brightness = params.brightness;
    pc.contrast = params.contrast;
    pc.gamma = params.gamma;
    pc.saturation = params.saturation;
    pc.vibrance = params.vibrance;
    pc.srgbTarget = IsSrgb(format) ? 1u : 0u;
    pc.flags = (grade ? kFlagGrade : 0u) | (ambient ? kFlagAmbient : 0u);
    if (ambient) {
        const AmbientParams ap = GetAmbientParams();
        pc.content[0] = (float)content->offset.x;
        pc.content[1] = (float)content->offset.y;
        pc.content[2] = (float)(int64_t(content->offset.x) + content->extent.width);
        pc.content[3] = (float)(int64_t(content->offset.y) + content->extent.height);
        // A coarse texel about 1/40 of the visible game's height: a blur that
        // keeps only broad color, whatever the resolution.
        const VkRect2D v = ClipTo(*content, extent);
        const float shorter = (float)std::min(v.extent.width, v.extent.height);
        const float baseLod = std::log2(std::max(shorter, 1.0f) / 40.0f) +
                              std::log2(std::max(ap.blur, 0.05f));
        pc.blurLod = std::clamp(baseLod, 0.0f, (float)(m_scratchMips - 2));
        pc.ambientIntensity = ap.intensity;
        pc.ambientSaturation = ap.saturation;
        pc.ambientShadow = ap.shadow;
        pc.ambientVignette = ap.vignette;
    }
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    // 5. Make the writes visible to whatever draws next (overlay LOAD pass).
    {
        VkImageMemoryBarrier b = barrier(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    return true;
}

void Pass::ForgetView(VkImageView view) {
    auto it = m_framebuffers.find(view);
    if (it == m_framebuffers.end()) return;
    vkDestroyFramebuffer(m_device, it->second.fb, nullptr);
    m_framebuffers.erase(it);
}

void Pass::ForgetAllViews() {
    for (auto& [view, fb] : m_framebuffers) vkDestroyFramebuffer(m_device, fb.fb, nullptr);
    m_framebuffers.clear();
}

void Pass::Shutdown() {
    if (!m_device) return;
    VkDevice d = m_device;
    for (auto& def : m_deferred) def.fn();
    m_deferred.clear();
    ForgetAllViews();
    if (m_set) vkFreeDescriptorSets(d, m_pool, 1, &m_set);
    if (m_scratchView) vkDestroyImageView(d, m_scratchView, nullptr);
    if (m_scratch) vkDestroyImage(d, m_scratch, nullptr);
    if (m_scratchMemory) vkFreeMemory(d, m_scratchMemory, nullptr);
    if (m_pipeline) vkDestroyPipeline(d, m_pipeline, nullptr);
    if (m_renderPass) vkDestroyRenderPass(d, m_renderPass, nullptr);
    if (m_layout) vkDestroyPipelineLayout(d, m_layout, nullptr);
    if (m_sampler) vkDestroySampler(d, m_sampler, nullptr);
    if (m_pool) vkDestroyDescriptorPool(d, m_pool, nullptr);
    if (m_setLayout) vkDestroyDescriptorSetLayout(d, m_setLayout, nullptr);
    m_device = VK_NULL_HANDLE;
    m_format = VK_FORMAT_UNDEFINED;
    m_renderPass = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_pipeline = VK_NULL_HANDLE;
    m_setLayout = VK_NULL_HANDLE;
    m_pool = VK_NULL_HANDLE;
    m_sampler = VK_NULL_HANDLE;
    m_scratch = VK_NULL_HANDLE;
    m_scratchMemory = VK_NULL_HANDLE;
    m_scratchView = VK_NULL_HANDLE;
    m_set = VK_NULL_HANDLE;
    m_scratchFormat = VK_FORMAT_UNDEFINED;
    m_scratchExtent = {};
}

} // namespace ColorGrade
