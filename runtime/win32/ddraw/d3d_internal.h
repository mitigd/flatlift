#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>
#include <string>
#include <map>
#include <utility>
#include "ddraw_internal.h"

// Forward declarations for Vulkan types
typedef struct VkImage_T* VkImage;
typedef struct VkDeviceMemory_T* VkDeviceMemory;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkCommandPool_T* VkCommandPool;
typedef struct VkFramebuffer_T* VkFramebuffer;
typedef struct VkRenderPass_T* VkRenderPass;
typedef struct VkImageView_T* VkImageView;
typedef struct VkPipeline_T* VkPipeline;
typedef struct VkPipelineLayout_T* VkPipelineLayout;
typedef struct VkBuffer_T* VkBuffer;
typedef struct VkDescriptorSetLayout_T* VkDescriptorSetLayout;
typedef struct VkDescriptorPool_T* VkDescriptorPool;
typedef struct VkDescriptorSet_T* VkDescriptorSet;
typedef struct VkSampler_T* VkSampler;
typedef struct VkFence_T* VkFence;
struct D3DMsaa; // d3d_msaa.h
struct D3DGpuBlt; // d3d_gpublt.h

namespace DDraw {

// Stage sampler variants:
//   0..191:   D3DTSS_ADDRESSU (2 bits) | ADDRESSV (2 bits) | magPoint (1) |
//             minPoint (1) | mipFilter (2: 0=none, 1=point, 2=linear).
//   192..255: anisotropic linear+trilinear (2x/4x/8x/16x, 4 levels x 16 address modes).
// Variant 0 (wrap/wrap/linear/linear/no-mip) is the device's default sampler.
constexpr uint32_t kSamplerVariants = 256;

struct VulkanTexture {
    VkImage image = nullptr;
    VkDeviceMemory memory = nullptr;
    VkImageView view = nullptr;
    VkDescriptorSet descSet = nullptr;
    VkDescriptorSet variantSets[kSamplerVariants] = {}; // lazily built, [0] unused
    uint32_t uniquenessValue = 0xFFFFFFFF;
    uint32_t width = 0;
    uint32_t height = 0;      // a cube map's atlas: 6 faces high
    uint32_t mipLevels = 0;   // a cube atlas has its faces' count, not its own
};

struct InternalD3DDeviceDesc {
    uint32_t dwSize;
    uint32_t dwFlags;
    // Basic caps fields from D3D7
    uint32_t dwDevCaps;
    uint32_t dwDeviceRenderBitDepth;
    uint32_t dwDeviceZBufferBitDepth;
    // ... more caps can be added as needed
};

// D3D7 transform state types
constexpr uint32_t D3DTRANSFORMSTATE_WORLD = 1;
constexpr uint32_t D3DTRANSFORMSTATE_VIEW = 2;
constexpr uint32_t D3DTRANSFORMSTATE_PROJECTION = 3;
constexpr uint32_t D3DTRANSFORMSTATE_WORLD1 = 4;
constexpr uint32_t D3DTRANSFORMSTATE_WORLD2 = 5;
constexpr uint32_t D3DTRANSFORMSTATE_WORLD3 = 6;
constexpr uint32_t D3DTRANSFORMSTATE_TEXTURE0 = 16;
constexpr uint32_t D3DTRANSFORMSTATE_TEXTURE1 = 17;
constexpr uint32_t D3DTRANSFORMSTATE_MAX = 20;

// D3D7 texture stage state types
constexpr uint32_t D3DTSS_COLOROP = 1;
constexpr uint32_t D3DTSS_COLORARG1 = 2;
constexpr uint32_t D3DTSS_COLORARG2 = 3;
constexpr uint32_t D3DTSS_ALPHAOP = 4;
constexpr uint32_t D3DTSS_ALPHAARG1 = 5;
constexpr uint32_t D3DTSS_ALPHAARG2 = 6;
constexpr uint32_t D3DTSS_BUMPENVMAT00 = 7;
constexpr uint32_t D3DTSS_BUMPENVMAT01 = 8;
constexpr uint32_t D3DTSS_BUMPENVMAT10 = 9;
constexpr uint32_t D3DTSS_BUMPENVMAT11 = 10;
constexpr uint32_t D3DTSS_TEXCOORDINDEX = 11;
constexpr uint32_t D3DTSS_ADDRESS = 12;
constexpr uint32_t D3DTSS_ADDRESSU = 13;
constexpr uint32_t D3DTSS_ADDRESSV = 14;
constexpr uint32_t D3DTSS_BORDERCOLOR = 15;
constexpr uint32_t D3DTSS_MAGFILTER = 16;
constexpr uint32_t D3DTSS_MINFILTER = 17;
constexpr uint32_t D3DTSS_MIPFILTER = 18;
constexpr uint32_t D3DTSS_MIPMAPLODBIAS = 19;
constexpr uint32_t D3DTSS_MAXMIPLEVEL = 20;
constexpr uint32_t D3DTSS_MAXANISOTROPY = 21;
constexpr uint32_t D3DTSS_BUMPENVLSCALE = 22;
constexpr uint32_t D3DTSS_BUMPENVLOFFSET = 23;
constexpr uint32_t D3DTSS_TEXTURETRANSFORMFLAGS = 24;
constexpr uint32_t D3DTSS_COLORARG0 = 26;
constexpr uint32_t D3DTSS_ALPHAARG0 = 27;
constexpr uint32_t D3DTSS_RESULTARG = 28;
constexpr uint32_t D3DTSS_MAX = 32;

// D3D7 render state types (subset of commonly-used ones)
constexpr uint32_t D3DRENDERSTATE_TEXTUREHANDLE = 1;
constexpr uint32_t D3DRENDERSTATE_ZENABLE = 7;
constexpr uint32_t D3DRENDERSTATE_FILLMODE = 8;
constexpr uint32_t D3DRENDERSTATE_SHADEMODE = 9;
constexpr uint32_t D3DRENDERSTATE_ZWRITEENABLE = 14;
constexpr uint32_t D3DRENDERSTATE_ALPHATESTENABLE = 15;
constexpr uint32_t D3DRENDERSTATE_SRCBLEND = 19;
constexpr uint32_t D3DRENDERSTATE_DESTBLEND = 20;
constexpr uint32_t D3DRENDERSTATE_TEXTUREMAPBLEND = 21;
constexpr uint32_t D3DRENDERSTATE_CULLMODE = 22;
constexpr uint32_t D3DRENDERSTATE_ZFUNC = 23;
constexpr uint32_t D3DRENDERSTATE_ALPHAREF = 24;
constexpr uint32_t D3DRENDERSTATE_COLORKEYENABLE = 41;
constexpr uint32_t D3DRENDERSTATE_ALPHAFUNC = 25;
constexpr uint32_t D3DRENDERSTATE_DITHERENABLE = 26;
constexpr uint32_t D3DRENDERSTATE_ALPHABLENDENABLE = 27;
constexpr uint32_t D3DRENDERSTATE_FOGENABLE = 28;
constexpr uint32_t D3DRENDERSTATE_SPECULARENABLE = 29;
constexpr uint32_t D3DRENDERSTATE_FOGCOLOR = 34;
constexpr uint32_t D3DRENDERSTATE_FOGTABLEMODE = 35;
constexpr uint32_t D3DRENDERSTATE_FOGSTART = 36;
constexpr uint32_t D3DRENDERSTATE_FOGEND = 37;
constexpr uint32_t D3DRENDERSTATE_FOGDENSITY = 38;
constexpr uint32_t D3DRENDERSTATE_RANGEFOGENABLE = 48;
constexpr uint32_t D3DRENDERSTATE_STENCILENABLE = 52;
constexpr uint32_t D3DRENDERSTATE_TEXTUREFACTOR = 60;
constexpr uint32_t D3DRENDERSTATE_LIGHTING = 137;
constexpr uint32_t D3DRENDERSTATE_AMBIENT = 139;
constexpr uint32_t D3DRENDERSTATE_FOGVERTEXMODE = 140;
constexpr uint32_t D3DRENDERSTATE_COLORVERTEX = 141;
constexpr uint32_t D3DRENDERSTATE_LOCALVIEWER = 142;
constexpr uint32_t D3DRENDERSTATE_DIFFUSEMATERIALSOURCE = 145;  // D3DMCS_MATERIAL=0, COLOR1=1, COLOR2=2
constexpr uint32_t D3DRENDERSTATE_SPECULARMATERIALSOURCE = 146;
constexpr uint32_t D3DRENDERSTATE_AMBIENTMATERIALSOURCE = 147;
constexpr uint32_t D3DRENDERSTATE_EMISSIVEMATERIALSOURCE = 148;
constexpr uint32_t D3DRENDERSTATE_MAX = 256;

// D3DMATRIX (16 floats)
struct D3DMATRIX {
    float m[4][4];
    D3DMATRIX() { for (uint32_t i = 0; i < 16; i++) ((float*)this)[i] = (i % 5 == 0) ? 1.0f : 0.0f; } // identity
};

// D3DVIEWPORT7
struct D3DVIEWPORT7 {
    uint32_t dwX, dwY, dwWidth, dwHeight;
    float dvMinZ, dvMaxZ;
};

// D3DMATERIAL7
struct D3DMATERIAL7 {
    float diffuse[4];
    float ambient[4];
    float specular[4];
    float emissive[4];
    float power;
};

// D3DLIGHT7
struct D3DLIGHT7 {
    uint32_t dwType;
    float diffuse[4];
    float specular[4];
    float ambient[4];
    float position[3];
    float direction[3];
    float range, falloff;
    float attenuation0, attenuation1, attenuation2;
    float theta, phi;
};

// D3D7 state the guest writes directly: inline SetRenderState/SetTransform/...
// stubs (d3ddev_v7.cpp) store into this block without a VM exit, and the host
// reads it at draw time. Lives in guest memory; the device object holds its
// address at +24. Offsets are baked into those stubs (static_asserts below).
struct D3DGuestState {
    uint32_t renderstate[D3DRENDERSTATE_MAX];
    uint32_t textureStageState[8][D3DTSS_MAX];
    D3DMATRIX transforms[D3DTRANSFORMSTATE_MAX];
    D3DMATERIAL7 material;
    uint32_t materialSet;          // SetMaterial seen: D3D7 lighting state is live
    uint32_t lightEnable[8];
    uint32_t textures[8];          // surface addresses per stage
    uint32_t recordingStateBlock;  // BeginStateBlock..EndStateBlock: SetRenderState traps
    // ComputeSphereVisibility plane cache. gen changes whenever the planes'
    // inputs do (transforms, clip planes, CLIPPLANEENABLE); the inline stub
    // classifies only while planesGen == gen and traps otherwise.
    uint32_t gen;
    uint32_t planesGen;
    uint32_t planeMask;            // planes to test (bit i)
    uint32_t planeAtInfinity;      // planes with no normal: radius ignored
    uint32_t pad;
    double planes[12][4];          // D3DVIS order, then user clip planes 0..5
    // Command ring: with a ring, the setter stubs also append their change and
    // the DrawPrimitive stub appends the draw (with a copy of its vertices); the
    // host replays the records in order before handling any trapped call.
    uint32_t ringBase;             // guest address; 0 = no ring (setters only write this block)
    uint32_t ringSize;
    uint32_t ringWrite;            // bytes of committed records
    uint32_t drawEnabled;          // between BeginScene and EndScene
    uint32_t fvfCache[4][2];       // {fvf, vertex stride} the DrawPrimitive stub may record
};
namespace D3DGuestLayout {
constexpr uint32_t kDeviceStateOffset = 24; // device object field holding the block address
constexpr uint32_t kRenderState = 0;
constexpr uint32_t kTextureStageState = 1024;
constexpr uint32_t kTransforms = 2048;
constexpr uint32_t kMaterial = 3328;
constexpr uint32_t kMaterialSet = 3396;
constexpr uint32_t kLightEnable = 3400;
constexpr uint32_t kTextures = 3432;
constexpr uint32_t kRecording = 3464;
constexpr uint32_t kGen = 3468;
constexpr uint32_t kPlanesGen = 3472;
constexpr uint32_t kPlaneMask = 3476;
constexpr uint32_t kPlaneAtInfinity = 3480;
constexpr uint32_t kPlanes = 3488;
constexpr uint32_t kRingBase = 3872;
constexpr uint32_t kRingSize = 3876;
constexpr uint32_t kRingWrite = 3880;
constexpr uint32_t kDrawEnabled = 3884;
constexpr uint32_t kFvfCache = 3888;
// Ring record opcodes (first dword of each record; all fields are dwords)
constexpr uint32_t kOpRenderState = 1;       // state, value
constexpr uint32_t kOpTextureStageState = 2; // stage, type, value (D3DTSS_ADDRESS also sets ADDRESSU/V)
constexpr uint32_t kOpTexture = 3;           // stage, surface
constexpr uint32_t kOpLightEnable = 4;       // index (< 8), enable (0/1)
constexpr uint32_t kOpMaterial = 5;          // D3DMATERIAL7 (17 dwords)
constexpr uint32_t kOpTransform = 6;         // type, D3DMATRIX (16 dwords)
// Draw records: the first field is primType | (D3DDP_* flags << 8).
constexpr uint32_t kOpDraw = 7;              // primType, fvf, count, bytes, vertex bytes
constexpr uint32_t kOpDrawIndexed = 8;       // primType, fvf, vertexCount, indexCount, vertex bytes, index bytes
                                             // (then the vertices, then the 16-bit indices padded to 4 bytes)
}
static_assert(sizeof(D3DMATRIX) == 64 && sizeof(D3DMATERIAL7) == 68, "D3D struct sizes");
static_assert(offsetof(D3DGuestState, textureStageState) == D3DGuestLayout::kTextureStageState, "layout");
static_assert(offsetof(D3DGuestState, transforms) == D3DGuestLayout::kTransforms, "layout");
static_assert(offsetof(D3DGuestState, material) == D3DGuestLayout::kMaterial, "layout");
static_assert(offsetof(D3DGuestState, materialSet) == D3DGuestLayout::kMaterialSet, "layout");
static_assert(offsetof(D3DGuestState, lightEnable) == D3DGuestLayout::kLightEnable, "layout");
static_assert(offsetof(D3DGuestState, textures) == D3DGuestLayout::kTextures, "layout");
static_assert(offsetof(D3DGuestState, recordingStateBlock) == D3DGuestLayout::kRecording, "layout");
static_assert(offsetof(D3DGuestState, gen) == D3DGuestLayout::kGen, "layout");
static_assert(offsetof(D3DGuestState, planesGen) == D3DGuestLayout::kPlanesGen, "layout");
static_assert(offsetof(D3DGuestState, planeMask) == D3DGuestLayout::kPlaneMask, "layout");
static_assert(offsetof(D3DGuestState, planeAtInfinity) == D3DGuestLayout::kPlaneAtInfinity, "layout");
static_assert(offsetof(D3DGuestState, planes) == D3DGuestLayout::kPlanes, "layout");
static_assert(offsetof(D3DGuestState, ringBase) == D3DGuestLayout::kRingBase, "layout");
static_assert(offsetof(D3DGuestState, ringSize) == D3DGuestLayout::kRingSize, "layout");
static_assert(offsetof(D3DGuestState, ringWrite) == D3DGuestLayout::kRingWrite, "layout");
static_assert(offsetof(D3DGuestState, drawEnabled) == D3DGuestLayout::kDrawEnabled, "layout");
static_assert(offsetof(D3DGuestState, fvfCache) == D3DGuestLayout::kFvfCache, "layout");

// D3D Device state (Vulkan resources + D3D state tracking)
struct D3DDeviceState {
    uint32_t guestAddr;           // Guest address of the device object
    uint32_t width;               // Render target width
    uint32_t height;              // Render target height
    // Size of offscreenImage/depthImage/framebuffer (>= width x height; set at
    // creation, grown by SetRenderTarget for a larger target).
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;

    // Vulkan resources
    VkImage offscreenImage;
    VkDeviceMemory offscreenMemory;
    VkImageView offscreenImageView;
    VkImage depthImage;
    VkDeviceMemory depthMemory;
    VkImageView depthImageView;
    VkRenderPass renderPass;
    VkFramebuffer framebuffer;
    D3DMsaa* msaa = nullptr;       // multisampled targets (FL_D3D_MSAA); null or 1 sample: off
    D3DGpuBlt* gpuBlt = nullptr;   // DirectDraw Blts done on the GPU (d3d_gpublt.h); created on first use
    VkCommandBuffer commandBuffer;
    VkPipeline graphicsPipeline;
    VkPipelineLayout pipelineLayout;
    std::map<uint32_t, VkPipeline> pipelineVariants; // keyed by packed blend/depth render states
    // Vertex-shader T&L pipelines: the packed render-state key, then the vertex
    // layout (stride, 7 offsets, 7 formats).
    std::map<std::array<uint32_t, 16>, VkPipeline> tnlPipelineVariants;
    
    // Rendering state
    bool inScene;                 // Between BeginScene/EndScene?
    bool drawPretransformed = false; // the draw being bound uses XYZRHW vertices
    bool drawPointsOrLines = false;  // ... is a point/line list or strip (drawn as quads, never culled)
    bool everBeganScene = false;  // The guest has called BeginScene on this device at least once
    bool implicitScene = false;   // The current scene was begun by a draw issued outside one
    bool sceneSuspended = false;  // In a scene, but flushed for a DirectDraw access: the
                                  // command buffer is ended until the next recorded command
    uint32_t clearColor;          // Current clear color (ARGB)
    
    // D3D state tracking. gs is the API-visible state the inline stubs write
    // (localGuestState until BindGuestState moves it into guest memory). The
    // pointers below view replayState, the state draws are rendered with: it
    // trails gs by the unreplayed ring records, and without a ring it is
    // pulled from gs whenever the host handles a call (GetDeviceState).
    D3DGuestState localGuestState;
    D3DGuestState* gs = nullptr;
    D3DGuestState replayState;
    bool replaying = false;          // ReplayRing is running (no nested replay/pull)
    uint32_t fvfCacheNext = 0;       // round-robin slot in gs->fvfCache
    D3DMATRIX* transforms = nullptr;
    D3DVIEWPORT7 viewport;
    // DX5/6 IDirect3DViewport mapping for untransformed vertices. kind 0 = none
    // (D3D7 path: clip space maps straight onto the render target); 1 = D3DVIEWPORT
    // (screen = centre + ndc * dvScale); 2 = D3DVIEWPORT2 (clip rect -> viewport rect).
    struct LegacyViewportMap {
        int kind = 0;
        float x = 0, y = 0, w = 0, h = 0;
        float scaleX = 0, scaleY = 0;
        float clipX = 0, clipY = 0, clipW = 0, clipH = 0;
    } legacyViewport;
    uint32_t currentLegacyViewport = 0; // IDirect3DViewport the mapping came from
    D3DMATERIAL7* material = nullptr;
    float processLastPower = 0.0f; // ProcessVertices: last non-zero material power (see ProcessVertices)
    D3DLIGHT7 lights[8];
    bool lightSet[8] = {};
    std::map<uint32_t, D3DLIGHT7> extraLights;
    std::map<uint32_t, bool> extraLightEnable;
    uint32_t* lightEnable = nullptr;
    uint32_t* renderstate = nullptr;
    uint32_t lightCount;
    uint32_t parentD3DAddr;          // Guest address of parent IDirect3D7 object
    uint32_t renderTargetAddr;       // Guest address of current render target surface
    uint32_t renderTargetIface;      // Interface the game passed (may be a QI wrapper), for GetRenderTarget
    bool renderTargetIfaceUnowned;   // renderTargetIface holds no reference (IDirect3DDevice2 given a Z-buffer)
    uint32_t deviceDevCaps;          // D3DDEVICEDESC7::dwDevCaps for created device type
    uint8_t deviceGuid[16];          // GUID reported by EnumDevices/GetCaps
    uint32_t* textures = nullptr;    // Texture binding per stage (surface addresses)
    uint32_t (*textureStageState)[D3DTSS_MAX] = nullptr; // Per-stage texture state
    float clipPlanes[6][4];          // User clip planes (up to 6)
    // D3DCLIPSTATUS for Set/GetClipStatus. Draws grow the extents (screen pixels)
    // once the game has used the clip status; Revenant sizes its per-frame restore
    // of background colour and depth from them.
    struct ClipStatus {
        uint32_t flags = 0, status = 0;
        float minx = 0, maxx = 0, miny = 0, maxy = 0, minz = 0, maxz = 0;
    } clipStatus;
    bool clipStatusUsed = false;
    // DX5/6 D3DLIGHTSTATE_MATERIAL handle (a material object address). While set, lit
    // vertices use that material and the current IDirect3DViewport's lights.
    uint32_t legacyMaterial = 0;

    // State block recording (the recording flag is gs->recordingStateBlock)
    uint32_t nextBlockHandle;
    std::map<uint32_t, std::vector<uint32_t>> stateBlocks; // handle → state changes
    std::vector<uint32_t> pendingStateChanges; // (state, value) pairs during recording
    
    // Render target persistence: the Vulkan attachments keep their contents across
    // scenes, so BeginScene only re-uploads the guest render target when CPU
    // memory changed since the last upload or demand-driven readback.
    bool colorPrimed = false;              // offscreen image holds valid contents
    bool depthPrimed = false;              // depth image transitioned + cleared once
    uint32_t writebackSurface = 0;         // render target the snapshot belongs to
    std::vector<uint8_t> writebackSnapshot; // guest bytes at the last sync
    uint32_t colorSyncUniqueness = 0;      // render target uniquenessValue at the last check
    // EndScene leaves the rendered rows on the GPU; OnRenderTargetAccess (Flip, Lock,
    // Blt, GetDC, present) copies them to guest memory when the CPU needs them.
    bool gpuColorDirty = false;             // GPU color has not been copied to guest memory
    // Scenes left that still copy the colour image into the readback buffer: set when the
    // CPU read the render target, so a game that does so every frame keeps the one-submit path.
    uint32_t readbackScenes = 0;
    uint32_t gpuDirtyRowBegin = 0, gpuDirtyRowEnd = 0;
    // Colour rows staged for the next recorded upload ([begin, end), empty if equal),
    // rows the GPU image must re-upload even if the guest bytes match the snapshot, and
    // the rows the current command buffer's upload covers (lost if the scene is dropped).
    uint32_t colorStagedBegin = 0, colorStagedEnd = 0;
    uint32_t colorForceBegin = 0, colorForceEnd = 0;
    uint32_t colorRecordedBegin = 0, colorRecordedEnd = 0;
    // Since BeginScene (or the last mid-scene writeback): whether anything was drawn or
    // cleared, and which rows of the colour image that may have changed.
    bool sceneHasWork = false;
    uint32_t drawnRowBegin = 0, drawnRowEnd = 0;
    uint32_t depthSyncSurface = 0;          // guest z-buffer last uploaded to depthImage
    bool gpuDepthDirty = false;            // GPU depth needs materializing before CPU access
    std::vector<uint8_t> depthSnapshot;     // its bytes at that upload
    uint32_t depthSyncUniqueness = 0;       // z surface uniquenessValue at the last check
    uint32_t depthForceBegin = 0, depthForceEnd = 0; // z rows to re-upload even if unchanged (DEPTHFILL)
    struct PendingDepthClear { int32_t x, y; uint32_t w, h; float depth; };
    std::vector<PendingDepthClear> pendingDepthClears; // DEPTHFILLs the sync can't carry
    // Clears issued outside a scene (Unreal clears before BeginScene every frame).
    // Recorded at the next BeginScene instead of running a scene of their own;
    // FlushPendingClears runs them first if DirectDraw touches the target.
    struct PendingClear {
        uint32_t flags, color; float z; // D3DCLEAR_TARGET/ZBUFFER, as passed to Clear
        struct Rect { int32_t x, y; uint32_t w, h; };
        std::vector<Rect> rects;        // already clipped to the viewport
    };
    std::vector<PendingClear> pendingClears;

    // Deferred cleanup: VkBuffers must live until cmd buffer completes
    std::vector<std::pair<VkBuffer, VkDeviceMemory>> pendingCleanup;
    // EndScene submits asynchronously. Reusing the command buffer, staging or
    // vertex stream and freeing scene resources requires this fence to finish.
    VkFence sceneFence = nullptr;
    bool scenePending = false;
    // ReadbackGeneration of the copy the last EndScene recorded (0: none). Valid
    // for WriteBackRenderTarget only while it still equals the current generation.
    uint64_t readbackGeneration = 0;
    // Textures replaced mid-scene: draws already recorded still bind their
    // descriptor set, so they are destroyed only after the scene's submit completes.
    std::vector<VulkanTexture> retiredTextures;
    // Released texture images kept for same-size uploads: animated textures
    // (Unreal fire/water) re-upload every frame and GPU allocation is slow.
    std::vector<VulkanTexture> freeTextureImages;
    // Sizes that missed the free pool, and how many missed in one burst: the pool is
    // refilled to that count between scenes so the next burst (a texture set loaded
    // in one frame) finds images ready instead of allocating ~0.25 ms each.
    struct TexturePoolWant { uint32_t width = 0, height = 0, mipLevels = 0, want = 0, misses = 0; };
    std::vector<TexturePoolWant> texturePoolWants;
    // Uploads run ahead of the scene on the graphics queue. Each slot owns its
    // staging bytes until its fence completes; never overwrite pending copies.
    struct TextureUpload {
        VkBuffer buffer = nullptr;
        VkDeviceMemory memory = nullptr;
        void* mapped = nullptr;
        uint64_t capacity = 0;
        VkCommandBuffer command = nullptr;
        VkFence fence = nullptr;
        bool pending = false;
    };
    VkCommandPool textureUploadPool = nullptr;
    std::vector<TextureUpload> textureUploads;
    // What the current command buffer has bound, to skip redundant binds.
    // Reset whenever a render pass begins.
    VkPipeline boundPipeline = nullptr;
    VkDescriptorSet boundDescSet = nullptr;
    VkDescriptorSet boundDescSet1 = nullptr; // set 1: stage 1's texture
    VkDescriptorSet boundDescSet2 = nullptr; // set 2: stage 2's texture
    bool boundScissorValid = false;
    int32_t boundScissor[4] = {};
    bool boundPushValid = false;
    uint32_t boundPush[32] = {};

    // Vertex-shader T&L constants (TnlConstants in d3d_internal.cpp): a mapped ring
    // bound as set 3 with a dynamic offset. BeginScene rewinds it; a draw that does
    // not fit falls back to the CPU path.
    VkDescriptorSetLayout tnlSetLayout = nullptr;
    VkDescriptorPool tnlPool = nullptr;
    VkDescriptorSet tnlSet = nullptr;
    VkBuffer tnlBuffer = nullptr;
    VkDeviceMemory tnlMemory = nullptr;
    uint8_t* tnlMapped = nullptr;
    uint64_t tnlOffset = 0;              // next free byte
    int64_t tnlLastOffset = -1;          // offset of tnlLast in the ring, -1 if none this scene
    std::vector<uint8_t> tnlLast;        // the constants last written, reused while unchanged
    uint32_t tnlBoundOffset = UINT32_MAX; // dynamic offset set 3 is bound with

    // Persistent mapped vertex stream: draws append, BeginScene rewinds.
    VkBuffer streamBuffer = nullptr;
    VkDeviceMemory streamMemory = nullptr;
    uint8_t* streamMapped = nullptr;
    uint64_t streamCapacity = 0;
    uint64_t streamOffset = 0;
    
    // Immediate-mode state (Begin/Vertex/End for Device2/3 legacy path)
    uint32_t im_primitiveType;          // D3DPRIMITIVETYPE
    uint32_t im_fvf;                    // FVF or derived from D3DVERTEXTYPE
    uint32_t im_flags;                  // D3DDP_* flags
    uint32_t im_vertexSize;             // bytes per vertex
    uint32_t im_vertexCount;            // vertices accumulated so far
    std::vector<uint8_t> im_vertexBuf;  // host-side accumulation buffer
    bool im_inBegin;                    // between Begin/End?
    
    VkDescriptorSetLayout descSetLayout;
    VkDescriptorPool descPool;
    // Overflow pools, chained when descPool runs out (every texture holds a
    // set plus one per sampler variant; Typing of the Dead keeps ~700 live).
    std::vector<VkDescriptorPool> extraDescPools;
    std::map<VkDescriptorSet, VkDescriptorPool> extraDescSetPool; // set -> its overflow pool
    VkDescriptorSet descSet;
    VkSampler sampler;
    VkSampler samplerVariants[kSamplerVariants] = {}; // lazily built, [0] unused
    std::map<uint32_t, VulkanTexture> textureCache;
    
    D3DDeviceState() : guestAddr(0), width(640), height(480),
                       inScene(false), clearColor(0xFF000000), lightCount(0),
                       pendingCleanup(),
                       offscreenImage(nullptr), offscreenMemory(nullptr),
                       offscreenImageView(nullptr),
                       depthImage(nullptr), depthMemory(nullptr), depthImageView(nullptr),
                       renderPass(nullptr),
                       framebuffer(nullptr), commandBuffer(nullptr),
                       graphicsPipeline(nullptr), pipelineLayout(nullptr),
                       descSetLayout(nullptr), descPool(nullptr), descSet(nullptr), sampler(nullptr) {
        std::memset(&localGuestState, 0, sizeof(localGuestState));
        for (auto& m : localGuestState.transforms) m = D3DMATRIX();
        localGuestState.gen = 1; // planesGen 0: no cached sphere planes yet
        for (auto& e : localGuestState.fvfCache) { e[0] = 0xFFFFFFFFu; e[1] = 0; } // no FVF recordable yet
        std::memcpy(&replayState, &localGuestState, sizeof(D3DGuestState));
        gs = &localGuestState;
        renderstate = replayState.renderstate;
        textureStageState = replayState.textureStageState;
        transforms = replayState.transforms;
        material = &replayState.material;
        lightEnable = replayState.lightEnable;
        textures = replayState.textures;
        for (uint32_t i = 0; i < 8; i++) lightEnable[i] = 0;
        for (uint32_t i = 0; i < D3DRENDERSTATE_MAX; i++) renderstate[i] = 0;
        for (uint32_t i = 0; i < 8; i++) textures[i] = 0;
        for (uint32_t s = 0; s < 8; s++) for (uint32_t t = 0; t < D3DTSS_MAX; t++) textureStageState[s][t] = 0;
        // IDirect3DDevice7 creation defaults.
        renderstate[D3DRENDERSTATE_ZENABLE] = 1;
        renderstate[D3DRENDERSTATE_ZWRITEENABLE] = 1;
        renderstate[D3DRENDERSTATE_SRCBLEND] = 2;         // D3DBLEND_ONE
        renderstate[D3DRENDERSTATE_DESTBLEND] = 1;        // D3DBLEND_ZERO
        renderstate[D3DRENDERSTATE_TEXTUREMAPBLEND] = 4;  // D3DTBLEND_MODULATE
        renderstate[D3DRENDERSTATE_CULLMODE] = 3;         // D3DCULL_CCW
        renderstate[D3DRENDERSTATE_ZFUNC] = 4;            // D3DCMP_LESSEQUAL
        renderstate[D3DRENDERSTATE_ALPHAFUNC] = 8;        // D3DCMP_ALWAYS
        renderstate[D3DRENDERSTATE_LIGHTING] = 1;
        renderstate[D3DRENDERSTATE_COLORVERTEX] = 1;
        renderstate[D3DRENDERSTATE_DIFFUSEMATERIALSOURCE] = 1;  // D3DMCS_COLOR1
        renderstate[D3DRENDERSTATE_SPECULARMATERIALSOURCE] = 2; // D3DMCS_COLOR2
        renderstate[D3DRENDERSTATE_AMBIENTMATERIALSOURCE] = 2;  // D3DMCS_COLOR2
        renderstate[D3DRENDERSTATE_EMISSIVEMATERIALSOURCE] = 0; // D3DMCS_MATERIAL
        renderstate[D3DRENDERSTATE_FOGEND] = 0x3F800000;     // 1.0f
        renderstate[D3DRENDERSTATE_FOGDENSITY] = 0x3F800000; // 1.0f
        for (uint32_t s = 0; s < 8; s++) {
            textureStageState[s][D3DTSS_COLOROP] = s == 0 ? 4 : 1; // MODULATE on stage 0, DISABLE after
            textureStageState[s][D3DTSS_COLORARG1] = 2;            // D3DTA_TEXTURE
            textureStageState[s][D3DTSS_COLORARG2] = 1;            // D3DTA_CURRENT
            textureStageState[s][D3DTSS_ALPHAOP] = s == 0 ? 2 : 1; // SELECTARG1 on stage 0, DISABLE after
            textureStageState[s][D3DTSS_ALPHAARG1] = 2;
            textureStageState[s][D3DTSS_ALPHAARG2] = 1;
            textureStageState[s][D3DTSS_TEXCOORDINDEX] = s;
        }
        for (uint32_t i = 0; i < 6; i++) for (uint32_t j = 0; j < 4; j++) clipPlanes[i][j] = 0.0f;
        renderTargetAddr = 0;
        renderTargetIface = 0;
        renderTargetIfaceUnowned = false;
        parentD3DAddr = 0;
        deviceDevCaps = 0;
        for (uint32_t i = 0; i < 16; i++) deviceGuid[i] = 0;
        nextBlockHandle = 1;
        viewport.dwX = 0; viewport.dwY = 0;
        viewport.dwWidth = 640; viewport.dwHeight = 480;
        viewport.dvMinZ = 0.0f; viewport.dvMaxZ = 1.0f;
        im_primitiveType = 0; im_fvf = 0; im_flags = 0;
        im_vertexSize = 0; im_vertexCount = 0; im_inBegin = false;
        MirrorStateToGuest();
    }
    
    ~D3DDeviceState();
    D3DDeviceState(const D3DDeviceState&) = delete;            // pointers view this object
    D3DDeviceState& operator=(const D3DDeviceState&) = delete;

    // Move the API-visible state to `g` (guest memory), carrying it over.
    void BindGuestState(D3DGuestState* g) {
        if (gs && gs != g) std::memcpy(g, gs, sizeof(D3DGuestState));
        gs = g;
    }
    // The D3D state arrays, which gs and replayState both hold (up to the
    // stub-only fields that follow them).
    static constexpr size_t kStateBytes = offsetof(D3DGuestState, recordingStateBlock);
    // After a host-side setter changed replayState: gs shows the change too.
    void MirrorStateToGuest() { std::memcpy(gs, &replayState, kStateBytes); }
    // Ringless: the setter stubs wrote only gs, so replayState catches up here.
    void PullStateFromGuest() { std::memcpy(&replayState, gs, kStateBytes); }
};

// FVF helper: compute vertex stride from FVF flags
uint32_t GetVertexSize(uint32_t fvf);

// Helper: read D3D7 device addr stored at self+4 (defined in d3d_internal.cpp)
uint32_t GetD3D7DeviceAddr(void* self);

// Shared IDirect3DDevice{,2,3,7}::QueryInterface (defined in d3d_internal.cpp)
int DeviceQueryInterface(void* self, void* riid, void** ppvObj, int version);

// IDirect3D{,2,3}::QueryInterface (defined in ddraw_object.cpp)
int D3DQueryInterface(void* self, void* riid, void** ppvObj);
// Device COM identity (d3d_internal.cpp): createdVersion 1 (DX3, from a
// surface's QueryInterface; `surface` is it), 2, 3 or 7.
void RegisterDeviceIdentity(uint32_t d3d7Device, int createdVersion, uint32_t surface);
// The interface version a device was created as (1 = a surface's DX3 device, 2, 3, 7).
int DeviceCreatedVersion(uint32_t d3d7Device);
uint32_t DeviceAddRef(void* self, int version);
uint32_t DeviceRelease(void* self, int version);

class D3DInternal {
public:
    static void Initialize(Guest* engine);
    
    // Direct3D Methods
    static int EnumDevices(uint32_t callbackAddr, uint32_t contextAddr);
    // IDirect3D/2/3 (d3dVersion 1-3) device enumeration and search (d3d_v1.cpp):
    // each version has its own device list and D3DDEVICEDESC size (172/204/252).
    static int FindDevice(uint32_t searchAddr, uint32_t resultAddr, int d3dVersion);
    static int LegacyEnumDevices(int d3dVersion, uint32_t callbackAddr, uint32_t contextAddr);
    static void WriteDeviceDesc7Caps(uint32_t capsAddr, bool forceMask, const uint8_t* deviceGuid, uint32_t devCaps);
    // IDirect3DDevice(1-3)::GetCaps: legacy 252-byte HAL/HEL D3DDEVICEDESC (defined in d3d_v1.cpp)
    // IDirect3DDevice(1-3)::GetCaps. Both descs must be given, each with a DX3/5/6
    // D3DDEVICEDESC size (172, 204, 252); otherwise DDERR_INVALIDPARAMS, nothing written.
    static int WriteLegacyDeviceCaps(uint32_t halDescAddr, uint32_t helDescAddr);
    
    // Direct3DDevice Methods
    // d3dVersion: the interface creating it (1 = a surface's DX3 device made by
    // QueryInterface, 2, 3, 7); the render target rules and references differ.
    static int CreateDevice(uint32_t iidAddr, uint32_t surfaceAddr, uint32_t& deviceAddr, uint32_t parentD3DAddr = 0,
                            int d3dVersion = 7);
    static int CreateVertexBuffer(uint32_t descAddr, uint32_t& outVertexBufferAddr);
    
    // Device state management
    static D3DDeviceState* GetDeviceState(uint32_t deviceAddr);
    // Command ring (see D3DGuestState): replays every device's pending records.
    // Registered with AddApiTrapHook, so it runs before each trapped API call.
    static void FlushAllRings();
    // Guest dword the ring stubs set after appending (0 = nothing pending).
    static uint32_t RingPendingFlagAddr();
    static void RegisterDevice(uint32_t deviceAddr, D3DDeviceState* state);
    static bool HasActiveDevice();
    
    // Rendering methods
    static int BeginScene(uint32_t deviceAddr);
    static int EndScene(uint32_t deviceAddr);
    // clip: x, y, width, height to clip to instead of the device's viewport
    // (a legacy viewport object's own Clear/Clear2).
    static int Clear(uint32_t deviceAddr, uint32_t count, uint32_t rectsAddr, uint32_t flags, uint32_t color, float z, uint32_t stencil,
                     const uint32_t* clip = nullptr);
    // DDBLT_DEPTHFILL on a z-buffer surface (guest memory already filled); rect is exclusive.
    static void OnDepthFill(uint32_t zSurfAddr, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t fillDepth);
    static void OnDepthWrite(uint32_t zSurfAddr, int32_t y1, int32_t y2);
    // DirectDraw is about to read or write a surface (Blt, BltFast, Lock, GetDC). If it is
    // a device's render target mid-scene, the draws recorded so far land in guest memory first.
    static void OnRenderTargetAccess(uint32_t surfAddr);
    // OnRenderTargetAccess(surfAddr) would now block on a scene the GPU is still running.
    // Callers that can re-issue their trap park the guest thread instead, so the other
    // guest threads (audio) keep the shared vCPU while the GPU finishes.
    static bool WouldWaitForScene(uint32_t surfAddr);
    // DirectDraw is about to overwrite all of z-buffer zSurfAddr from the CPU: the depth
    // the GPU rendered there is dead, so drop it instead of reading it back. Returns
    // false (caller uses OnRenderTargetAccess) while a device's scene is still open.
    static bool DiscardGpuDepth(uint32_t zSurfAddr);
    // Blt into a render target on the GPU. IsGpuBltTarget: the
    // surface is a device's render target whose newest pixels are on the GPU, outside a
    // scene, so a Blt into it can be recorded there instead of reading the frame back
    // (Blt then defers OnRenderTargetAccess until it knows). TryGpuBlt records a 1:1 copy
    // of a 16-bit surface, optionally source colour-keyed (raw key values), one quad per
    // dest rect {x, y, w, h}; (srcX, srcY) is the source pixel at (dstX, dstY). False:
    // nothing recorded, use the CPU path (after OnRenderTargetAccess).
    static bool IsGpuBltTarget(uint32_t surfAddr);
    static void NoteGpuBltSkipped(const char* reason, uint32_t surfAddr); // FL_PERF diagnostics
    static bool TryGpuBlt(uint32_t destAddr, uint32_t srcAddr, int32_t srcX, int32_t srcY, int32_t dstX, int32_t dstY,
                          const std::vector<std::array<int32_t, 4>>& rects, bool useKey, uint32_t keyLow, uint32_t keyHigh);
    // Copies rendering still only on the GPU (deferred by EndScene) for every
    // device outside a scene whose target is surfAddr. True if anything was copied.
    static bool ResolvePendingWriteback(uint32_t surfAddr);
    // Flip (game thread): when a device renders to the back buffer and the frame is only
    // on the GPU, copies its colour image to a GPU front copy (no readback, no guest-memory
    // copy) for the main-thread present. False: the caller flips through guest memory.
    static bool TryDirectFlip(uint32_t backBufferAddr, uint32_t primaryAddr);
    // The primary's guest memory was overwritten by the CPU path: the GPU front copy is moot.
    static void InvalidateFront(uint32_t primaryAddr);
    // Main thread: presents the GPU front copy if it is what primaryAddr shows. False: the
    // caller presents the primary's guest memory.
    static bool PresentGpuFront(uint32_t primaryAddr, bool isUpdate);
    static bool HasGpuFront(uint32_t primaryAddr);
    // Brings the primary's guest memory up to date from the GPU front copy and drops the
    // copy, for a present that has to compose on the CPU (cursor, viewport scaling).
    static void MaterializeGpuFront(uint32_t primaryAddr);
    // Runs any deferred out-of-scene Clear on a device whose render target (or its
    // z-buffer) is surfAddr, so guest memory holds it before DirectDraw uses it.
    static void FlushPendingClears(uint32_t surfAddr);
    // Overlay "Texture Filter: Nearest": sample textures point-filtered on
    // pre-transformed (XYZRHW, i.e. 2D screen-space) draws. 3D draws keep the game's filter.
    static void SetNearestFilter2D(bool on);
    static void SetAnisotropy(int level); // 0 = off, 2/4/8/16 = forced AF level for 3D linear textures
    static int DrawPrimitive(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t verticesAddr, uint32_t vertexCount, uint32_t flags);
    static int DrawIndexedPrimitive(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t verticesAddr, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags);
    static int DrawPrimitiveStrided(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t stridedAddr, uint32_t vertexCount, uint32_t flags);
    static int DrawIndexedPrimitiveStrided(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t stridedAddr, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags);
    static int DrawPrimitiveVB(uint32_t deviceAddr, uint32_t primitiveType, uint32_t vbAddr, uint32_t startVertex, uint32_t vertexCount, uint32_t flags);
    static int DrawIndexedPrimitiveVB(uint32_t deviceAddr, uint32_t primitiveType, uint32_t vbAddr, uint32_t startVertex, uint32_t vertexCount, uint32_t indicesAddr, uint32_t indexCount, uint32_t flags);

    // Render target + texture methods
    static int SetRenderTarget(uint32_t deviceAddr, uint32_t surfAddr, uint32_t flags, int deviceVersion = 7);
    // IDirect3DVertexBuffer7::ProcessVertices for D3DFVF_XYZ sources: screen
    // position and RHW per vertex, and with `light` (D3DVOP_LIGHT) the lit diffuse
    // and specular as D3DCOLORs (`lit` says whether they were computed). Runs on
    // the GPU (d3d7_process.comp) and falls back to the CPU; false when the
    // source format isn't handled here.
    struct ProcessedVertex { float x, y, z, rhw; uint32_t diffuse, specular; };
    static bool ProcessVertices(uint32_t deviceAddr, uint32_t srcFVF, const uint8_t* src, uint32_t srcStride,
                                uint32_t count, bool light, std::vector<ProcessedVertex>& out, bool& lit);
    static int GetRenderTarget(uint32_t deviceAddr, uint32_t surfPtrAddr);
    static int EnumTextureFormats(uint32_t deviceAddr, uint32_t callbackAddr, uint32_t contextAddr, bool surfaceDesc = false);
    static int SetTexture(uint32_t deviceAddr, uint32_t stage, uint32_t surfAddr);
    static int GetTexture(uint32_t deviceAddr, uint32_t stage, uint32_t surfPtrAddr);
    static int SetTextureStageState(uint32_t deviceAddr, uint32_t stage, uint32_t stateType, uint32_t value);
    static int GetTextureStageState(uint32_t deviceAddr, uint32_t stage, uint32_t stateType, uint32_t valuePtr);

    // Immediate-mode Begin/End legacy path (Device2/3)
    static int BeginImmediate(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t flags);
    static int BeginIndexedImmediate(uint32_t deviceAddr, uint32_t primitiveType, uint32_t fvf, uint32_t vertexCount, uint32_t flags);
    static int VertexImmediate(uint32_t deviceAddr, uint32_t vertexAddr);
    static int IndexImmediate(uint32_t deviceAddr, uint16_t index);
    static int EndImmediate(uint32_t deviceAddr, uint32_t flags);

    // State tracking methods
    static int SetTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr);
    static int GetTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr);
    static int MultiplyTransform(uint32_t deviceAddr, uint32_t stateType, uint32_t matrixAddr);
    static int SetViewport(uint32_t deviceAddr, uint32_t viewportAddr);
    // DX5/6 viewport (IDirect3DViewport::SetViewport/SetViewport2) data for the device.
    // kind: 1 = D3DVIEWPORT, 2 = D3DVIEWPORT2; data points at the host copy of the struct.
    static void SetLegacyViewport(uint32_t deviceAddr, uint32_t viewportObj, int kind, const uint8_t* data, size_t size, bool makeCurrent);
    static int GetViewport(uint32_t deviceAddr, uint32_t viewportAddr);
    static int SetMaterial(uint32_t deviceAddr, uint32_t materialAddr);
    static int GetMaterial(uint32_t deviceAddr, uint32_t materialAddr);
    static int SetLight(uint32_t deviceAddr, uint32_t lightIndex, uint32_t lightAddr);
    static int GetLight(uint32_t deviceAddr, uint32_t lightIndex, uint32_t lightAddr);
    static int LightEnable(uint32_t deviceAddr, uint32_t lightIndex, uint32_t enable);
    static int GetLightEnable(uint32_t deviceAddr, uint32_t lightIndex, uint32_t enableAddr);
    static int SetRenderState(uint32_t deviceAddr, uint32_t state, uint32_t value);
    static int GetRenderState(uint32_t deviceAddr, uint32_t state, uint32_t valueAddr);
    static int GetDirect3D(uint32_t deviceAddr, uint32_t d3dPtrAddr, int d3dVersion = 0);
    static int SetClipPlane(uint32_t deviceAddr, uint32_t idx, uint32_t planeAddr);
    static int GetClipPlane(uint32_t deviceAddr, uint32_t idx, uint32_t planeAddr);
    static int SetLegacyMaterial(uint32_t deviceAddr, uint32_t materialHandle);
    static int GetLegacyMaterial(uint32_t deviceAddr, uint32_t valueAddr);
    static int SetClipStatus(uint32_t deviceAddr, uint32_t clipStatusAddr);
    static int GetClipStatus(uint32_t deviceAddr, uint32_t clipStatusAddr);
    static int BeginStateBlock(uint32_t deviceAddr);
    static int EndStateBlock(uint32_t deviceAddr, uint32_t handlePtr);
    static int CreateStateBlock(uint32_t deviceAddr, uint32_t type, uint32_t handlePtr);
    static int ApplyStateBlock(uint32_t deviceAddr, uint32_t handle);
    static int CaptureStateBlock(uint32_t deviceAddr, uint32_t handle);
    static int DeleteStateBlock(uint32_t deviceAddr, uint32_t handle);
    
private:
    static Guest* s_engine;
    static std::map<uint32_t, D3DDeviceState*> s_devices;
};

} // namespace DDraw
