#include "vulkan_renderer.h"

// POINTER_64 matches the other windows.h consumers in this tree (the
// vendored DirectX SDK basetsd.h shadows the Windows SDK one).
#define POINTER_64 __ptr64

#include <windows.h>

#include "shader_spirv.h"

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <vector>

#define VK_USE_PLATFORM_WIN32_KHR
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <volk.h>
#include "frame_profile.h"

namespace cxbx
{
namespace d3d8
{
namespace vulkan
{

namespace
{
// Host D3DPRIMITIVETYPE values the P2 path understands.
constexpr unsigned int kPointList = 1;
constexpr unsigned int kLineList = 2;
constexpr unsigned int kLineStrip = 3;
constexpr unsigned int kTriangleList = 4;
constexpr unsigned int kTriangleStrip = 5;
constexpr unsigned int kTriangleFan = 6;
constexpr unsigned int kNoDiffuse = 0xFFFFFFFFu;
constexpr unsigned int kNoSpecular = 0xFFFFFFFFu;
constexpr unsigned int kNoSprite = 0xFFFFFFFFu;
constexpr unsigned int kNoFog = 0xFFFFFFFFu;
constexpr unsigned int kNoTexCoord = 0xFFFFFFFFu;
constexpr unsigned int kVertexStagingInitial = 256 * 1024;
// uint16 indices: 512k indices per frame before the draw drops loudly.
constexpr unsigned int kIndexStagingInitial = 256 * 1024;
// Keep small 2D working sets resident without multiplying the space
// reserved for large, cube or volume images. Evicting a live image drains
// the command buffer. The extra slots hold at most 128 MiB of texels.
constexpr unsigned int kGeneralTextureSlots = 48;
constexpr unsigned int kSmallTextureBytes = 64 * 1024;
constexpr unsigned int kMediumTextureBytes = 256 * 1024;
constexpr unsigned int kMediumTextureEnd = kGeneralTextureSlots + 256;
constexpr unsigned int kMaxTextures = kMediumTextureEnd + 1024;
constexpr unsigned int kMaxDescriptorSets = 1536;
constexpr unsigned int kCombinerSlotSize = 512;
constexpr unsigned int kCombinerSlotCount = kMaxDescriptorSets;
// Native NV2A titles can render at twice the scanout size on both axes.
constexpr VkDeviceSize kReadbackSamples = 2 * 2;
using PipelineKey = std::array<unsigned int, 15>;

// d3d8 texture-stage defaults (stage 0 MODULATEs, later stages disabled).
constexpr unsigned int kDefaultColorOp = 4;    // D3DTOP_MODULATE
constexpr unsigned int kDefaultColorOpOff = 1; // D3DTOP_DISABLE
constexpr unsigned int kDefaultArg1 = 2;       // D3DTA_TEXTURE
constexpr unsigned int kDefaultArg2 = 1;       // D3DTA_CURRENT

struct TextureOperation
{
    unsigned int op = kDefaultColorOpOff;
    unsigned int arg1 = kDefaultArg1;
    unsigned int arg2 = kDefaultArg2;
    unsigned int arg0 = kDefaultArg2; // CURRENT

    std::uint32_t Packed() const
    {
        return (op & 255u) | ((arg1 & 255u) << 8u) |
               ((arg2 & 255u) << 16u) | ((arg0 & 255u) << 24u);
    }
};

struct RendererTexture
{
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    unsigned int width = 0;
    unsigned int height = 0;
    unsigned int hostFormat = 0;
    // 1 for plain 2D entries; 6 with cube=true for cube-map entries (view
    // type CUBE, faces uploaded face-major); depth>1 with volume=true for
    // 3D entries (view type 3D, slices uploaded slice-major).
    unsigned int layers = 1;
    unsigned int depth = 1;
    bool cube = false;
    bool volume = false;
    bool linearLayout = false;
    unsigned int paletteKey = 0;
    void* key = nullptr;
    unsigned long long lastUse = 0;
    bool uploaded = false;
    unsigned lastUploadFrame = ~0u;
    std::vector<std::uint8_t> source;
};

struct StencilState
{
    bool enabled = false;
    VkStencilOpState face = { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
                              VK_COMPARE_OP_ALWAYS, 0xFF, 0xFF, 0 };
};

constexpr VkImageAspectFlags kDepthStencil = VkImageAspectFlags{ VK_IMAGE_ASPECT_DEPTH_BIT } |
                                             VkImageAspectFlags{ VK_IMAGE_ASPECT_STENCIL_BIT };

struct RendererState
{
    bool valid = false;
    bool frameOpen = false;
    bool renderingActive = false;
    bool unsupportedLogged = false;
    bool textureFormatLogged = false;
    // P7 tooling parity: VK_EXT_debug_utils labels/object names, mirroring
    // the CXBX_D3D_PERF_MARKERS events.
    bool debugUtils = false;
    unsigned int frameIndex = 0;
    unsigned int frameDrawIndex = 0;
    unsigned int width = 640;
    unsigned int height = 480;
    float viewport[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
    float pendingClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    bool hasPendingClear = false;
    float pendingClearZ = 1.0f;
    unsigned int pendingClearStencil = 0;
    bool hasPendingClearZ = false;
    bool hasPendingClearStencil = false;
    VkFormat depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
    // d3d8 depth-test state (ZEnable / ZWriteEnable / ZFUNC); the compare
    // value is the host D3DCMPFUNC enumeration.
    StencilState stencil;
    bool depthEnable = false;
    bool depthWrite = true;
    unsigned int depthFunc = 4; // D3DCMP_LESSEQUAL
    bool blendEnable = false;
    unsigned int sourceBlend = 2;      // ONE
    unsigned int destinationBlend = 1; // ZERO
    unsigned int blendOp = 1;          // ADD
    // D3DRS_BLENDCOLOR as RGBA in 0..1: the constant blend factors.
    float blendColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    unsigned int colorWriteMask = 15;
    bool largePoints = false;
    unsigned int cullMode = 1; // NONE until guest state is supplied
    bool alphaTest = false;
    unsigned int alphaRef = 0;
    unsigned int alphaFunc = 8; // ALWAYS
    // True when recorded-but-not-yet-synchronized GPU work has written a
    // target this command buffer (finished rendering instance or direct
    // clear); the next rendering instance must emit a memory barrier so a
    // target sampled as a texture sees the writes.
    bool gpuWroteTarget = false;

    // Texture-stage state (d3d8 values), stage order 0..3.
    // Until the guest sets ALPHAOP, modulate stage zero to retain diffuse
    // alpha on untextured draws that sample the white dummy texture.
    TextureOperation stageColor[4] = { { kDefaultColorOp } };
    TextureOperation stageAlpha[4] = { { kDefaultColorOp } };
    std::uint32_t textureFactor = 0xFFFFFFFFu;
    bool specularEnabled = false;
    std::uint32_t stageAddressU[4] = {}; // d3d8 D3DTADDRESS_WRAP = 1
    std::uint32_t stageAddressV[4] = {};
    std::uint32_t stageBorderColor[4] = {};
    std::uint32_t stageMagFilter[4] = {}; // d3d8 D3DTEXF_POINT = 1, LINEAR = 2
    std::uint32_t stageMinFilter[4] = {};
    RendererTexture* stageTexture[4] = {};

    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    unsigned int queueFamily = 0;
    unsigned int memoryTypes = 0;

    VkImage target = VK_NULL_HANDLE;
    VkDeviceMemory targetMemory = VK_NULL_HANDLE;
    VkImageView targetView = VK_NULL_HANDLE;

    // P5 render-target registry: the main target (index 0, the present
    // source) plus render-to-texture targets keyed by host surface pointer.
    struct RTEntry
    {
        void* key = nullptr;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        // Rendering uses both aspects. Shadow samplers need a depth-only view.
        VkImage depthImage = VK_NULL_HANDLE;
        VkDeviceMemory depthMemory = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        VkImageView sampledDepth = VK_NULL_HANDLE;
        // Guest depth texture or plain surface whose contents live here.
        // The key stays with the allocation across colour-only passes.
        void* depthKey = nullptr;
        // Stable identity of the owning texture when the colour target is a
        // texture level (the GUEST texture pointer, resolved the same way);
        // stage-override binds (render-to-texture sampling) look the entry
        // up by this key. Null for plain surfaces (nothing ever binds them
        // as textures).
        void* textureKey = nullptr;
        unsigned int width = 0;
        unsigned int height = 0;
    };
    RTEntry rtTargets[16] = {};
    unsigned int rtTargetCount = 0;
    int rtCurrent = -1; // -1 = main target; else rtTargets index
    // Depth attachment for the main target (present source).
    VkImage mainDepthImage = VK_NULL_HANDLE;
    VkDeviceMemory mainDepthMemory = VK_NULL_HANDLE;
    VkImageView mainDepthView = VK_NULL_HANDLE;
    VkImageView mainSampledDepth = VK_NULL_HANDLE;
    void* mainDepthKey = nullptr;
    VkImageView stageOverrideView[4] = {};
    // The render-target registry key behind each stage override view (state
    // blocks re-resolve the binding at apply time).
    void* stageOverrideKey[4] = {};
    // Shadow-map sampling: stage i samples the depth image registered under
    // this view instead of a color texture, comparing the depth texel with
    // the texcoord's r (D3DRS_SHADOWFUNC in shadowFunc). Cleared by every
    // ordinary RendererSetTexture / RT-override bind.
    VkImageView stageDepthView[4] = {};
    void* stageDepthKey[4] = {};
    ShadowSampling stageShadow[4] = {};
    unsigned int shadowFunc = 4; // d3d8 D3DCMP_LESSEQUAL

    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkFence batchComplete = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;

    VkBuffer vertexStaging = VK_NULL_HANDLE;
    VkDeviceMemory vertexStagingMemory = VK_NULL_HANDLE;
    void* vertexMapped = nullptr;
    VkDeviceSize vertexStagingSize = 0;
    VkDeviceSize vertexCursor = 0;
    // Index staging for the indexed-draw path (uint16 indices, caller-pulled
    // per draw); the cursor resets with each frame like the vertex ring.
    VkBuffer indexStaging = VK_NULL_HANDLE;
    VkDeviceMemory indexStagingMemory = VK_NULL_HANDLE;
    void* indexMapped = nullptr;
    VkDeviceSize indexStagingSize = 0;
    VkDeviceSize indexCursor = 0;

    VkBuffer readbackStaging = VK_NULL_HANDLE;
    VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
    void* readbackMapped = nullptr;
    // The single mapped staging buffer retains the last completed color
    // copy until another batch, CPU upload, or target release.
    VkImage readbackImage = VK_NULL_HANDLE;
    unsigned readbackWidth = 0;
    unsigned readbackHeight = 0;

    VkShaderModule vertexShader = VK_NULL_HANDLE;
    VkShaderModule fragmentShader = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    std::map<PipelineKey, VkPipeline> pipelines;

    // Texture mirror (P3): guest textures pulled at bind time.
    RendererTexture textures[kMaxTextures] = {};
    RendererTexture* pendingTexture = nullptr;
    std::vector<std::uint8_t> pendingPixels;
    // Video uploads must not evict guest textures or change stage bindings.
    RendererTexture overlayTexture;
    unsigned long long textureUseCounter = 0;
    VkBuffer textureStaging = VK_NULL_HANDLE;
    VkDeviceMemory textureStagingMemory = VK_NULL_HANDLE;
    void* textureMapped = nullptr;
    VkDeviceSize textureStagingSize = 0;
    bool triedLargerStaging = false;
    // Next free byte in the texture staging ring; resets with each frame
    // (uploads recorded in one frame each own a range until submit).
    VkDeviceSize textureCursor = 0;
    VkImageView dummyView = VK_NULL_HANDLE;
    VkImage dummyImage = VK_NULL_HANDLE;
    VkDeviceMemory dummyMemory = VK_NULL_HANDLE;
    // White 1x1 cube dummy for unbound cube stages (binding 2 elements must
    // carry a CUBE view or descriptor validation fails).
    VkImageView dummyCubeView = VK_NULL_HANDLE;
    VkImage dummyCubeImage = VK_NULL_HANDLE;
    VkDeviceMemory dummyCubeMemory = VK_NULL_HANDLE;
    // White 1x1x1 3D dummy for unbound volume stages (binding 3).
    VkImageView dummyVolumeView = VK_NULL_HANDLE;
    VkImage dummyVolumeImage = VK_NULL_HANDLE;
    VkDeviceMemory dummyVolumeMemory = VK_NULL_HANDLE;
    // Bit i set: stage i samples its cube view (binding 2) with the
    // direction texCoord[i].xyz instead of the 2D path.
    unsigned int stageCubeMask = 0;
    // Bit i set: stage i samples its volume view (binding 3) with the
    // texcoord's xyz.
    unsigned int stageVolumeMask = 0;
    std::map<unsigned long long, VkSampler> samplers;
    VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    unsigned int descriptorSetCount = 0;

    // P4 register-combiner config, mirrored into a persistent UBO. The
    // layout matches the CombinConfig block in shader_spirv.h (std140):
    // 104 def/runtime words plus the bump-environment tail filling the
    // 512-byte slot exactly (meta3 + per-stage matrices/luminance).
    VkBuffer combinerBuffer = VK_NULL_HANDLE;
    VkDeviceMemory combinerMemory = VK_NULL_HANDLE;
    void* combinerMapped = nullptr;
    unsigned int combinerWriteSlot = 0;  // next free ring slot
    unsigned int combinerActiveSlot = 0; // slot bound by the next draw
    bool combinerDirty = true;
    std::uint32_t pixelShaderDefs[64][60] = {}; // handle-table slot storage
    bool useCombiner = false;
    std::uint32_t lastConfig[128] = {};
};

RendererState g_R;

using RTEntry = RendererState::RTEntry;

// P6 state blocks: a snapshot of the guest-visible renderer state (the
// subset the HLE forwards through the seam). Texture-stage bindings store
// cache keys, not entry pointers, so an apply never resurrects an evicted
// upload; an evicted binding rebinds white until the next real SetTexture.
struct RendererStateSnapshot
{
    float viewport[4] = {};
    StencilState stencil;
    bool depthEnable = false;
    bool depthWrite = true;
    unsigned int depthFunc = 4; // D3DCMP_LESSEQUAL
    bool blendEnable = false;
    unsigned int sourceBlend = 2;      // ONE
    unsigned int destinationBlend = 1; // ZERO
    unsigned int blendOp = 1;          // ADD
    // D3DRS_BLENDCOLOR as RGBA in 0..1: the constant blend factors.
    float blendColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    unsigned int colorWriteMask = 15;
    unsigned int cullMode = 1; // NONE
    bool alphaTest = false;
    unsigned int alphaRef = 0;
    unsigned int alphaFunc = 8; // ALWAYS
    TextureOperation stageColor[4] = {};
    TextureOperation stageAlpha[4] = {};
    std::uint32_t textureFactor = 0xFFFFFFFFu;
    bool specularEnabled = false;
    unsigned int stageAddressU[4] = {};
    unsigned int stageAddressV[4] = {};
    unsigned int stageBorderColor[4] = {};
    unsigned int stageMagFilter[4] = {};
    unsigned int stageMinFilter[4] = {};
    void* stageTextureKey[4] = {};
    unsigned int stagePaletteKey[4] = {};
    void* stageRenderTargetKey[4] = {};
    void* stageDepthKey[4] = {};
    ShadowSampling stageShadow[4] = {};
    unsigned int shadowFunc = 4;
    bool useCombiner = false;
    std::uint32_t lastConfig[128] = {};
};

constexpr unsigned int kMaxStateBlocks = 16;
struct RendererStateBlock
{
    unsigned int token = 0;
    bool used = false;
    unsigned long long lastUse = 0;
    RendererStateSnapshot snapshot;
};
RendererStateBlock g_StateBlocks[kMaxStateBlocks];
unsigned long long g_StateBlockUseCounter = 0;
bool g_StateBlockEvictLogged = false;

// The renderer is entered from the guest execution thread, the device proxy
// thread (initial present), and present/readback paths; all public entries
// serialize here because they share one command buffer.
struct RendererLockScope
{
    std::lock_guard<std::recursive_mutex> lock{ QueueMutex };
};

unsigned int FindMemoryType(unsigned int typeBits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props = {};
    vkGetPhysicalDeviceMemoryProperties(g_R.physicalDevice, &props);
    for(unsigned int i = 0; i < props.memoryTypeCount; ++i)
    {
        if((typeBits & (1u << i)) != 0 &&
           (props.memoryTypes[i].propertyFlags & flags) == flags)
        {
            return i;
        }
    }
    return UINT32_MAX;
}

bool AllocateDeviceMemory(VkDeviceMemory* memory, VkDeviceSize size,
                          unsigned int typeBits,
                          VkMemoryPropertyFlags flags)
{
    VkMemoryAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    info.allocationSize = size;
    info.memoryTypeIndex = FindMemoryType(typeBits, flags);
    if(info.memoryTypeIndex == UINT32_MAX)
    {
        return false;
    }
    return vkAllocateMemory(g_R.device, &info, nullptr, memory) == VK_SUCCESS;
}

VkBlendFactor BlendFactor(unsigned int value)
{
    switch(value)
    {
        case 1: return VK_BLEND_FACTOR_ZERO;
        case 2: return VK_BLEND_FACTOR_ONE;
        case 3: return VK_BLEND_FACTOR_SRC_COLOR;
        case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 5: return VK_BLEND_FACTOR_SRC_ALPHA;
        case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case 7: return VK_BLEND_FACTOR_DST_ALPHA;
        case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case 9: return VK_BLEND_FACTOR_DST_COLOR;
        case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        // Xbox constant blend factors (EmuBlendConstant): the first two keep
        // the D3D9 numbers.
        case 14: return VK_BLEND_FACTOR_CONSTANT_COLOR;
        case 15: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        case 16: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
        case 17: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
        default: return VK_BLEND_FACTOR_ONE;
    }
}

bool CreatePipeline(const PipelineKey& key, VkPrimitiveTopology topology,
                    unsigned int stride, bool hasDiffuse,
                    unsigned int diffuseOffset, unsigned int texCoordOffset,
                    unsigned int texCoordSets, unsigned int fogOffset, unsigned int specularOffset, unsigned int spriteSizeOffset)
{
    VkVertexInputBindingDescription binding = {};
    binding.binding = 0;
    binding.stride = stride;
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributes[9] = {};
    attributes[0].location = 0;
    attributes[0].binding = 0;
    attributes[0].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attributes[0].offset = 0;
    attributes[1].location = 1;
    attributes[1].binding = 0;
    attributes[1].format = hasDiffuse ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8_UNORM;
    attributes[1].offset = hasDiffuse ? diffuseOffset : 0;
    unsigned int attributeCount = 2;
    // The vertex shader always reads the texcoord; draws without one bind
    // offset 0, whose values are only consumed when a stage enables a
    // TEXTURE argument (those draws always supply real texcoords). Four-set
    // layouts carry vec4 sets (projective q in w) at locations 2..5; the
    // single-vec3 mode (3, cube-map directions) carries xyz and a neutral
    // q of one; the single-vec4 mode (5, shadow-map u/v/r/q) keeps r in z
    // and q in w; the unused components of legacy single-vec2 layouts
    // default to (0,0,0,1), which divides by a neutral q of one.
    const bool fourSet = texCoordSets == 4;
    const bool oneVec4 = texCoordSets == 5;
    const VkFormat texcoordFormat =
        (fourSet || oneVec4) ? VK_FORMAT_R32G32B32A32_SFLOAT
        : texCoordSets == 3 ? VK_FORMAT_R32G32B32_SFLOAT
                            : VK_FORMAT_R32G32_SFLOAT;
    const unsigned int texcoordStride =
        (fourSet || oneVec4) ? 16u : texCoordSets == 3 ? 12u : 8u;
    const unsigned int texcoordCount = fourSet ? 4u : 1u;
    for(unsigned int set = 0; set < texcoordCount; ++set)
    {
        attributes[attributeCount].location = 2 + set;
        attributes[attributeCount].binding = 0;
        attributes[attributeCount].format = texcoordFormat;
        attributes[attributeCount].offset =
            (texCoordOffset != kNoTexCoord ? texCoordOffset : 0) +
            set * texcoordStride;
        ++attributeCount;
    }
    // Locations the shader declares must all exist in the vertex input
    // state (VUID 07904): the unused texcoord sets pad with one-byte R8
    // attributes at the stride's last offset. The format-fill rule gives
    // the shader's vec4 reads the (x, 0, 0, 1) shape it expects, and the
    // unused sets are never sampled.
    for(unsigned int set = texcoordCount; set < 4u; ++set)
    {
        attributes[attributeCount].location = 2 + set;
        attributes[attributeCount].binding = 0;
        attributes[attributeCount].format = VK_FORMAT_R8_UNORM;
        attributes[attributeCount].offset = stride - 1;
        ++attributeCount;
    }
    // The CPU vertex execution's o[FOG] output rides a trailing float
    // (EmuVshCpuVertex::fogValue); raw FVF draws have none and bind the
    // same one-byte pad -- the vertex shader substitutes a no-fog 1.0
    // through the attributeBits push constant.
    attributes[attributeCount].location = 6;
    attributes[attributeCount].binding = 0;
    if(fogOffset != kNoFog)
    {
        attributes[attributeCount].format = VK_FORMAT_R32_SFLOAT;
        attributes[attributeCount].offset = fogOffset;
    }
    else
    {
        attributes[attributeCount].format = VK_FORMAT_R8_UNORM;
        attributes[attributeCount].offset = 0;
    }
    ++attributeCount;

    attributes[attributeCount].location = 7;
    attributes[attributeCount].binding = 0;
    attributes[attributeCount].format =
        specularOffset != kNoSpecular ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8_UNORM;
    attributes[attributeCount].offset = specularOffset != kNoSpecular ? specularOffset : 0;
    ++attributeCount;

    attributes[attributeCount].location = 8;
    attributes[attributeCount].binding = 0;
    attributes[attributeCount].format = spriteSizeOffset != kNoSprite ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R8_UNORM;
    attributes[attributeCount].offset = spriteSizeOffset != kNoSprite ? spriteSizeOffset : 0;
    ++attributeCount;

    VkPipelineVertexInputStateCreateInfo vertexInput = {};
    vertexInput.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = attributeCount;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
    inputAssembly.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = topology;

    VkPipelineViewportStateCreateInfo viewportState = {};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster = {};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = g_R.cullMode == 1 ? VK_CULL_MODE_NONE :
                      g_R.cullMode == 4 ? VK_CULL_MODE_FRONT_AND_BACK : VK_CULL_MODE_BACK_BIT;
    // D3DCULL_CW rejects clockwise triangles in framebuffer coordinates.
    raster.frontFace = g_R.cullMode == 2 ? VK_FRONT_FACE_COUNTER_CLOCKWISE
                                         : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth state is fully dynamic (core 1.3); the static block only needs
    // to exist. Targets always carry a depth-stencil attachment so pipelines
    // declare it unconditionally.
    VkPipelineDepthStencilStateCreateInfo depthStencil = {};
    depthStencil.sType =
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState blendAttachment = {};
    blendAttachment.colorWriteMask = g_R.colorWriteMask & 15u;
    blendAttachment.blendEnable = g_R.blendEnable;
    unsigned int source = g_R.sourceBlend;
    unsigned int destination = g_R.destinationBlend;
    if(source == 12 || source == 13) // D3DBLEND_BOTHSRCALPHA / BOTHINVSRCALPHA
    {
        destination = source == 12 ? 6 : 5;
        source = source == 12 ? 5 : 6;
    }
    blendAttachment.srcColorBlendFactor = BlendFactor(source);
    blendAttachment.dstColorBlendFactor = BlendFactor(destination);
    blendAttachment.srcAlphaBlendFactor = BlendFactor(source);
    blendAttachment.dstAlphaBlendFactor = BlendFactor(destination);
    const VkBlendOp operation = g_R.blendOp >= 1 && g_R.blendOp <= 5
                                    ? static_cast<VkBlendOp>(g_R.blendOp - 1)
                                    : VK_BLEND_OP_ADD;
    blendAttachment.colorBlendOp = operation;
    blendAttachment.alphaBlendOp = operation;
    VkPipelineColorBlendStateCreateInfo blend = {};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = g_R.vertexShader;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = g_R.fragmentShader;
    stages[1].pName = "main";
    const VkSpecializationMapEntry entry{0, 0, sizeof(key.back())};
    const VkSpecializationInfo specialization{1, &entry, sizeof(key.back()), &key.back()};
    stages[1].pSpecializationInfo = &specialization;

    VkDynamicState dynamicStates[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
        VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
        VK_DYNAMIC_STATE_STENCIL_OP,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
        VK_DYNAMIC_STATE_STENCIL_REFERENCE,
        // The constant blend factors read D3DRS_BLENDCOLOR per draw.
        VK_DYNAMIC_STATE_BLEND_CONSTANTS,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<unsigned int>(std::size(dynamicStates));
    dynamic.pDynamicStates = dynamicStates;

    // Dynamic rendering needs the attachment formats the pipeline was built
    // for (no render pass object carries them).
    const VkFormat renderingFormats[2] = { VK_FORMAT_B8G8R8A8_UNORM,
                                           g_R.depthFormat };
    VkPipelineRenderingCreateInfo renderingInfo = {};
    renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachmentFormats = &renderingFormats[0];
    renderingInfo.depthAttachmentFormat = renderingFormats[1];
    renderingInfo.stencilAttachmentFormat = g_R.depthFormat;

    VkGraphicsPipelineCreateInfo pipelineInfo = {};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext = &renderingInfo;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &raster;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &blend;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = g_R.pipelineLayout;
    pipelineInfo.renderPass = VK_NULL_HANDLE; // dynamic rendering

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult created = vkCreateGraphicsPipelines(
        g_R.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
    if(created != VK_SUCCESS)
    {
        printf("VULKAN| pipeline creation failed (topology=%u stride=%u "
               "result=%d)\n",
               static_cast<unsigned>(topology), stride,
               static_cast<int>(created));
        return false;
    }
    g_R.pipelines[key] = pipeline;
    return true;
}

// Match complete register programs, independent of title, textures and
// constants. Keep the number of pipelines bounded by sharing variants.
// The values correspond to constant_id 0 in combiner.frag.
enum CombinerProgram : unsigned int
{
    General = 0,
    Simple = 1,
    Lit = 2,
    LitDetail = 3,
    Modulate2x = 4,
};

// Recognize diffuse modulation with optional detail and specular-alpha
// weighting. Match the entire instruction sequence, including both output
// routes, so a change to any live register falls back to the interpreter.
bool IsModulate2xProgram()
{
    const auto& c = g_R.lastConfig;
    const unsigned stages = c[96] & 15;
    const bool textureAlpha = c[98] == 0x1C80;
    if((c[97] != 0x200C0300 && c[97] != 0x130C0300) ||
       (!textureAlpha && c[98] != 0x1180) || stages < 2 || stages > 7 ||
       (stages & 1u) != textureAlpha)
    {
        return false;
    }
    const auto binds = c[104];
    if((stages < 4 && binds != 1) || (stages >= 4 && stages < 6 && binds != 0x8001) ||
       (stages >= 6 && binds != 0x8401))
    {
        return false;
    }
    for(unsigned i : { 0u, 2u, 3u })
    {
        if(((binds >> (5 * i)) & 31u) != 0 &&
           (((g_R.stageCubeMask | g_R.stageVolumeMask) & (1u << i)) || g_R.stageDepthView[i]))
        {
            return false;
        }
    }
    unsigned word = 32;
    const auto match = [&](std::array<std::uint32_t, 4> op) {
        const auto* stage = c + word;
        word += 4;
        return std::equal(op.begin(), op.end(), stage);
    };
    if(!match({ 0xC4200000, 0xD4301010, 0xD0, 0xD0 }) ||
       (textureAlpha && !match({ 0, 0xD4D81010, 0, 0xC0 })))
    {
        return false;
    }
    if(stages >= 6 && (!match({ 0xCDA00000, 0xCDB01010, 0x90, 0x90 }) ||
                       !match({ 0xCDCAC92A, 0xDDDAD93A, 0xD00, 0xD00 })))
    {
        return false;
    }
    if(stages >= 4 && (!match({ 0xCBD52035, 0xDBD53035, 0xB00, 0xB00 }) ||
                       !match({ 0xCDCB0000, 0xDDDB1010, 0xD0, 0xD0 })))
    {
        return false;
    }
    return match({ 0xC8CD0000, textureAlpha ? 0xD1DC1010u : 0u, 0x100C0,
                   textureAlpha ? 0xC0u : 0u });
}

CombinerProgram ClassifyCombiner()
{
    const auto& c = g_R.lastConfig;
    if(g_R.useCombiner && IsModulate2xProgram())
    {
        return Modulate2x;
    }
    if(!g_R.useCombiner || c[98] != 0x1C80)
        return General;

    const unsigned int stages = c[96] & 15;
    const unsigned int special = g_R.stageCubeMask | g_R.stageVolumeMask;
    const bool plain = !(special & 1) && !g_R.stageDepthView[0];
    if(stages == 1 && (c[97] == 12 || c[97] == 14))
    {
        // Pass r0 through, optionally adding secondary RGB in the final sum.
        if(c[34] == 0xC00 && c[35] == 0xC00 &&
           ((c[32] == 0x04200000 && c[33] == 0x14200000) ||
            (plain && c[32] == 0x08200000 && c[33] == 0x14200000) ||
            (plain && c[32] == 0x04080000 && c[33] == 0x14180000)))
            return Simple;
        if(plain && c[32] == 0x08040000 && c[33] == 0x18140000 &&
           c[34] == 0x10C00 && c[35] == 0x10C00)
            return Simple;
    }
    // Signed (v0*t0 + v1*t0)*2, optional t0.a*t1 + r0, then explicit fog.
    if(stages == 2 && plain && c[97] == 0x130C0300 &&
       c[32] == 0xC4C8C5C8 && c[33] == 0xD4D81010 && c[34] == 0x10C00 && c[35] == 0xC0 &&
       c[37] == 0xDCD11010 && c[39] == 0xC0)
    {
        if(c[36] == 0 && c[38] == 0)
            return Lit;
        const unsigned int mode = (c[104] >> 5) & 31;
        if(c[36] == 0xD8C920CC && c[38] == 0xC00 && !(special & 2) &&
           !g_R.stageDepthView[1] && mode != 6 && mode != 7)
            return LitDetail;
    }
    return General;
}

VkPipeline PipelineFor(unsigned int primitiveType, unsigned int stride,
                       unsigned int diffuseOffset, unsigned int texCoordOffset,
                       unsigned int texCoordSets, unsigned int fogOffset, unsigned int specularOffset, unsigned int spriteSizeOffset)
{
    VkPrimitiveTopology topology;
    switch(primitiveType)
    {
        case kPointList:
            topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
            break;
        case kLineList:
            topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            break;
        case kLineStrip:
            topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
            break;
        case kTriangleStrip:
            topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
            break;
        case kTriangleFan:
            topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
            break;
        default:
            topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            break;
    }
    const PipelineKey key = { static_cast<unsigned int>(topology), stride,
                              diffuseOffset, texCoordOffset, g_R.blendEnable ? 1u : 0u,
                              g_R.sourceBlend, g_R.destinationBlend, g_R.blendOp,
                              g_R.colorWriteMask, g_R.cullMode, texCoordSets,
                              fogOffset, specularOffset, spriteSizeOffset,
                              spriteSizeOffset == kNoSprite ? ClassifyCombiner() : General };
    auto found = g_R.pipelines.find(key);
    if(found != g_R.pipelines.end())
    {
        return found->second;
    }
    return CreatePipeline(key, topology, stride, diffuseOffset != kNoDiffuse,
                          diffuseOffset, texCoordOffset, texCoordSets,
                          fogOffset, specularOffset, spriteSizeOffset)
               ? g_R.pipelines[key]
               : VK_NULL_HANDLE;
}

void CloseRendering()
{
    if(g_R.renderingActive)
    {
        vkCmdEndRendering(g_R.commandBuffer);
        g_R.renderingActive = false;
        g_R.gpuWroteTarget = true;
    }
}

// Memory dependency between GPU work recorded earlier in this command
// buffer (previous rendering instance or direct clear) and the following
// recording: targets rest in GENERAL, so writes must be made visible to
// shader reads (sampling) and to the next instance's attachment access.
void BarrierAfterTargetWrite()
{
    if(!g_R.gpuWroteTarget)
    {
        return;
    }
    g_R.gpuWroteTarget = false;
    VkMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT |
                            VK_ACCESS_TRANSFER_WRITE_BIT |
                            VK_ACCESS_SHADER_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // Outside-rendering clear commands execute in the TRANSFER stage under
    // legacy synchronization; fragment depth writes ride the fragment-tests
    // stages.
    vkCmdPipelineBarrier(
        g_R.commandBuffer,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        0, 1, &barrier, 0, nullptr, 0, nullptr);
}

// P7 tooling parity: the CXBX_D3D_PERF_MARKERS events (a frame event
// opened at Swap, a marker per draw) as VK_EXT_debug_utils command-buffer
// labels, so RenderDoc/apitrace captures of the backend are
// self-describing.
void BeginFrameLabel()
{
    if(!g_R.debugUtils || vkCmdBeginDebugUtilsLabelEXT == nullptr)
    {
        return;
    }
    char name[32];
    snprintf(name, sizeof(name), "Frame %u", ++g_R.frameIndex);
    VkDebugUtilsLabelEXT label = {};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = name;
    // The d3d8 frame-event color 0xFF4080FF (ARGB) as RGBA floats.
    label.color[0] = 0.25f;
    label.color[1] = 0.5f;
    label.color[2] = 1.0f;
    label.color[3] = 1.0f;
    vkCmdBeginDebugUtilsLabelEXT(g_R.commandBuffer, &label);
}

void EndFrameLabel()
{
    if(g_R.debugUtils && vkCmdEndDebugUtilsLabelEXT != nullptr)
    {
        vkCmdEndDebugUtilsLabelEXT(g_R.commandBuffer);
    }
}

void InsertDrawLabel()
{
    if(!g_R.debugUtils || vkCmdInsertDebugUtilsLabelEXT == nullptr)
    {
        return;
    }
    char name[32];
    snprintf(name, sizeof(name), "draw %u", ++g_R.frameDrawIndex);
    VkDebugUtilsLabelEXT label = {};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = name;
    // The d3d8 draw-marker color 0xFF00FF00 (ARGB) as RGBA floats.
    label.color[0] = 0.0f;
    label.color[1] = 1.0f;
    label.color[2] = 0.0f;
    label.color[3] = 1.0f;
    vkCmdInsertDebugUtilsLabelEXT(g_R.commandBuffer, &label);
}

// Names major Vulkan objects so external captures identify them. String
// arguments are literal call-site buffers; the extension copies them.
void NameDebugObject(VkObjectType type, std::uint64_t handle,
                     const char* name)
{
    if(!g_R.debugUtils || handle == 0 ||
       vkSetDebugUtilsObjectNameEXT == nullptr)
    {
        return;
    }
    VkDebugUtilsObjectNameInfoEXT info = {};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(g_R.device, &info);
}

bool OpenFrame()
{
    if(g_R.frameOpen)
    {
        return true;
    }
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g_R.commandBuffer, 0);
    g_R.gpuWroteTarget = false;
    if(vkBeginCommandBuffer(g_R.commandBuffer, &begin) != VK_SUCCESS)
    {
        printf("VULKAN| renderer command buffer begin failed\n");
        return false;
    }
    profile.BeginSubmission(g_R.commandBuffer);
    g_R.readbackImage = VK_NULL_HANDLE;
    g_R.frameOpen = true;
    g_R.vertexCursor = 0;
    g_R.indexCursor = 0;
    g_R.textureCursor = 0;
    g_R.frameDrawIndex = 0;
    BeginFrameLabel();
    return true;
}

// Materialize deferred clears before changing targets or ending the batch.
// The color and depth targets stay in GENERAL for attachment and transfer use.
void FlushPendingClears()
{
    if(!g_R.hasPendingClear && !g_R.hasPendingClearZ && !g_R.hasPendingClearStencil)
    {
        return;
    }
    CloseRendering();
    BarrierAfterTargetWrite();
    if(g_R.hasPendingClear)
    {
        VkClearColorValue value = {};
        memcpy(value.float32, g_R.pendingClear, sizeof(g_R.pendingClear));
        VkImageSubresourceRange range = {};
        range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1;
        range.layerCount = 1;
        const VkImage currentImage =
            g_R.rtCurrent >= 0 ? g_R.rtTargets[g_R.rtCurrent].image
                               : g_R.target;
        vkCmdClearColorImage(g_R.commandBuffer, currentImage,
                             VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
        g_R.hasPendingClear = false;
        g_R.gpuWroteTarget = true;
    }
    if(g_R.hasPendingClearZ || g_R.hasPendingClearStencil)
    {
        const VkImage depthImage = g_R.rtCurrent >= 0
                                       ? g_R.rtTargets[g_R.rtCurrent].depthImage
                                       : g_R.mainDepthImage;
        if(depthImage != VK_NULL_HANDLE)
        {
            VkClearDepthStencilValue depthValue = {};
            depthValue.depth = g_R.pendingClearZ;
            depthValue.stencil = g_R.pendingClearStencil;
            VkImageSubresourceRange depthRange = {};
            depthRange.aspectMask = (g_R.hasPendingClearZ ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) |
                                    (g_R.hasPendingClearStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
            depthRange.levelCount = 1;
            depthRange.layerCount = 1;
            vkCmdClearDepthStencilImage(
                g_R.commandBuffer, depthImage,
                VK_IMAGE_LAYOUT_GENERAL, &depthValue, 1,
                &depthRange);
            g_R.gpuWroteTarget = true;
        }
        g_R.hasPendingClearZ = false;
        g_R.hasPendingClearStencil = false;
    }
}

// Per-frame budget for the CXBX_VK_DRAW_TRACE bring-up trace (reset by
// SubmitFrame; the traced draws are the first of each submitted frame).
static unsigned int s_VkDrawTraceThisFrame = 0;

// CXBX_VK_DRAW_TRACE=1 gates the bring-up traces (VKDRAW|/VKVTX|/VKCLEAR|/
// VKOPEN|); cached at first use like the other opt-in switches.
static bool VkDrawTraceEnabled()
{
    static int enabled = -1;
    if(enabled < 0)
    {
        char value[8] = {};
        GetEnvironmentVariableA("CXBX_VK_DRAW_TRACE", value, sizeof(value));
        enabled = value[0] == '1' ? 1 : 0;
    }
    return enabled != 0;
}

struct TargetReadback
{
    VkImage image;
    unsigned int width;
    unsigned int height;
    void* destination;
    unsigned int pitch;
};

void CopyReadback(const TargetReadback& readback)
{
    const size_t rowBytes = static_cast<size_t>(readback.width) * 4;
    if(readback.pitch == rowBytes)
    {
        memcpy(readback.destination, g_R.readbackMapped, rowBytes * readback.height);
    }
    else
    {
        for(unsigned int row = 0; row < readback.height; ++row)
        {
            memcpy(static_cast<char*>(readback.destination) + static_cast<size_t>(row) * readback.pitch,
                   static_cast<const char*>(g_R.readbackMapped) + row * rowBytes, rowBytes);
        }
    }
}

struct PresentTarget
{
    VkImage image;
    unsigned width, height;
    VkSemaphore acquired;
    PresentPacing* pacing;
};

void RecordPresentation(const PresentTarget& target)
{
    const VkImage swapchainImage = target.image;
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = swapchainImage;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);

    if(target.width == g_R.width && target.height == g_R.height)
    {
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = {g_R.width, g_R.height, 1};
        vkCmdCopyImage(g_R.commandBuffer, g_R.target, VK_IMAGE_LAYOUT_GENERAL,
                       swapchainImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    else
    {
        const auto area = FitPresentArea(g_R.width, g_R.height, target.width, target.height);
        if(area.width != target.width || area.height != target.height)
        {
            const VkClearColorValue black = {{0, 0, 0, 1}};
            vkCmdClearColorImage(g_R.commandBuffer, swapchainImage,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &toDst.subresourceRange);
            VkMemoryBarrier writes{};
            writes.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            writes.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            writes.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &writes, 0, nullptr, 0, nullptr);
        }
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.srcOffsets[1] = {static_cast<int>(g_R.width), static_cast<int>(g_R.height), 1};
        blit.dstOffsets[0] = {static_cast<int>(area.x), static_cast<int>(area.y), 0};
        blit.dstOffsets[1] = {static_cast<int>(area.x + area.width), static_cast<int>(area.y + area.height), 1};
        vkCmdBlitImage(g_R.commandBuffer, g_R.target, VK_IMAGE_LAYOUT_GENERAL, swapchainImage,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
    }

    VkImageMemoryBarrier toPresent = toDst;
    toPresent.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toPresent.dstAccessMask = 0;
    toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &toPresent);
}

bool SubmitFrame(const TargetReadback* readback = nullptr, const PresentTarget* target = nullptr)
{
    if(!g_R.frameOpen)
    {
        return true;
    }
    CloseRendering();
    s_VkDrawTraceThisFrame = 0;
    FlushPendingClears();
    // Publish attachment/clear writes for later submissions, including
    // readback and presentation copies that do not open a rendering instance.
    BarrierAfterTargetWrite();
    if(readback)
    {
        // Queue the copy after the final attachment writes so one completion
        // wait covers both the draw batch and the host-visible transfer.
        VkBufferImageCopy region = {};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { readback->width, readback->height, 1 };
        vkCmdCopyImageToBuffer(g_R.commandBuffer, readback->image, VK_IMAGE_LAYOUT_GENERAL,
                               g_R.readbackStaging, 1, &region);
        VkMemoryBarrier barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
    if(target)
    {
        RecordPresentation(*target);
    }
    profile.EndSubmission(g_R.commandBuffer);
    EndFrameLabel();
    if(vkEndCommandBuffer(g_R.commandBuffer) != VK_SUCCESS)
    {
        printf("VULKAN| renderer command buffer end failed\n");
        g_R.frameOpen = false;
        return false;
    }
    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    // Only the presentation transfer touches the acquired image.
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    if(target)
    {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &target->acquired;
        submit.pWaitDstStageMask = &waitStage;
    }
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g_R.commandBuffer;
    if(vkQueueSubmit(g_R.queue, 1, &submit, g_R.batchComplete) != VK_SUCCESS)
    {
        printf("VULKAN| renderer submit failed\n");
        g_R.frameOpen = false;
        return false;
    }
    // Keep ownership of the command buffer, descriptors and mapped slots
    // through completion. Only a presenting Swap has a pacing deadline.
    if(target && target->pacing)
        target->pacing->Wait();
    const auto waitStart = profile.Start();
    if(vkWaitForFences(g_R.device, 1, &g_R.batchComplete, VK_TRUE, UINT64_MAX) != VK_SUCCESS ||
       vkResetFences(g_R.device, 1, &g_R.batchComplete) != VK_SUCCESS)
    {
        g_R.valid = false;
        return false;
    }
    profile.Stop(profile.costs.wait, waitStart);
    if(profile.enabled)
    {
        profile.Collect(g_R.device, readback != nullptr);
    }
    if(readback)
    {
        // The optional depth trace below reuses the same mapped buffer.
        CopyReadback(*readback);
        if(!VkDrawTraceEnabled())
        {
            g_R.readbackImage = readback->image;
            g_R.readbackWidth = readback->width;
            g_R.readbackHeight = readback->height;
        }
    }
    // CXBX_VK_DRAW_TRACE=1: one-shot depth-buffer readback at frame 400
    // (min/max over the depth attachment after the frame's draws).
    if(VkDrawTraceEnabled())
    {
        static unsigned long long depthReadbackFrame = 0;
        static unsigned int depthReadbackTarget = 0;
        if(depthReadbackTarget == 0)
        {
            char value[16] = {};
            depthReadbackTarget =
                GetEnvironmentVariableA("CXBX_DEPTH_FRAME", value,
                                        sizeof(value)) != 0
                    ? static_cast<unsigned int>(strtoul(value, nullptr, 0))
                    : 400u;
            if(depthReadbackTarget == 0)
            {
                depthReadbackTarget = 400u;
            }
        }
        ++depthReadbackFrame;
        if(depthReadbackFrame == depthReadbackTarget && g_R.depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT &&
           g_R.readbackMapped != nullptr && g_R.mainDepthImage != VK_NULL_HANDLE)
        {
            vkResetCommandBuffer(g_R.commandBuffer, 0);
            VkCommandBufferBeginInfo beginInfo = {};
            beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if(vkBeginCommandBuffer(g_R.commandBuffer, &beginInfo) ==
               VK_SUCCESS)
            {
                VkBufferImageCopy region = {};
                region.imageSubresource.aspectMask =
                    VK_IMAGE_ASPECT_DEPTH_BIT;
                region.imageSubresource.layerCount = 1;
                region.imageExtent = { g_R.width, g_R.height, 1 };
                vkCmdCopyImageToBuffer(
                    g_R.commandBuffer, g_R.mainDepthImage,
                    VK_IMAGE_LAYOUT_GENERAL, g_R.readbackStaging, 1, &region);
                vkEndCommandBuffer(g_R.commandBuffer);
                VkSubmitInfo readbackSubmit = {};
                readbackSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                readbackSubmit.commandBufferCount = 1;
                readbackSubmit.pCommandBuffers = &g_R.commandBuffer;
                vkQueueSubmit(g_R.queue, 1, &readbackSubmit, VK_NULL_HANDLE);
                vkQueueWaitIdle(g_R.queue);
                const auto* depths = static_cast<const float*>(
                    g_R.readbackMapped);
                const size_t depthCount =
                    static_cast<size_t>(g_R.width) * g_R.height;
                float minimum = 1.0f;
                float maximum = 0.0f;
                size_t exactFar = 0;
                size_t belowFar = 0;
                for(size_t index = 0; index < depthCount; ++index)
                {
                    const float value = depths[index];
                    if(value < minimum) { minimum = value; }
                    if(value > maximum) { maximum = value; }
                    if(value == 1.0f) { ++exactFar; }
                    else { ++belowFar; }
                }
                printf("VKDEPTH| min=%.6f max=%.6f far=%zu below=%zu\n",
                       minimum, maximum, exactFar, belowFar);
                fflush(stdout);
            }
        }
    }
    g_R.frameOpen = false;
    g_R.vertexCursor = 0;
    g_R.indexCursor = 0;
    g_R.textureCursor = 0;
    // Draws recorded this frame referenced descriptor sets from the pool;
    // the batch fence now permits recycling the pool.
    vkResetDescriptorPool(g_R.device, g_R.descriptorPool, 0);
    g_R.descriptorSetCount = 0;
    g_R.combinerWriteSlot = 0;
    g_R.combinerActiveSlot = 0;
    // Preserve emulated shader state across implicit submits. Its next draw
    // allocates a fresh GPU snapshot before a recycled slot can be referenced.
    g_R.combinerDirty = true;
    return true;
}

bool PrepareCombinerSnapshot()
{
    if(g_R.combinerMapped == nullptr)
    {
        return false;
    }
    if(!g_R.combinerDirty)
    {
        return true;
    }
    if(g_R.combinerWriteSlot == kCombinerSlotCount && !SubmitFrame())
    {
        return false;
    }
    auto* slot = static_cast<char*>(g_R.combinerMapped) +
                 g_R.combinerWriteSlot * kCombinerSlotSize;
    memcpy(slot, g_R.lastConfig, sizeof(g_R.lastConfig));
    g_R.combinerActiveSlot = g_R.combinerWriteSlot++;
    g_R.combinerDirty = false;
    return true;
}

// Host-format byte size for the supported mirror formats (0 = unsupported).
// Decodes a DXT1/2/3/4/5 (BC1/BC2/BC3) level-0 image into tightly packed
// BGRA (B8G8R8A8 byte order). Titles bind block-compressed uploads (Turok
// Evolution's world textures) that the host path serves linearly through
// LockRect; the Vulkan side samples the decoded RGBA instead of mapping the
// compressed format directly (keeps the upload path format-neutral).
bool DecodeDxtToBgra(unsigned int hostFormat, const void* pixels,
                     unsigned int pitch, unsigned int width,
                     unsigned int height, std::vector<std::uint32_t>* out)
{
    unsigned int blockBytes = 0;
    unsigned int alphaMode = 0; // 0 = none, 1 = 4-bit (DXT2/3), 2 = interp (DXT4/5)
    switch(hostFormat)
    {
        case 0x31545844: blockBytes = 8; break; // 'DXT1'
        case 0x32545844:
            blockBytes = 16;
            alphaMode = 1;
            break; // 'DXT2'
        case 0x33545844:
            blockBytes = 16;
            alphaMode = 1;
            break; // 'DXT3'
        case 0x34545844:
            blockBytes = 16;
            alphaMode = 2;
            break; // 'DXT4'
        case 0x35545844:
            blockBytes = 16;
            alphaMode = 2;
            break; // 'DXT5'
        default:
            return false;
    }
    out->assign(static_cast<size_t>(width) * height, 0);
    const unsigned int blocksX = (width + 3) / 4;
    const unsigned int blocksY = (height + 3) / 4;
    const std::uint8_t* base = static_cast<const std::uint8_t*>(pixels);
    const auto expand565 = [](std::uint16_t value, std::uint8_t rgb[3])
    {
        const unsigned r = (value >> 11) & 0x1F;
        const unsigned g = (value >> 5) & 0x3F;
        const unsigned b = value & 0x1F;
        rgb[0] = static_cast<std::uint8_t>((r << 3) | (r >> 2));
        rgb[1] = static_cast<std::uint8_t>((g << 2) | (g >> 4));
        rgb[2] = static_cast<std::uint8_t>((b << 3) | (b >> 2));
    };
    for(unsigned int by = 0; by < blocksY; ++by)
    {
        for(unsigned int bx = 0; bx < blocksX; ++bx)
        {
            const std::uint8_t* block =
                base + static_cast<size_t>(by) * pitch +
                static_cast<size_t>(bx) * blockBytes;
            std::uint8_t alpha[16];
            std::fill(alpha, alpha + 16, 255);
            if(alphaMode == 1)
            {
                for(unsigned int i = 0; i < 16; ++i)
                {
                    alpha[i] = static_cast<std::uint8_t>(
                        ((block[i >> 1] >> ((i & 1) * 4)) & 0xF) * 17);
                }
            }
            else if(alphaMode == 2)
            {
                const unsigned a0 = block[0];
                const unsigned a1 = block[1];
                std::uint8_t palette[8] = {};
                palette[0] = static_cast<std::uint8_t>(a0);
                palette[1] = static_cast<std::uint8_t>(a1);
                if(a0 > a1)
                {
                    for(unsigned k = 2; k < 8; ++k)
                    {
                        palette[k] = static_cast<std::uint8_t>(
                            ((8 - k) * a0 + (k - 1) * a1) / 7);
                    }
                }
                else
                {
                    for(unsigned k = 2; k < 6; ++k)
                    {
                        palette[k] = static_cast<std::uint8_t>(
                            ((6 - k) * a0 + (k - 1) * a1) / 5);
                    }
                    palette[6] = 0;
                    palette[7] = 255;
                }
                std::uint64_t codes = 0;
                for(unsigned k = 0; k < 6; ++k)
                {
                    codes |= static_cast<std::uint64_t>(block[2 + k]) << (8 * k);
                }
                for(unsigned int i = 0; i < 16; ++i)
                {
                    alpha[i] = palette[(codes >> (3 * i)) & 7];
                }
            }
            const std::uint8_t* colorBlock =
                block + (blockBytes == 16 ? 8 : 0);
            const std::uint16_t c0 = static_cast<std::uint16_t>(
                colorBlock[0] | (colorBlock[1] << 8));
            const std::uint16_t c1 = static_cast<std::uint16_t>(
                colorBlock[2] | (colorBlock[3] << 8));
            std::uint8_t color[4][3];
            expand565(c0, color[0]);
            expand565(c1, color[1]);
            for(unsigned k = 0; k < 3; ++k)
            {
                color[2][k] = static_cast<std::uint8_t>((2 * color[0][k] +
                                                         color[1][k] + 1) /
                                                        3);
                color[3][k] = static_cast<std::uint8_t>((color[0][k] +
                                                         2 * color[1][k] + 1) /
                                                        3);
            }
            const bool threeColorMode = (blockBytes == 8 && c0 <= c1);
            std::uint32_t indices = 0;
            for(unsigned k = 0; k < 4; ++k)
            {
                indices |= static_cast<std::uint32_t>(colorBlock[4 + k]) << (8 * k);
            }
            for(unsigned int i = 0; i < 16; ++i)
            {
                const unsigned int x = bx * 4 + (i & 3);
                const unsigned int y = by * 4 + (i >> 2);
                if(x >= width || y >= height)
                {
                    continue;
                }
                const unsigned index = (indices >> (2 * i)) & 3;
                std::uint8_t a = alpha[i];
                if(threeColorMode && index == 3)
                {
                    a = 0;
                }
                const std::uint8_t* rgb = color[index];
                (*out)[static_cast<size_t>(y) * width + x] =
                    (static_cast<std::uint32_t>(a) << 24) |
                    (static_cast<std::uint32_t>(rgb[0]) << 16) |
                    (static_cast<std::uint32_t>(rgb[1]) << 8) | rgb[2];
            }
        }
    }
    return true;
}

VkComponentMapping TextureComponents(unsigned int hostFormat)
{
    if(hostFormat == 26)
    {
        // A4R4G4B4 stores ARGB from high to low. The packed Vulkan view
        // reads those same nibbles as BGRA, including the low alpha nibble.
        return { VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_R,
                 VK_COMPONENT_SWIZZLE_A, VK_COMPONENT_SWIZZLE_B };
    }
    VkComponentMapping components{};
    if(hostFormat == 22 || hostFormat == 24)
    {
        components.a = VK_COMPONENT_SWIZZLE_ONE;
    }
    return components;
}

unsigned int TextureFormatBytesPerPixel(unsigned int hostFormat,
                                        VkFormat* formatOut)
{
    switch(hostFormat)
    {
        case 21: // D3DFMT_A8R8G8B8
        case 22: // D3DFMT_X8R8G8B8
            *formatOut = VK_FORMAT_B8G8R8A8_UNORM;
            return 4;
        case 23: // D3DFMT_R5G6B5
            *formatOut = VK_FORMAT_R5G6B5_UNORM_PACK16;
            return 2;
        case 24: // D3DFMT_X1R5G5B5
        case 25: // D3DFMT_A1R5G5B5
            *formatOut = VK_FORMAT_A1R5G5B5_UNORM_PACK16;
            return 2;
        case 26: // D3DFMT_A4R4G4B4
            *formatOut = VK_FORMAT_B4G4R4A4_UNORM_PACK16;
            return 2;
        default:
            *formatOut = VK_FORMAT_UNDEFINED;
            return 0;
    }
}

// Creates a GENERAL-layout BGRA color image (renderable + sampleable) and
// transitions it in a one-shot submit. Used for render-to-texture targets.
// Creates one depth-stencil attachment with a one-shot transition to
// GENERAL and a far-plane clear, so draws that never clear
// depth test deterministically against the far plane, as the D3D8-era
// backbuffer depth did.
bool CreateDepthAttachment(unsigned int width, unsigned int height,
                           VkImage* outImage, VkDeviceMemory* outMemory,
                           VkImageView* outView, VkImageView* sampledView)
{
    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = g_R.depthFormat;
    imageInfo.extent = { width, height, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vkCreateImage(g_R.device, &imageInfo, nullptr, outImage) != VK_SUCCESS)
    {
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetImageMemoryRequirements(g_R.device, *outImage, &requirements);
    if(!AllocateDeviceMemory(outMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
       vkBindImageMemory(g_R.device, *outImage, *outMemory, 0) != VK_SUCCESS)
    {
        vkDestroyImage(g_R.device, *outImage, nullptr);
        *outImage = VK_NULL_HANDLE;
        return false;
    }
    VkImageViewCreateInfo viewInfo = {};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = *outImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = g_R.depthFormat;
    viewInfo.subresourceRange.aspectMask = kDepthStencil;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if(vkCreateImageView(g_R.device, &viewInfo, nullptr, outView) !=
       VK_SUCCESS)
    {
        vkDestroyImage(g_R.device, *outImage, nullptr);
        *outImage = VK_NULL_HANDLE;
        return false;
    }

    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    if(vkCreateImageView(g_R.device, &viewInfo, nullptr, sampledView) != VK_SUCCESS)
    {
        vkDestroyImageView(g_R.device, *outView, nullptr);
        *outView = VK_NULL_HANDLE;
        vkDestroyImage(g_R.device, *outImage, nullptr);
        *outImage = VK_NULL_HANDLE;
        return false;
    }

    // One-shot transition + deterministic far-plane clear.
    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g_R.commandBuffer, 0);
    vkBeginCommandBuffer(g_R.commandBuffer, &beginInfo);
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = *outImage;
    barrier.subresourceRange.aspectMask = kDepthStencil;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    VkClearDepthStencilValue clearValue = { 1.0f, 0 };
    VkImageSubresourceRange clearRange = {};
    clearRange.aspectMask = kDepthStencil;
    clearRange.levelCount = 1;
    clearRange.layerCount = 1;
    vkCmdClearDepthStencilImage(g_R.commandBuffer, *outImage,
                                VK_IMAGE_LAYOUT_GENERAL,
                                &clearValue, 1, &clearRange);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkEndCommandBuffer(g_R.commandBuffer);
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &g_R.commandBuffer;
    vkQueueSubmit(g_R.queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(g_R.queue);
    return true;
}

bool CreateRenderableTarget(void* key, unsigned int width, unsigned int height)
{
    if(g_R.rtTargetCount >= std::size(g_R.rtTargets))
    {
        return false;
    }
    // Initialization uses the shared command buffer. Finish the old target's
    // draws/clears before resetting it for these one-shot transitions.
    if(!SubmitFrame())
    {
        g_R.valid = false;
        return false;
    }
    RTEntry& entry = g_R.rtTargets[g_R.rtTargetCount];
    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
    imageInfo.extent = { width, height, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vkCreateImage(g_R.device, &imageInfo, nullptr, &entry.image) !=
       VK_SUCCESS)
    {
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetImageMemoryRequirements(g_R.device, entry.image, &requirements);
    if(!AllocateDeviceMemory(&entry.memory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
       vkBindImageMemory(g_R.device, entry.image, entry.memory, 0) !=
           VK_SUCCESS)
    {
        vkDestroyImage(g_R.device, entry.image, nullptr);
        entry.image = VK_NULL_HANDLE;
        return false;
    }
    VkImageViewCreateInfo viewInfo = {};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = entry.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if(vkCreateImageView(g_R.device, &viewInfo, nullptr, &entry.view) !=
       VK_SUCCESS)
    {
        vkDestroyImage(g_R.device, entry.image, nullptr);
        entry.image = VK_NULL_HANDLE;
        return false;
    }
    {
        char name[32];
        snprintf(name, sizeof(name), "cxbx rt %p", key);
        NameDebugObject(VK_OBJECT_TYPE_IMAGE,
                        static_cast<std::uint64_t>(entry.image), name);
    }

    // One-shot transition to GENERAL (attachment + sampled + copy source).
    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g_R.commandBuffer, 0);
    vkBeginCommandBuffer(g_R.commandBuffer, &beginInfo);
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_SHADER_READ_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = entry.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    vkEndCommandBuffer(g_R.commandBuffer);
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &g_R.commandBuffer;
    vkQueueSubmit(g_R.queue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(g_R.queue);

    entry.key = key;
    entry.width = width;
    entry.height = height;
    if(!CreateDepthAttachment(width, height, &entry.depthImage,
                              &entry.depthMemory, &entry.depthView, &entry.sampledDepth))
    {
        printf("VULKAN| render target depth creation failed; keeping main\n");
    }
    g_R.rtTargetCount++;
    return true;
}

// CXBX_TEX_TRACE=1: texture upload trace (bring-up diagnostics; pairs with
// the HLE-side TEX| mirror lines).
bool TextureTraceEnabled()
{
    static int enabled = -1;
    if(enabled < 0)
    {
        char value[8] = {};
        const DWORD length =
            GetEnvironmentVariableA("CXBX_TEX_TRACE", value, sizeof(value));
        enabled = (length > 0 && length < sizeof(value) && value[0] == '1') ? 1
                                                                            : 0;
    }
    return enabled == 1;
}

void ReleaseTextureStaging()
{
    if(g_R.textureMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.textureStagingMemory);
        g_R.textureMapped = nullptr;
    }
    if(g_R.textureStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.textureStaging, nullptr);
        g_R.textureStaging = VK_NULL_HANDLE;
    }
    if(g_R.textureStagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.textureStagingMemory, nullptr);
        g_R.textureStagingMemory = VK_NULL_HANDLE;
    }
    g_R.textureStagingSize = 0;
}

// Call only after all users of the old buffer have completed. Speculative
// growth must leave the existing mapping usable on a 32-bit host.
bool EnsureTextureStaging(VkDeviceSize needed)
{
    if(g_R.textureStagingSize >= needed)
    {
        return true;
    }
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = needed;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    if(vkCreateBuffer(g_R.device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS)
    {
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetBufferMemoryRequirements(g_R.device, buffer, &requirements);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if(!AllocateDeviceMemory(&memory, requirements.size, requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
    {
        vkDestroyBuffer(g_R.device, buffer, nullptr);
        return false;
    }
    void* mapped = nullptr;
    if(vkBindBufferMemory(g_R.device, buffer, memory, 0) != VK_SUCCESS ||
       vkMapMemory(g_R.device, memory, 0, needed, 0, &mapped) != VK_SUCCESS)
    {
        vkDestroyBuffer(g_R.device, buffer, nullptr);
        vkFreeMemory(g_R.device, memory, nullptr);
        return false;
    }
    ReleaseTextureStaging();
    g_R.textureStaging = buffer;
    g_R.textureStagingMemory = memory;
    g_R.textureMapped = mapped;
    g_R.textureStagingSize = needed;
    return true;
}

void DestroyTextureEntry(RendererTexture* texture, bool unbind = true)
{
    if(g_R.pendingTexture == texture)
    {
        g_R.pendingTexture = nullptr;
    }
    if(unbind)
    {
        for(auto& binding : g_R.stageTexture)
        {
            if(binding == texture)
            {
                binding = nullptr;
            }
        }
    }
    if(texture->view != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, texture->view, nullptr);
    }
    if(texture->image != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, texture->image, nullptr);
    }
    if(texture->memory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, texture->memory, nullptr);
    }
    *texture = {};
}

// A stage binding outlives a batch. Only recycle unbound entries, and
// drain recorded work before freeing an image referenced by that work.
// Cubes and volumes always use the general pool.
RendererTexture* AcquireTextureSlot(unsigned int stage, VkDeviceSize levelBytes = 0)
{
    g_R.stageTexture[stage] = nullptr;
    unsigned int begin = 0;
    unsigned int end = kGeneralTextureSlots;
    if(levelBytes != 0 && levelBytes <= kSmallTextureBytes)
    {
        begin = kMediumTextureEnd;
        end = kMaxTextures;
    }
    else if(levelBytes != 0 && levelBytes <= kMediumTextureBytes)
    {
        begin = kGeneralTextureSlots;
        end = kMediumTextureEnd;
    }

    RendererTexture* oldest = nullptr;
    for(unsigned int i = begin; i < end; ++i)
    {
        auto& candidate = g_R.textures[i];
        if(candidate.image == VK_NULL_HANDLE)
        {
            return &candidate;
        }
        bool bound = false;
        for(const auto* binding : g_R.stageTexture)
        {
            bound = bound || binding == &candidate;
        }
        if(!bound && (oldest == nullptr || candidate.lastUse < oldest->lastUse))
        {
            oldest = &candidate;
        }
    }
    if(oldest != nullptr)
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return nullptr;
        }
        DestroyTextureEntry(oldest);
    }
    return oldest;
}

// Destroys one render-target registry entry's Vulkan resources. Callers
// must have submitted pending GPU work and cleared stage overrides and the
// current-target index themselves.
void DestroyRenderTargetEntry(RTEntry& entry)
{
    if(g_R.readbackImage == entry.image)
    {
        g_R.readbackImage = VK_NULL_HANDLE;
    }
    if(entry.view != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, entry.view, nullptr);
    }
    if(entry.image != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, entry.image, nullptr);
    }
    if(entry.memory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, entry.memory, nullptr);
    }
    if(entry.sampledDepth != VK_NULL_HANDLE)
    {
        for(auto& view : g_R.stageDepthView)
        {
            if(view == entry.sampledDepth)
            {
                view = VK_NULL_HANDLE;
            }
        }
        vkDestroyImageView(g_R.device, entry.sampledDepth, nullptr);
    }
    if(entry.depthView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, entry.depthView, nullptr);
    }
    if(entry.depthImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, entry.depthImage, nullptr);
    }
    if(entry.depthMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, entry.depthMemory, nullptr);
    }
    entry = {};
}

VkSampler SamplerFor(unsigned int stage)
{
    // d3d8 values normalize to their defaults when never set.
    const unsigned int addressU =
        g_R.stageAddressU[stage] != 0 ? g_R.stageAddressU[stage] : 1;
    const unsigned int addressV =
        g_R.stageAddressV[stage] != 0 ? g_R.stageAddressV[stage] : 1;
    const unsigned int magFilter =
        g_R.stageMagFilter[stage] != 0 ? g_R.stageMagFilter[stage] : 1;
    const unsigned int minFilter =
        g_R.stageMinFilter[stage] != 0 ? g_R.stageMinFilter[stage] : 1;

    const unsigned int color = g_R.stageBorderColor[stage];
    const VkBorderColor border = color == 0xFFFFFFFFu   ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                 : color == 0xFF000000u ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK
                                                        : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    const unsigned long long key =
        addressU | (addressV << 8u) | (magFilter << 16u) | (minFilter << 24u) |
        (static_cast<unsigned long long>(border) << 32u);
    auto found = g_R.samplers.find(key);
    if(found != g_R.samplers.end())
    {
        return found->second;
    }

    const auto addressMode = [](unsigned int value)
    {
        switch(value)
        {
            case 2:
                return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case 3:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            case 4:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            case 5: // Xbox CLAMPTOEDGE
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            default:
                return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    };
    const auto filter = [](unsigned int value)
    {
        // Approximate Xbox quincunx with linear filtering.
        return value == 2 || value == 4 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    };

    VkSamplerCreateInfo samplerInfo = {};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = filter(magFilter);
    samplerInfo.minFilter = filter(minFilter);
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = addressMode(addressU);
    samplerInfo.addressModeV = addressMode(addressV);
    samplerInfo.addressModeW = addressMode(addressU);
    samplerInfo.borderColor = border;
    samplerInfo.maxLod = 0.0f; // level 0 only in P3
    samplerInfo.minLod = 0.0f;
    VkSampler sampler = VK_NULL_HANDLE;
    if(vkCreateSampler(g_R.device, &samplerInfo, nullptr, &sampler) !=
       VK_SUCCESS)
    {
        return VK_NULL_HANDLE;
    }
    g_R.samplers[key] = sampler;
    return sampler;
}

bool EnsureStaging(VkDeviceSize needed)
{
    if(g_R.vertexStagingSize >= needed)
    {
        return true;
    }
    if(g_R.vertexMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.vertexStagingMemory);
        g_R.vertexMapped = nullptr;
    }
    if(g_R.vertexStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.vertexStaging, nullptr);
        g_R.vertexStaging = VK_NULL_HANDLE;
    }
    if(g_R.vertexStagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.vertexStagingMemory, nullptr);
        g_R.vertexStagingMemory = VK_NULL_HANDLE;
    }
    g_R.vertexStagingSize = 0;

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = needed;
    bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if(vkCreateBuffer(g_R.device, &bufferInfo, nullptr, &g_R.vertexStaging) !=
       VK_SUCCESS)
    {
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetBufferMemoryRequirements(g_R.device, g_R.vertexStaging,
                                  &requirements);
    if(!AllocateDeviceMemory(&g_R.vertexStagingMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
    {
        return false;
    }
    if(vkBindBufferMemory(g_R.device, g_R.vertexStaging,
                          g_R.vertexStagingMemory, 0) != VK_SUCCESS)
    {
        return false;
    }
    if(vkMapMemory(g_R.device, g_R.vertexStagingMemory, 0, needed, 0,
                   &g_R.vertexMapped) != VK_SUCCESS)
    {
        return false;
    }
    g_R.vertexStagingSize = needed;
    return true;
}

// Index staging for the indexed-draw path: same host-visible staging model
// as the vertex ring, but VK_INDEX_BUFFER_USAGE and uint16 entries.
bool EnsureIndexStaging(VkDeviceSize needed)
{
    if(g_R.indexStagingSize >= needed)
    {
        return true;
    }
    if(g_R.indexMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.indexStagingMemory);
        g_R.indexMapped = nullptr;
    }
    if(g_R.indexStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.indexStaging, nullptr);
        g_R.indexStaging = VK_NULL_HANDLE;
    }
    if(g_R.indexStagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.indexStagingMemory, nullptr);
        g_R.indexStagingMemory = VK_NULL_HANDLE;
    }
    g_R.indexStagingSize = 0;

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = needed;
    bufferInfo.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if(vkCreateBuffer(g_R.device, &bufferInfo, nullptr, &g_R.indexStaging) !=
       VK_SUCCESS)
    {
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetBufferMemoryRequirements(g_R.device, g_R.indexStaging,
                                  &requirements);
    if(!AllocateDeviceMemory(&g_R.indexStagingMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
    {
        return false;
    }
    if(vkBindBufferMemory(g_R.device, g_R.indexStaging,
                          g_R.indexStagingMemory, 0) != VK_SUCCESS)
    {
        return false;
    }
    if(vkMapMemory(g_R.device, g_R.indexStagingMemory, 0, needed, 0,
                   &g_R.indexMapped) != VK_SUCCESS)
    {
        return false;
    }
    g_R.indexStagingSize = needed;
    return true;
}

} // namespace

bool RendererInitialize(void* deviceHandle, void* physicalDeviceHandle,
                        void* queueHandle, unsigned int queueFamily,
                        unsigned int width, unsigned int height,
                        bool debugUtils)
{
    const VkDevice device = static_cast<VkDevice>(deviceHandle);
    const VkPhysicalDevice physicalDevice =
        static_cast<VkPhysicalDevice>(physicalDeviceHandle);
    const VkQueue queue = static_cast<VkQueue>(queueHandle);
    RendererLockScope rendererLock;
    g_R.device = device;
    g_R.physicalDevice = physicalDevice;
    VkFormatProperties properties = {};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D32_SFLOAT_S8_UINT, &properties);
    constexpr VkFormatFeatureFlags needed =
        VkFormatFeatureFlags{ VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT } |
        VkFormatFeatureFlags{ VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT } |
        VkFormatFeatureFlags{ VK_FORMAT_FEATURE_TRANSFER_SRC_BIT } |
        VkFormatFeatureFlags{ VK_FORMAT_FEATURE_TRANSFER_DST_BIT };
    g_R.depthFormat = (properties.optimalTilingFeatures & needed) == needed
                          ? VK_FORMAT_D32_SFLOAT_S8_UINT
                          : VK_FORMAT_D24_UNORM_S8_UINT;
    VkPhysicalDeviceFeatures supported = {};
    vkGetPhysicalDeviceFeatures(physicalDevice, &supported);
    g_R.largePoints = supported.largePoints == VK_TRUE;
    g_R.queue = queue;
    g_R.queueFamily = queueFamily;
    g_R.debugUtils = debugUtils;
    g_R.width = width != 0 ? width : 640;
    g_R.height = height != 0 ? height : 480;
    g_R.viewport[0] = 0.0f;
    g_R.viewport[1] = 0.0f;
    g_R.viewport[2] = static_cast<float>(g_R.width);
    g_R.viewport[3] = static_cast<float>(g_R.height);

    VkImageCreateInfo imageInfo = {};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
    imageInfo.extent = { g_R.width, g_R.height, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vkCreateImage(device, &imageInfo, nullptr, &g_R.target) != VK_SUCCESS)
    {
        printf("VULKAN| renderer target creation failed\n");
        return false;
    }
    VkMemoryRequirements requirements = {};
    vkGetImageMemoryRequirements(device, g_R.target, &requirements);
    g_R.memoryTypes = requirements.memoryTypeBits;
    if(!AllocateDeviceMemory(&g_R.targetMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
    {
        printf("VULKAN| renderer target memory failed\n");
        RendererShutdown();
        return false;
    }
    if(vkBindImageMemory(device, g_R.target, g_R.targetMemory, 0) != VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }
    NameDebugObject(VK_OBJECT_TYPE_IMAGE,
                    static_cast<std::uint64_t>(g_R.target),
                    "cxbx main target");

    VkImageViewCreateInfo viewInfo = {};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = g_R.target;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if(vkCreateImageView(device, &viewInfo, nullptr, &g_R.targetView) !=
       VK_SUCCESS)
    {
        printf("VULKAN| renderer target view failed\n");
        RendererShutdown();
        return false;
    }

    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily;
    if(vkCreateCommandPool(device, &poolInfo, nullptr, &g_R.commandPool) !=
       VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }
    VkCommandBufferAllocateInfo commandInfo = {};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandInfo.commandPool = g_R.commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if(vkAllocateCommandBuffers(device, &commandInfo, &g_R.commandBuffer) !=
       VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }

    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if(vkCreateFence(device, &fenceInfo, nullptr, &g_R.batchComplete) != VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }

    // Persistent host-visible staging for draw uploads and readback.
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = kVertexStagingInitial;
    bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if(vkCreateBuffer(device, &bufferInfo, nullptr, &g_R.vertexStaging) !=
       VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }
    vkGetBufferMemoryRequirements(device, g_R.vertexStaging, &requirements);
    if(!AllocateDeviceMemory(&g_R.vertexStagingMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
       vkBindBufferMemory(device, g_R.vertexStaging, g_R.vertexStagingMemory,
                          0) != VK_SUCCESS ||
       vkMapMemory(device, g_R.vertexStagingMemory, 0, kVertexStagingInitial,
                   0, &g_R.vertexMapped) != VK_SUCCESS)
    {
        printf("VULKAN| renderer vertex staging failed\n");
        RendererShutdown();
        return false;
    }
    g_R.vertexStagingSize = kVertexStagingInitial;

    bufferInfo.size = kIndexStagingInitial;
    bufferInfo.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if(vkCreateBuffer(device, &bufferInfo, nullptr, &g_R.indexStaging) !=
       VK_SUCCESS)
    {
        printf("VULKAN| renderer index staging failed\n");
        RendererShutdown();
        return false;
    }
    vkGetBufferMemoryRequirements(device, g_R.indexStaging, &requirements);
    if(!AllocateDeviceMemory(&g_R.indexStagingMemory, requirements.size,
                             requirements.memoryTypeBits,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
       vkBindBufferMemory(device, g_R.indexStaging, g_R.indexStagingMemory,
                          0) != VK_SUCCESS ||
       vkMapMemory(device, g_R.indexStagingMemory, 0, kIndexStagingInitial, 0,
                   &g_R.indexMapped) != VK_SUCCESS)
    {
        printf("VULKAN| renderer index staging failed\n");
        RendererShutdown();
        return false;
    }
    g_R.indexStagingSize = kIndexStagingInitial;

    const VkDeviceSize readbackSize =
        static_cast<VkDeviceSize>(g_R.width) * g_R.height * kReadbackSamples * 4;
    bufferInfo.size = readbackSize;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(vkCreateBuffer(device, &bufferInfo, nullptr, &g_R.readbackStaging) !=
       VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }
    vkGetBufferMemoryRequirements(device, g_R.readbackStaging, &requirements);
    // Upload memory can be write-combined. Reading that mapping back on
    // the CPU is expensive, so prefer a coherent cached heap for downloads.
    constexpr auto hostFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if((!AllocateDeviceMemory(&g_R.readbackMemory, requirements.size,
                              requirements.memoryTypeBits, hostFlags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) &&
        !AllocateDeviceMemory(&g_R.readbackMemory, requirements.size,
                              requirements.memoryTypeBits, hostFlags)) ||
       vkBindBufferMemory(device, g_R.readbackStaging, g_R.readbackMemory, 0) !=
           VK_SUCCESS ||
       vkMapMemory(device, g_R.readbackMemory, 0, readbackSize, 0,
                   &g_R.readbackMapped) != VK_SUCCESS)
    {
        printf("VULKAN| renderer readback staging failed\n");
        RendererShutdown();
        return false;
    }

    VkShaderModuleCreateInfo shaderInfo = {};
    shaderInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    shaderInfo.pCode = kVertexShaderSpirv;
    shaderInfo.codeSize = sizeof(kVertexShaderSpirv);
    if(vkCreateShaderModule(device, &shaderInfo, nullptr,
                            &g_R.vertexShader) != VK_SUCCESS)
    {
        printf("VULKAN| vertex shader module rejected\n");
        RendererShutdown();
        return false;
    }
    shaderInfo.pCode = kFragmentShaderSpirv;
    shaderInfo.codeSize = sizeof(kFragmentShaderSpirv);
    if(vkCreateShaderModule(device, &shaderInfo, nullptr,
                            &g_R.fragmentShader) != VK_SUCCESS)
    {
        printf("VULKAN| fragment shader module rejected\n");
        RendererShutdown();
        return false;
    }

    // Push constants: viewport, four texture stages and draw flags, shared
    // by the vertex (viewport) and fragment (stage cascade) stages.
    VkPushConstantRange pushRanges[2] = {};
    // The vertex SPIR-V declares the viewport, the per-draw texcoord layout
    // mode at 96, and the attribute flags at 100 (one block, [0,104)). The
    // fragment SPIR-V declares the full block over [0,96]. Two ranges, one
    // per stage; the overlap in [0,96] is legal because the stages differ.
    pushRanges[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRanges[0].offset = 0;
    pushRanges[0].size = 104;
    pushRanges[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRanges[1].offset = 0;
    pushRanges[1].size = 96;

    VkDescriptorSetLayoutBinding bindings[4] = {};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 4;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    // Cube stages: a CUBE view cannot ride binding 0 (view-type mismatch),
    // so every set also carries four cube samplers; stages without the
    // cube mask bind the white 1x1 cube dummy.
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 4;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    // Volume stages likewise need 3D views on their own binding.
    bindings[3].binding = 3;
    bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[3].descriptorCount = 4;
    bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layoutCreateInfo = {};
    layoutCreateInfo.sType =
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutCreateInfo.bindingCount = 4;
    layoutCreateInfo.pBindings = bindings;
    if(vkCreateDescriptorSetLayout(device, &layoutCreateInfo, nullptr,
                                   &g_R.descriptorLayout) != VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }

    VkDescriptorPoolSize poolSizes[2] = {};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSizes[0].descriptorCount = 12 * kMaxDescriptorSets;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    poolSizes[1].descriptorCount = kMaxDescriptorSets;
    VkDescriptorPoolCreateInfo poolCreateInfo = {};
    poolCreateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolCreateInfo.maxSets = kMaxDescriptorSets;
    poolCreateInfo.poolSizeCount = 2;
    poolCreateInfo.pPoolSizes = poolSizes;
    if(vkCreateDescriptorPool(device, &poolCreateInfo, nullptr,
                              &g_R.descriptorPool) != VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }

    VkPipelineLayoutCreateInfo layoutInfo = {};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &g_R.descriptorLayout;
    layoutInfo.pushConstantRangeCount = 2;
    layoutInfo.pPushConstantRanges = pushRanges;
    if(vkCreatePipelineLayout(device, &layoutInfo, nullptr,
                              &g_R.pipelineLayout) != VK_SUCCESS)
    {
        RendererShutdown();
        return false;
    }

    // Transition the target to GENERAL once; it stays there for attachment,
    // clear, and copy uses, which keeps the P2 frame model barrier-free.
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g_R.commandBuffer, 0);
    vkBeginCommandBuffer(g_R.commandBuffer, &begin);
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_TRANSFER_READ_BIT |
                            VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = g_R.target;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    if(vkEndCommandBuffer(g_R.commandBuffer) != VK_SUCCESS)
    {
        printf("VULKAN| renderer layout barrier recording failed\n");
        RendererShutdown();
        return false;
    }
    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g_R.commandBuffer;
    if(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS ||
       vkQueueWaitIdle(queue) != VK_SUCCESS)
    {
        printf("VULKAN| renderer layout barrier submit failed\n");
        RendererShutdown();
        return false;
    }

    // Persistent combiner-config ring (binding 1). A draw snapshots the CPU
    // state into a free slot; recycling requires the recorded batch to finish.
    {
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = kCombinerSlotSize * kCombinerSlotCount;
        bufferInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if(vkCreateBuffer(device, &bufferInfo, nullptr,
                          &g_R.combinerBuffer) == VK_SUCCESS)
        {
            VkMemoryRequirements requirements = {};
            vkGetBufferMemoryRequirements(device, g_R.combinerBuffer,
                                          &requirements);
            if(AllocateDeviceMemory(&g_R.combinerMemory, requirements.size,
                                    requirements.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
               vkBindBufferMemory(device, g_R.combinerBuffer,
                                  g_R.combinerMemory, 0) == VK_SUCCESS &&
               vkMapMemory(device, g_R.combinerMemory, 0, bufferInfo.size, 0,
                           &g_R.combinerMapped) == VK_SUCCESS)
            {
                memset(g_R.combinerMapped, 0, static_cast<size_t>(bufferInfo.size));
            }
            else
            {
                printf("VULKAN| combiner UBO unavailable; pixel shaders "
                       "sample nothing\n");
            }
        }
    }

    if(g_R.combinerMapped == nullptr)
    {
        printf("VULKAN| renderer combiner buffer creation failed\n");
        RendererShutdown();
        return false;
    }
    g_R.combinerWriteSlot = 0;
    g_R.combinerActiveSlot = 0;
    g_R.combinerDirty = true;
    g_R.useCombiner = false;
    memset(g_R.lastConfig, 0, sizeof(g_R.lastConfig));

    profile.Initialize(physicalDevice, device, queueFamily);
    g_R.valid = true;

    // White 1x1 dummy for unbound texture stages.
    {
        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        imageInfo.extent = { 1, 1, 1 };
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                          VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage dummyImage = VK_NULL_HANDLE;
        VkDeviceMemory dummyMemory = VK_NULL_HANDLE;
        if(vkCreateImage(device, &imageInfo, nullptr, &dummyImage) ==
               VK_SUCCESS &&
           EnsureTextureStaging(4))
        {
            VkMemoryRequirements requirements = {};
            vkGetImageMemoryRequirements(device, dummyImage, &requirements);
            if(AllocateDeviceMemory(&dummyMemory, requirements.size,
                                    requirements.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
               vkBindImageMemory(device, dummyImage, dummyMemory, 0) ==
                   VK_SUCCESS)
            {
                memset(g_R.textureMapped, 0xFF, 4);
                VkCommandBufferBeginInfo beginInfo = {};
                beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags =
                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkResetCommandBuffer(g_R.commandBuffer, 0);
                vkBeginCommandBuffer(g_R.commandBuffer, &beginInfo);
                VkImageMemoryBarrier toDst = {};
                toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toDst.image = dummyImage;
                toDst.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                toDst.subresourceRange.levelCount = 1;
                toDst.subresourceRange.layerCount = 1;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                     nullptr, 0, nullptr, 1, &toDst);
                VkBufferImageCopy region = {};
                region.imageSubresource.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.layerCount = 1;
                region.imageExtent = { 1, 1, 1 };
                vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging,
                                       dummyImage,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       1, &region);
                VkImageMemoryBarrier toShader = toDst;
                toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     0, 0, nullptr, 0, nullptr, 1,
                                     &toShader);
                vkEndCommandBuffer(g_R.commandBuffer);
                VkSubmitInfo submitInfo = {};
                submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers = &g_R.commandBuffer;
                vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE);
                vkQueueWaitIdle(queue);

                VkImageViewCreateInfo viewInfo = {};
                viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image = dummyImage;
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
                viewInfo.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                viewInfo.subresourceRange.levelCount = 1;
                viewInfo.subresourceRange.layerCount = 1;
                if(vkCreateImageView(device, &viewInfo, nullptr,
                                     &g_R.dummyView) == VK_SUCCESS)
                {
                    // Ownership moves to the renderer state.
                    g_R.dummyImage = dummyImage;
                    g_R.dummyMemory = dummyMemory;
                }
            }
        }
        if(g_R.dummyView == VK_NULL_HANDLE)
        {
            if(dummyImage != VK_NULL_HANDLE)
            {
                vkDestroyImage(device, dummyImage, nullptr);
            }
            if(dummyMemory != VK_NULL_HANDLE)
            {
                vkFreeMemory(device, dummyMemory, nullptr);
            }
            printf("VULKAN| white dummy texture unavailable; unbound stages "
                   "will sample black\n");
        }

        // Cube dummy: identical white upload on a 6-layer cube-compatible
        // image so binding 2 always carries a CUBE view.
        imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        imageInfo.arrayLayers = 6;
        VkImage cubeDummyImage = VK_NULL_HANDLE;
        VkDeviceMemory cubeDummyMemory = VK_NULL_HANDLE;
        if(vkCreateImage(device, &imageInfo, nullptr, &cubeDummyImage) ==
               VK_SUCCESS &&
           EnsureTextureStaging(24))
        {
            VkMemoryRequirements cubeRequirements = {};
            vkGetImageMemoryRequirements(device, cubeDummyImage,
                                         &cubeRequirements);
            if(AllocateDeviceMemory(&cubeDummyMemory,
                                    cubeRequirements.size,
                                    cubeRequirements.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
               vkBindImageMemory(device, cubeDummyImage, cubeDummyMemory, 0) ==
                   VK_SUCCESS)
            {
                memset(g_R.textureMapped, 0xFF, 24);
                VkCommandBufferBeginInfo cubeBegin = {};
                cubeBegin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                cubeBegin.flags =
                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkResetCommandBuffer(g_R.commandBuffer, 0);
                vkBeginCommandBuffer(g_R.commandBuffer, &cubeBegin);
                VkImageMemoryBarrier cubeToDst = {};
                cubeToDst.sType =
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                cubeToDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                cubeToDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                cubeToDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                cubeToDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                cubeToDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                cubeToDst.image = cubeDummyImage;
                cubeToDst.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                cubeToDst.subresourceRange.levelCount = 1;
                cubeToDst.subresourceRange.layerCount = 6;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                     nullptr, 0, nullptr, 1, &cubeToDst);
                VkBufferImageCopy cubeRegion = {};
                cubeRegion.imageSubresource.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                cubeRegion.imageSubresource.layerCount = 6;
                cubeRegion.imageExtent = { 1, 1, 1 };
                vkCmdCopyBufferToImage(g_R.commandBuffer,
                                       g_R.textureStaging, cubeDummyImage,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       1, &cubeRegion);
                VkImageMemoryBarrier cubeToShader = cubeToDst;
                cubeToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                cubeToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                cubeToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                cubeToShader.newLayout =
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     0, 0, nullptr, 0, nullptr, 1,
                                     &cubeToShader);
                vkEndCommandBuffer(g_R.commandBuffer);
                VkSubmitInfo cubeSubmit = {};
                cubeSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                cubeSubmit.commandBufferCount = 1;
                cubeSubmit.pCommandBuffers = &g_R.commandBuffer;
                vkQueueSubmit(queue, 1, &cubeSubmit, VK_NULL_HANDLE);
                vkQueueWaitIdle(queue);

                VkImageViewCreateInfo cubeViewInfo = {};
                cubeViewInfo.sType =
                    VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                cubeViewInfo.image = cubeDummyImage;
                cubeViewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
                cubeViewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
                cubeViewInfo.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                cubeViewInfo.subresourceRange.levelCount = 1;
                cubeViewInfo.subresourceRange.layerCount = 6;
                if(vkCreateImageView(device, &cubeViewInfo, nullptr,
                                     &g_R.dummyCubeView) == VK_SUCCESS)
                {
                    g_R.dummyCubeImage = cubeDummyImage;
                    g_R.dummyCubeMemory = cubeDummyMemory;
                }
            }
        }
        if(g_R.dummyCubeView == VK_NULL_HANDLE)
        {
            if(cubeDummyImage != VK_NULL_HANDLE)
            {
                vkDestroyImage(device, cubeDummyImage, nullptr);
            }
            if(cubeDummyMemory != VK_NULL_HANDLE)
            {
                vkFreeMemory(device, cubeDummyMemory, nullptr);
            }
            printf("VULKAN| white cube dummy unavailable; unbound cube "
                   "stages will sample black\n");
        }

        // Volume dummy: identical white upload on a 1x1x1 3D image so
        // binding 3 always carries a 3D view.
        VkImageCreateInfo volumeDummyInfo = {};
        volumeDummyInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        volumeDummyInfo.imageType = VK_IMAGE_TYPE_3D;
        volumeDummyInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        volumeDummyInfo.extent = { 1, 1, 1 };
        volumeDummyInfo.mipLevels = 1;
        volumeDummyInfo.arrayLayers = 1;
        volumeDummyInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        volumeDummyInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        volumeDummyInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                VK_IMAGE_USAGE_SAMPLED_BIT;
        volumeDummyInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage volumeDummyImage = VK_NULL_HANDLE;
        VkDeviceMemory volumeDummyMemory = VK_NULL_HANDLE;
        if(vkCreateImage(device, &volumeDummyInfo, nullptr,
                         &volumeDummyImage) == VK_SUCCESS &&
           EnsureTextureStaging(4))
        {
            VkMemoryRequirements volumeRequirements = {};
            vkGetImageMemoryRequirements(device, volumeDummyImage,
                                         &volumeRequirements);
            if(AllocateDeviceMemory(&volumeDummyMemory,
                                    volumeRequirements.size,
                                    volumeRequirements.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
               vkBindImageMemory(device, volumeDummyImage, volumeDummyMemory,
                                 0) == VK_SUCCESS)
            {
                memset(g_R.textureMapped, 0xFF, 4);
                VkCommandBufferBeginInfo volumeBegin = {};
                volumeBegin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                volumeBegin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkResetCommandBuffer(g_R.commandBuffer, 0);
                vkBeginCommandBuffer(g_R.commandBuffer, &volumeBegin);
                VkImageMemoryBarrier volumeToDst = {};
                volumeToDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                volumeToDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                volumeToDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                volumeToDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                volumeToDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                volumeToDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                volumeToDst.image = volumeDummyImage;
                volumeToDst.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                volumeToDst.subresourceRange.levelCount = 1;
                volumeToDst.subresourceRange.layerCount = 1;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                     nullptr, 0, nullptr, 1, &volumeToDst);
                VkBufferImageCopy volumeRegion = {};
                volumeRegion.imageSubresource.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                volumeRegion.imageSubresource.layerCount = 1;
                volumeRegion.imageExtent = { 1, 1, 1 };
                vkCmdCopyBufferToImage(g_R.commandBuffer,
                                       g_R.textureStaging, volumeDummyImage,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       1, &volumeRegion);
                VkImageMemoryBarrier volumeToShader = volumeToDst;
                volumeToShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                volumeToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                volumeToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                volumeToShader.newLayout =
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkCmdPipelineBarrier(g_R.commandBuffer,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     0, 0, nullptr, 0, nullptr, 1,
                                     &volumeToShader);
                vkEndCommandBuffer(g_R.commandBuffer);
                VkSubmitInfo volumeSubmit = {};
                volumeSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                volumeSubmit.commandBufferCount = 1;
                volumeSubmit.pCommandBuffers = &g_R.commandBuffer;
                vkQueueSubmit(queue, 1, &volumeSubmit, VK_NULL_HANDLE);
                vkQueueWaitIdle(queue);

                VkImageViewCreateInfo volumeViewInfo = {};
                volumeViewInfo.sType =
                    VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                volumeViewInfo.image = volumeDummyImage;
                volumeViewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
                volumeViewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
                volumeViewInfo.subresourceRange.aspectMask =
                    VK_IMAGE_ASPECT_COLOR_BIT;
                volumeViewInfo.subresourceRange.levelCount = 1;
                volumeViewInfo.subresourceRange.layerCount = 1;
                if(vkCreateImageView(device, &volumeViewInfo, nullptr,
                                     &g_R.dummyVolumeView) == VK_SUCCESS)
                {
                    g_R.dummyVolumeImage = volumeDummyImage;
                    g_R.dummyVolumeMemory = volumeDummyMemory;
                }
            }
        }
        if(g_R.dummyVolumeView == VK_NULL_HANDLE)
        {
            if(volumeDummyImage != VK_NULL_HANDLE)
            {
                vkDestroyImage(device, volumeDummyImage, nullptr);
            }
            if(volumeDummyMemory != VK_NULL_HANDLE)
            {
                vkFreeMemory(device, volumeDummyMemory, nullptr);
            }
            printf("VULKAN| white volume dummy unavailable; unbound volume "
                   "stages will sample black\n");
        }
    }

    // Pipelines declare a depth-stencil attachment unconditionally, so the main
    // target gets its depth image even when nothing depth-tests yet.
    if(!CreateDepthAttachment(g_R.width, g_R.height, &g_R.mainDepthImage,
                              &g_R.mainDepthMemory, &g_R.mainDepthView, &g_R.mainSampledDepth))
    {
        printf("VULKAN| renderer main depth attachment failed\n");
        RendererShutdown();
        return false;
    }

    printf("VULKAN| renderer ready: target %ux%u B8G8R8A8\n", g_R.width,
           g_R.height);
    return true;
}

void RendererShutdown()
{
    RendererLockScope rendererLock;
    g_R.readbackImage = VK_NULL_HANDLE;
    if(g_R.device == VK_NULL_HANDLE)
    {
        g_R = {};
        return;
    }
    vkDeviceWaitIdle(g_R.device);
    if(profile.queries)
    {
        vkDestroyQueryPool(g_R.device, profile.queries, nullptr);
    }
    profile = {};
    for(auto& sampler : g_R.samplers)
    {
        vkDestroySampler(g_R.device, sampler.second, nullptr);
    }
    g_R.samplers.clear();
    if(g_R.dummyView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.dummyView, nullptr);
        g_R.dummyView = VK_NULL_HANDLE;
    }
    if(g_R.dummyImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, g_R.dummyImage, nullptr);
        g_R.dummyImage = VK_NULL_HANDLE;
    }
    if(g_R.dummyMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.dummyMemory, nullptr);
        g_R.dummyMemory = VK_NULL_HANDLE;
    }
    if(g_R.dummyCubeView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.dummyCubeView, nullptr);
        g_R.dummyCubeView = VK_NULL_HANDLE;
    }
    if(g_R.dummyCubeImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, g_R.dummyCubeImage, nullptr);
        g_R.dummyCubeImage = VK_NULL_HANDLE;
    }
    if(g_R.dummyCubeMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.dummyCubeMemory, nullptr);
        g_R.dummyCubeMemory = VK_NULL_HANDLE;
    }
    if(g_R.dummyVolumeView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.dummyVolumeView, nullptr);
        g_R.dummyVolumeView = VK_NULL_HANDLE;
    }
    if(g_R.dummyVolumeImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, g_R.dummyVolumeImage, nullptr);
        g_R.dummyVolumeImage = VK_NULL_HANDLE;
    }
    if(g_R.dummyVolumeMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.dummyVolumeMemory, nullptr);
        g_R.dummyVolumeMemory = VK_NULL_HANDLE;
    }
    ReleaseTextureStaging();
    g_R.triedLargerStaging = false;
    g_R.pendingPixels = {};
    for(unsigned int i = 0; i < kMaxTextures; ++i)
    {
        DestroyTextureEntry(&g_R.textures[i]);
    }
    DestroyTextureEntry(&g_R.overlayTexture);
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        DestroyRenderTargetEntry(g_R.rtTargets[i]);
    }
    g_R.rtTargetCount = 0;
    g_R.rtCurrent = -1;
    if(g_R.mainSampledDepth != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.mainSampledDepth, nullptr);
        g_R.mainSampledDepth = VK_NULL_HANDLE;
    }
    if(g_R.mainDepthView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.mainDepthView, nullptr);
        g_R.mainDepthView = VK_NULL_HANDLE;
    }
    if(g_R.mainDepthImage != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, g_R.mainDepthImage, nullptr);
        g_R.mainDepthImage = VK_NULL_HANDLE;
    }
    if(g_R.mainDepthMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.mainDepthMemory, nullptr);
        g_R.mainDepthMemory = VK_NULL_HANDLE;
    }
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
        g_R.stageOverrideKey[stage] = nullptr;
        g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    }
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        g_R.stageTexture[stage] = nullptr;
    }
    if(g_R.descriptorPool != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(g_R.device, g_R.descriptorPool, nullptr);
        g_R.descriptorPool = VK_NULL_HANDLE;
    }
    if(g_R.descriptorLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(g_R.device, g_R.descriptorLayout,
                                     nullptr);
        g_R.descriptorLayout = VK_NULL_HANDLE;
    }
    if(g_R.combinerMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.combinerMemory);
        g_R.combinerMapped = nullptr;
    }
    if(g_R.combinerBuffer != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.combinerBuffer, nullptr);
        g_R.combinerBuffer = VK_NULL_HANDLE;
    }
    if(g_R.combinerMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.combinerMemory, nullptr);
        g_R.combinerMemory = VK_NULL_HANDLE;
    }
    for(auto& entry : g_R.pipelines)
    {
        vkDestroyPipeline(g_R.device, entry.second, nullptr);
    }
    g_R.pipelines.clear();
    if(g_R.pipelineLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(g_R.device, g_R.pipelineLayout, nullptr);
        g_R.pipelineLayout = VK_NULL_HANDLE;
    }
    if(g_R.vertexShader != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(g_R.device, g_R.vertexShader, nullptr);
        g_R.vertexShader = VK_NULL_HANDLE;
    }
    if(g_R.fragmentShader != VK_NULL_HANDLE)
    {
        vkDestroyShaderModule(g_R.device, g_R.fragmentShader, nullptr);
        g_R.fragmentShader = VK_NULL_HANDLE;
    }
    if(g_R.vertexMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.vertexStagingMemory);
        g_R.vertexMapped = nullptr;
    }
    if(g_R.vertexStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.vertexStaging, nullptr);
        g_R.vertexStaging = VK_NULL_HANDLE;
    }
    if(g_R.vertexStagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.vertexStagingMemory, nullptr);
        g_R.vertexStagingMemory = VK_NULL_HANDLE;
    }
    g_R.vertexStagingSize = 0;
    if(g_R.indexMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.indexStagingMemory);
        g_R.indexMapped = nullptr;
    }
    if(g_R.indexStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.indexStaging, nullptr);
        g_R.indexStaging = VK_NULL_HANDLE;
    }
    if(g_R.indexStagingMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.indexStagingMemory, nullptr);
        g_R.indexStagingMemory = VK_NULL_HANDLE;
    }
    g_R.indexStagingSize = 0;
    if(g_R.readbackMapped != nullptr)
    {
        vkUnmapMemory(g_R.device, g_R.readbackMemory);
        g_R.readbackMapped = nullptr;
    }
    if(g_R.readbackStaging != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(g_R.device, g_R.readbackStaging, nullptr);
        g_R.readbackStaging = VK_NULL_HANDLE;
    }
    if(g_R.readbackMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.readbackMemory, nullptr);
        g_R.readbackMemory = VK_NULL_HANDLE;
    }
    if(g_R.batchComplete != VK_NULL_HANDLE)
    {
        vkDestroyFence(g_R.device, g_R.batchComplete, nullptr);
        g_R.batchComplete = VK_NULL_HANDLE;
    }
    if(g_R.commandPool != VK_NULL_HANDLE)
    {
        vkDestroyCommandPool(g_R.device, g_R.commandPool, nullptr);
        g_R.commandPool = VK_NULL_HANDLE;
        g_R.commandBuffer = VK_NULL_HANDLE;
    }
    if(g_R.targetView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(g_R.device, g_R.targetView, nullptr);
        g_R.targetView = VK_NULL_HANDLE;
    }
    if(g_R.target != VK_NULL_HANDLE)
    {
        vkDestroyImage(g_R.device, g_R.target, nullptr);
        g_R.target = VK_NULL_HANDLE;
    }
    if(g_R.targetMemory != VK_NULL_HANDLE)
    {
        vkFreeMemory(g_R.device, g_R.targetMemory, nullptr);
        g_R.targetMemory = VK_NULL_HANDLE;
    }
    g_R.valid = false;
    g_R.frameOpen = false;
    g_R.renderingActive = false;
}

bool RendererValid()
{
    return g_R.valid;
}

void RendererSetViewport(float x, float y, float width, float height)
{
    RendererLockScope rendererLock;
    g_R.viewport[0] = x;
    g_R.viewport[1] = y;
    g_R.viewport[2] = width != 0.0f ? width : static_cast<float>(g_R.width);
    g_R.viewport[3] = height != 0.0f ? height : static_cast<float>(g_R.height);
}

// A rectangular clear at its call position: any whole-target clear still
// deferred is materialized first, then the rectangles are cleared inside a
// rendering instance that keeps the current content. Rectangles are target
// pixels with x2 and y2 exclusive, clipped to the live viewport rectangle
// (the Clear contract) and to the target.
static bool ClearRectangles(unsigned int flags, unsigned int color, float z,
                            unsigned int stencil, const int* rects,
                            unsigned int rectCount)
{
    FlushPendingClears();
    const RTEntry* current =
        g_R.rtCurrent >= 0 ? &g_R.rtTargets[g_R.rtCurrent] : nullptr;
    const unsigned int targetWidth =
        current != nullptr ? current->width : g_R.width;
    const unsigned int targetHeight =
        current != nullptr ? current->height : g_R.height;
    const bool clearColor = (flags & 0x1u) != 0;
    const bool clearDepth = (flags & 0x6u) != 0 &&
                            (current != nullptr ? current->depthImage
                                                : g_R.mainDepthImage) !=
                                VK_NULL_HANDLE;
    if(!clearColor && !clearDepth)
    {
        return true;
    }

    VkClearAttachment attachments[2] = {};
    unsigned int attachmentCount = 0;
    if(clearColor)
    {
        attachments[attachmentCount].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        attachments[attachmentCount].clearValue.color.float32[0] =
            static_cast<float>((color >> 16) & 0xFF) / 255.0f;
        attachments[attachmentCount].clearValue.color.float32[1] =
            static_cast<float>((color >> 8) & 0xFF) / 255.0f;
        attachments[attachmentCount].clearValue.color.float32[2] =
            static_cast<float>(color & 0xFF) / 255.0f;
        attachments[attachmentCount].clearValue.color.float32[3] =
            static_cast<float>((color >> 24) & 0xFF) / 255.0f;
        ++attachmentCount;
    }
    if(clearDepth)
    {
        attachments[attachmentCount].aspectMask =
            ((flags & 2u) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) |
            ((flags & 4u) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
        attachments[attachmentCount].clearValue.depthStencil.depth = z;
        attachments[attachmentCount].clearValue.depthStencil.stencil = stencil;
        ++attachmentCount;
    }

    const float clipX1 = (std::max)(0.0f, g_R.viewport[0]);
    const float clipY1 = (std::max)(0.0f, g_R.viewport[1]);
    const float clipX2 =
        (std::min)(static_cast<float>(targetWidth),
                   g_R.viewport[0] + g_R.viewport[2]);
    const float clipY2 =
        (std::min)(static_cast<float>(targetHeight),
                   g_R.viewport[1] + g_R.viewport[3]);
    constexpr unsigned int kRectChunk = 64;
    VkClearRect chunk[kRectChunk];
    unsigned int chunkCount = 0;
    bool any = false;
    const auto flushChunk = [&]()
    {
        if(chunkCount != 0)
        {
            vkCmdClearAttachments(g_R.commandBuffer, attachmentCount,
                                  attachments, chunkCount, chunk);
            chunkCount = 0;
        }
    };

    VkRenderingAttachmentInfo attachment = {};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = current != nullptr ? current->view : g_R.targetView;
    attachment.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depthAttachment = {};
    depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depthAttachment.imageView = current != nullptr
                                    ? current->depthView
                                    : g_R.mainDepthView;
    depthAttachment.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea.extent = { targetWidth, targetHeight };
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    rendering.pDepthAttachment =
        depthAttachment.imageView != VK_NULL_HANDLE ? &depthAttachment : nullptr;
    rendering.pStencilAttachment = rendering.pDepthAttachment;
    BarrierAfterTargetWrite();
    vkCmdBeginRendering(g_R.commandBuffer, &rendering);
    for(unsigned int index = 0; index < rectCount; ++index)
    {
        const int x1 = static_cast<int>(
            (std::max)(clipX1, static_cast<float>(rects[index * 4])));
        const int y1 = static_cast<int>(
            (std::max)(clipY1, static_cast<float>(rects[index * 4 + 1])));
        const int x2 = static_cast<int>(
            (std::min)(clipX2, static_cast<float>(rects[index * 4 + 2])));
        const int y2 = static_cast<int>(
            (std::min)(clipY2, static_cast<float>(rects[index * 4 + 3])));
        if(x2 <= x1 || y2 <= y1)
        {
            continue;
        }
        chunk[chunkCount].rect.offset = { x1, y1 };
        chunk[chunkCount].rect.extent = {
            static_cast<std::uint32_t>(x2 - x1),
            static_cast<std::uint32_t>(y2 - y1)
        };
        chunk[chunkCount].baseArrayLayer = 0;
        chunk[chunkCount].layerCount = 1;
        ++chunkCount;
        any = true;
        if(chunkCount == kRectChunk)
        {
            flushChunk();
        }
    }
    flushChunk();
    vkCmdEndRendering(g_R.commandBuffer);
    if(any)
    {
        g_R.gpuWroteTarget = true;
    }
    return true;
}

bool RendererClear(unsigned int flags, unsigned int color, float z,
                   unsigned int stencil, const int* rects,
                   unsigned int rectCount)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || flags == 0)
    {
        return false;
    }
    if(!OpenFrame())
    {
        g_R.valid = false;
        return false;
    }
    CloseRendering();
    // CXBX_VK_DRAW_TRACE=1: every clear with its flags, depth value and
    // rectangle count.
    if(VkDrawTraceEnabled())
    {
        printf("VKCLEAR| flags=%u color=%08X z=%.6f stencil=%u rects=%u\n",
               flags, color, z, stencil, rectCount);
    }
    if(rectCount != 0 && rects != nullptr)
    {
        return ClearRectangles(flags, color, z, stencil, rects, rectCount);
    }

    // PC D3DCLEAR flag subset: bit 0 = target, bit 1 = z, bit 2 = stencil.
    // X_D3DCOLOR 0xAARRGGBB into RGBA channel order: VkClearColorValue
    // components are channel roles (R, G, B, A), not format byte order. The
    // clears ride on the next rendering instance's loadOp so they cannot be
    // lost against the draw batch or reordered ahead of a submit.
    if((flags & 0x1) != 0)
    {
        g_R.pendingClear[0] = static_cast<float>((color >> 16) & 0xFF) / 255.0f;
        g_R.pendingClear[1] = static_cast<float>((color >> 8) & 0xFF) / 255.0f;
        g_R.pendingClear[2] = static_cast<float>(color & 0xFF) / 255.0f;
        g_R.pendingClear[3] = static_cast<float>((color >> 24) & 0xFF) / 255.0f;
        g_R.hasPendingClear = true;
    }
    if((flags & 0x2) != 0)
    {
        g_R.pendingClearZ = z;
        g_R.hasPendingClearZ = true;
    }
    if((flags & 0x4u) != 0)
    {
        g_R.pendingClearStencil = stencil;
        g_R.hasPendingClearStencil = true;
    }
    return true;
}

// Stores d3d8 depth-test state (type: 0 = ZEnable, 1 = ZWriteEnable,
// 2 = ZFUNC with the host D3DCMPFUNC value).
void RendererSetDepthState(unsigned int type, unsigned int value)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return;
    }
    switch(type)
    {
        case 0:
            g_R.depthEnable = value != 0;
            break;
        case 1:
            g_R.depthWrite = value != 0;
            break;
        case 2:
            g_R.depthFunc = value;
            break;
        default:
            break;
    }
}

void RendererSetRasterState(unsigned int state, unsigned int value)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return;
    }
    switch(state)
    {
        case 29: g_R.specularEnabled = value != 0; break; // D3DRS_SPECULARENABLE
        case 60: g_R.textureFactor = value; break; // D3DRS_TEXTUREFACTOR
        case 15: g_R.alphaTest = value != 0; break;
        case 19: g_R.sourceBlend = value; break;
        case 20: g_R.destinationBlend = value; break;
        case 22: g_R.cullMode = value; break;
        case 24: g_R.alphaRef = value & 255u; break;
        case 25: g_R.alphaFunc = value; break;
        case 27: g_R.blendEnable = value != 0; break;
        // D3DSTENCILOP and D3DCMPFUNC both start at one, in Vulkan order.
        case 52: g_R.stencil.enabled = value != 0; break;
        case 53: g_R.stencil.face.failOp = static_cast<VkStencilOp>((value - 1u) & 7u); break;
        case 54: g_R.stencil.face.depthFailOp = static_cast<VkStencilOp>((value - 1u) & 7u); break;
        case 55: g_R.stencil.face.passOp = static_cast<VkStencilOp>((value - 1u) & 7u); break;
        case 56: g_R.stencil.face.compareOp = static_cast<VkCompareOp>((value - 1u) & 7u); break;
        case 57: g_R.stencil.face.reference = value & 255u; break;
        case 58: g_R.stencil.face.compareMask = value & 255u; break;
        case 59: g_R.stencil.face.writeMask = value & 255u; break;
        case 168: g_R.colorWriteMask = value & 15u; break;
        case 171: g_R.blendOp = value; break;
        // D3DRS_BLENDCOLOR (0xAARRGGBB), the constant of the constant blend
        // factors (14..17).
        case 72:
            g_R.blendColor[0] = static_cast<float>((value >> 16) & 0xFF) / 255.0f;
            g_R.blendColor[1] = static_cast<float>((value >> 8) & 0xFF) / 255.0f;
            g_R.blendColor[2] = static_cast<float>(value & 0xFF) / 255.0f;
            g_R.blendColor[3] = static_cast<float>((value >> 24) & 0xFF) / 255.0f;
            break;
        default: break;
    }
}

// Linear textures use texel coordinates even with wrapping enabled.
// For render targets without layout metadata retain the clamp heuristic.
// The single fixed-function UV set is broadcast to all active stages.
static unsigned int TexelCoordinateMask(const void* data, VkDeviceSize bytes,
                                        unsigned int stride, unsigned int texCoordOffset,
                                        unsigned int texCoordSets)
{
    if(texCoordSets != 0 || texCoordOffset > stride - 8)
    {
        return 0;
    }
    unsigned int mask = 0;
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        const auto clamps = [](unsigned int mode)
        {
            return mode == 3 || mode == 5; // CLAMP or Xbox CLAMPTOEDGE
        };
        const auto* texture = g_R.stageTexture[stage];
        if((texture && texture->linearLayout) ||
           (g_R.stageOverrideView[stage] != VK_NULL_HANDLE &&
            clamps(g_R.stageAddressU[stage]) && clamps(g_R.stageAddressV[stage])))
        {
            mask |= 1u << stage;
        }
    }
    if(mask != 0)
    {
        const auto* vertices = static_cast<const std::uint8_t*>(data);
        for(VkDeviceSize offset = texCoordOffset; offset + 8 <= bytes; offset += stride)
        {
            float uv[2];
            std::memcpy(uv, vertices + offset, sizeof(uv));
            if(uv[0] > 1.0f || uv[1] > 1.0f)
            {
                return mask;
            }
        }
    }
    return 0;
}

// A null staging offset copies the main target directly on the GPU.
static void RecordTextureCopy(RendererTexture* entry, const VkDeviceSize* stagingOffset)
{
    const auto width = entry->width;
    const auto height = entry->height;
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = entry->uploaded ? VK_ACCESS_SHADER_READ_BIT : 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = entry->uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                      : VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = entry->image;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer,
                         entry->uploaded ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                         : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);
    if(stagingOffset)
    {
        VkBufferImageCopy region = {};
        region.bufferOffset = *stagingOffset;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { width, height, 1 };
        vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging, entry->image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    else
    {
        VkImageCopy region{};
        region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.srcSubresource.layerCount = 1;
        region.dstSubresource = region.srcSubresource;
        region.extent = { width, height, 1 };
        vkCmdCopyImage(g_R.commandBuffer, g_R.target, VK_IMAGE_LAYOUT_GENERAL,
                       entry->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    VkImageMemoryBarrier toShader = toDst;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // After a snapshot, also order the main image read before its next
    // clear or color attachment write. The source remains in GENERAL.
    VkPipelineStageFlags next = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if(!stagingOffset)
        next |= VkPipelineStageFlags{ VK_PIPELINE_STAGE_TRANSFER_BIT } |
                VkPipelineStageFlags{ VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         next, 0, 0, nullptr,
                         0, nullptr, 1, &toShader);
}
static bool UploadTexture2D(RendererTexture* entry, const void* uploadPixels,
                            unsigned int uploadPitch, unsigned int bytesPerPixel,
                            const unsigned long* linearPalette = nullptr)
{
    const auto width = entry->width;
    const auto height = entry->height;
    // Tight row copy into the upload staging ring, then buffer->image. The
    // copies execute at submit, so every upload recorded in one frame needs
    // its own staging range (reusing offset 0 would hand each earlier
    // texture the last texture's pixels). A full ring submits and drains
    // the batch first, then grows between submits.
    const VkDeviceSize uploadBytes =
        static_cast<VkDeviceSize>(width) * height * bytesPerPixel;
    VkDeviceSize uploadOffset =
        (g_R.textureCursor + 15) & ~static_cast<VkDeviceSize>(15);
    if(uploadOffset + uploadBytes > g_R.textureStagingSize)
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        if(profile.enabled && uploadOffset != 0)
        {
            ++profile.costs.drains;
        }
        uploadOffset = 0;
        g_R.textureCursor = 0;
        constexpr VkDeviceSize batchBytes = 16ULL * 1024 * 1024;
        if(!g_R.triedLargerStaging && g_R.textureStagingSize >= batchBytes &&
           g_R.textureStagingSize < 2 * batchBytes)
        {
            g_R.triedLargerStaging = true;
            EnsureTextureStaging(2 * batchBytes);
        }
        if(!EnsureTextureStaging((std::max)(uploadBytes, batchBytes)))
        {
            return false;
        }
    }
    const unsigned tightPitch = width * bytesPerPixel;
    char* uploadBase = static_cast<char*>(g_R.textureMapped) + uploadOffset;
    const auto copyStart = profile.Start();
    if(linearPalette)
    {
        // Decode into the final staging range only after a cache miss.
        const auto* indices = static_cast<const std::uint8_t*>(uploadPixels);
        for(unsigned y = 0; y < height; ++y)
        {
            for(unsigned x = 0; x < width; ++x)
            {
                const auto color = linearPalette[indices[y * uploadPitch + x]];
                std::memcpy(uploadBase + y * tightPitch + x * 4, &color, sizeof(color));
            }
        }
        profile.Stop(profile.costs.decode, copyStart);
    }
    else if(uploadPitch == tightPitch)
    {
        memcpy(uploadBase, uploadPixels, static_cast<size_t>(uploadBytes));
    }
    else
    {
        for(unsigned row = 0; row < height; ++row)
        {
            memcpy(uploadBase + static_cast<size_t>(row) * tightPitch,
                   static_cast<const char*>(uploadPixels) +
                       static_cast<size_t>(row) * uploadPitch,
                   tightPitch);
        }
    }

    profile.Stop(profile.costs.copy, copyStart);
    if(!OpenFrame())
    {
        g_R.valid = false;
        return false;
    }
    // Transfer commands are illegal inside a rendering instance: close the
    // batch's instance first (the next draw reopens it, loading the
    // target). Recording the upload inside one faulted in the NVIDIA ICD
    // (Turok Evolution's first world-load texture bind, ~50 s).
    CloseRendering();
    if(TextureTraceEnabled())
    {
        printf("VULKAN| tex upload key=0x%p %ux%u host format %u at staging "
               "offset %llu\n",
               entry->key, width, height, entry->hostFormat,
               static_cast<unsigned long long>(uploadOffset));
        fflush(stdout);
    }
    RecordTextureCopy(entry, &uploadOffset);
    if(profile.enabled)
    {
        ++profile.costs.uploads;
        profile.costs.bytes += uploadBytes;
        profile.costs.reuploads += entry->lastUploadFrame == profile.frame;
        entry->lastUploadFrame = profile.frame;
    }
    g_R.textureCursor = uploadOffset + uploadBytes;
    return true;
}

static bool FlushTextureUpdate()
{
    auto* entry = g_R.pendingTexture;
    if(entry == nullptr)
    {
        return true;
    }
    // Pending P8 updates are always linear. Copy the palette out of the
    // byte snapshot since an odd-sized level can leave it unaligned.
    const bool indexed = entry->hostFormat == 41;
    const auto pitch = indexed ? entry->width : static_cast<unsigned int>(g_R.pendingPixels.size() / entry->height);
    std::array<unsigned long, 256> colors{};
    if(indexed)
        std::memcpy(colors.data(), g_R.pendingPixels.data() + pitch * entry->height, sizeof(colors));
    if(!UploadTexture2D(entry, g_R.pendingPixels.data(), pitch, indexed ? 4 : pitch / entry->width,
                        indexed ? colors.data() : nullptr))
    {
        return false;
    }
    entry->source.swap(g_R.pendingPixels);
    g_R.pendingTexture = nullptr;
    if(profile.enabled)
    {
        ++profile.costs.changed;
        if(indexed)
        {
            ++profile.costs.indexed;
            profile.costs.paletteChanges += std::memcmp(entry->source.data(), g_R.pendingPixels.data(),
                                                        pitch * entry->height) == 0;
        }
    }
    return true;
}

// Shared recording tail for both draw kinds: validates the vertex layout,
// opens the frame, stages the vertex block, opens the rendering instance,
// and binds pipeline and draw state. Returns true with the staging offset
// of the vertex block in *outOffset.
static bool RecordDrawState(unsigned int primitiveType, unsigned int stride,
                            unsigned int diffuseOffset,
                            unsigned int texCoordOffset, unsigned int texCoordSets,
                            unsigned int fogOffset, unsigned int specularOffset, unsigned int spriteSizeOffset,
                            const void* data, VkDeviceSize bytes,
                            VkDeviceSize* outOffset, const int* clip)
{
    if(stride < 16 || (diffuseOffset != kNoDiffuse && diffuseOffset > stride - 4) ||
       (specularOffset != kNoSpecular && specularOffset > stride - 4) ||
       (fogOffset != kNoFog && fogOffset > stride - 4) ||
       (spriteSizeOffset != kNoSprite && (spriteSizeOffset > stride - 4 || primitiveType != kPointList)))
    {
        if(!g_R.unsupportedLogged)
        {
            g_R.unsupportedLogged = true;
            printf("VULKAN| renderer: unsupported draw layout (stride=%u "
                   "diffuse=%u); draw dropped\n",
                   stride, diffuseOffset);
        }
        return false;
    }

    // Texture staging may submit the batch. Resolve it before computing
    // vertex offsets or binding descriptors for either kind of draw.
    if(g_R.pendingTexture != nullptr)
    {
        // A flush during a bind already runs inside its texture timer.
        ProfileScope timer{ profile.costs.texture };
        if(!FlushTextureUpdate())
        {
            return false;
        }
    }

    // Submit before recording this draw when its descriptor pool is full.
    if(g_R.descriptorSetCount == kMaxDescriptorSets && !SubmitFrame())
    {
        g_R.valid = false;
        return false;
    }
    VkDeviceSize offset = g_R.vertexCursor;
    if(offset + bytes > g_R.vertexStagingSize)
    {
        // Title-scale vertex blocks (pushbuffer draws) exceed the initial
        // budget: submit the recorded batch first so nothing references the
        // old buffer, then grow. Growing mid-frame is otherwise unsafe — a
        // recorded bind would outlive the destroyed buffer.
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        constexpr VkDeviceSize kVertexStagingMax = 16 * 1024 * 1024;
        if(bytes > kVertexStagingMax ||
           !EnsureStaging(bytes < g_R.vertexStagingSize * 2
                              ? g_R.vertexStagingSize * 2
                              : bytes))
        {
            printf("VULKAN| renderer: draw exceeds vertex staging (%llu "
                   "bytes); draw dropped\n",
                   static_cast<unsigned long long>(bytes));
            return false;
        }
        offset = g_R.vertexCursor;
        if(offset + bytes > g_R.vertexStagingSize)
        {
            offset = 0;
            g_R.vertexCursor = 0;
        }
    }
    // Consecutive draws on the dashboard's 2x2 target can lose blended
    // layers on NVIDIA even when the combiner stays unchanged. End the
    // instance so BarrierAfterTargetWrite orders the next attachment load.
    if(g_R.renderingActive && g_R.rtCurrent >= 0 && g_R.useCombiner)
    {
        const auto& target = g_R.rtTargets[g_R.rtCurrent];
        if(target.width == 2 * g_R.width && target.height == 2 * g_R.height)
        {
            CloseRendering();
        }
    }
    // Either staging growth or the shader ring may submit the prior batch.
    // Reopen recording and allocate vertices only after both are ready.
    if(!PrepareCombinerSnapshot() || !OpenFrame())
    {
        g_R.valid = false;
        return false;
    }
    offset = g_R.vertexCursor;
    memcpy(static_cast<char*>(g_R.vertexMapped) + offset, data,
           static_cast<size_t>(bytes));
    g_R.vertexCursor = offset + bytes;
    const RTEntry* current =
        g_R.rtCurrent >= 0 ? &g_R.rtTargets[g_R.rtCurrent] : nullptr;
    const unsigned int targetWidth = current ? current->width : g_R.width;
    const unsigned int targetHeight = current ? current->height : g_R.height;
    if(!g_R.renderingActive)
    {
        // What this instance's load operations do, kept for the trace below
        // (the flags are consumed while the attachments are filled).
        const bool clearColor = g_R.hasPendingClear;
        const bool clearDepth = g_R.hasPendingClearZ;
        VkRenderingAttachmentInfo attachment = {};
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        attachment.imageView = current != nullptr ? current->view
                                                  : g_R.targetView;
        attachment.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        attachment.loadOp = g_R.hasPendingClear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if(g_R.hasPendingClear)
        {
            memcpy(attachment.clearValue.color.float32, g_R.pendingClear,
                   sizeof(g_R.pendingClear));
            g_R.hasPendingClear = false;
        }
        VkRenderingInfo rendering = {};
        rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        rendering.renderArea.extent = { targetWidth, targetHeight };
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &attachment;
        // Every target carries a size-matched depth attachment (cleared to
        // the far plane at creation), so it is always declared.
        VkRenderingAttachmentInfo depthAttachment = {};
        depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView = current != nullptr
                                        ? current->depthView
                                        : g_R.mainDepthView;
        depthAttachment.imageLayout =
            VK_IMAGE_LAYOUT_GENERAL;
        depthAttachment.loadOp = g_R.hasPendingClearZ
                                     ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                     : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.clearValue.depthStencil.depth = g_R.pendingClearZ;
        depthAttachment.clearValue.depthStencil.stencil =
            g_R.pendingClearStencil;
        if(g_R.hasPendingClearZ)
        {
            g_R.hasPendingClearZ = false;
        }
        rendering.pDepthAttachment = &depthAttachment;
        VkRenderingAttachmentInfo stencilAttachment = depthAttachment;
        stencilAttachment.loadOp = g_R.hasPendingClearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                              : VK_ATTACHMENT_LOAD_OP_LOAD;
        rendering.pStencilAttachment = &stencilAttachment;
        g_R.hasPendingClearStencil = false;
        if(VkDrawTraceEnabled())
        {
            printf("VKOPEN| rendering open target=%ux%u colorLoad=%s "
                   "depthLoad=%s clearZ=%.6f\n",
                   targetWidth, targetHeight,
                   clearColor ? "CLEAR" : "LOAD",
                   clearDepth ? "CLEAR" : "LOAD", g_R.pendingClearZ);
        }
        BarrierAfterTargetWrite();
        vkCmdBeginRendering(g_R.commandBuffer, &rendering);
        g_R.renderingActive = true;
    }

    VkPipeline pipeline = PipelineFor(primitiveType, stride, diffuseOffset,
                                      texCoordOffset, texCoordSets, fogOffset, specularOffset, spriteSizeOffset);
    if(pipeline == VK_NULL_HANDLE)
    {
        return false;
    }
    vkCmdBindPipeline(g_R.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipeline);
    VkViewport viewport = { g_R.viewport[0], g_R.viewport[1], g_R.viewport[2],
                            g_R.viewport[3], 0.0f, 1.0f };
    VkRect2D scissor = { { 0, 0 }, { targetWidth, targetHeight } };
    if(clip)
    {
        const auto x = std::clamp(clip[0], 0, static_cast<int>(targetWidth));
        const auto y = std::clamp(clip[1], 0, static_cast<int>(targetHeight));
        const auto right = std::clamp(clip[2], x, static_cast<int>(targetWidth));
        const auto bottom = std::clamp(clip[3], y, static_cast<int>(targetHeight));
        scissor = { { x, y }, { unsigned(right - x), unsigned(bottom - y) } };
    }
    vkCmdSetViewport(g_R.commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(g_R.commandBuffer, 0, 1, &scissor);
    // d3d8 D3DRS_BLENDCOLOR for the constant blend factors.
    vkCmdSetBlendConstants(g_R.commandBuffer, g_R.blendColor);
    // d3d8 depth state: ZEnable / ZWriteEnable / ZFUNC. The d3d8 compare
    // enumeration is VkCompareOp shifted by one (NEVER = 1 vs 0).
    vkCmdSetStencilTestEnable(g_R.commandBuffer, g_R.stencil.enabled ? VK_TRUE : VK_FALSE);
    const auto& face = g_R.stencil.face;
    constexpr auto both = VK_STENCIL_FACE_FRONT_AND_BACK;
    vkCmdSetStencilOp(g_R.commandBuffer, both, face.failOp, face.passOp,
                      face.depthFailOp, face.compareOp);
    vkCmdSetStencilCompareMask(g_R.commandBuffer, both, face.compareMask);
    vkCmdSetStencilWriteMask(g_R.commandBuffer, both, face.writeMask);
    vkCmdSetStencilReference(g_R.commandBuffer, both, face.reference);
    vkCmdSetDepthTestEnable(g_R.commandBuffer,
                            g_R.depthEnable ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthWriteEnable(g_R.commandBuffer,
                             g_R.depthWrite ? VK_TRUE : VK_FALSE);
    vkCmdSetDepthCompareOp(
        g_R.commandBuffer,
        static_cast<VkCompareOp>(g_R.depthFunc >= 1 && g_R.depthFunc <= 8
                                     ? g_R.depthFunc - 1
                                     : 3 /* LESS_OR_EQUAL */));
    vkCmdPushConstants(g_R.commandBuffer, g_R.pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, 16, g_R.viewport);
    const std::uint32_t texCoordSetsPush = texCoordSets;
    vkCmdPushConstants(g_R.commandBuffer, g_R.pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT, 96, 4, &texCoordSetsPush);
    const std::uint32_t attributeBits = (fogOffset != kNoFog ? 1u : 0u) |
                                        (specularOffset != kNoSpecular ? 2u : 0u) |
                                        (diffuseOffset != kNoDiffuse ? 4u : 0u) |
                                        (spriteSizeOffset != kNoSprite && g_R.largePoints ? 8u : 0u);
    vkCmdPushConstants(g_R.commandBuffer, g_R.pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT, 100, 4, &attributeBits);

    // Fresh descriptor set per draw (pool resets after each frame submit):
    // the four stage textures plus the combiner-config UBO slot.
    VkDescriptorSetAllocateInfo allocateInfo = {};
    allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocateInfo.descriptorPool = g_R.descriptorPool;
    allocateInfo.descriptorSetCount = 1;
    allocateInfo.pSetLayouts = &g_R.descriptorLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if(vkAllocateDescriptorSets(g_R.device, &allocateInfo, &set) != VK_SUCCESS)
    {
        printf("VULKAN| descriptor set allocation failed\n");
        return false;
    }
    ++g_R.descriptorSetCount;
    VkDescriptorImageInfo imageInfos[4] = {};
    VkDescriptorImageInfo cubeInfos[4] = {};
    VkDescriptorImageInfo volumeInfos[4] = {};
    VkDescriptorBufferInfo bufferInfo = {};
    VkWriteDescriptorSet writes[7] = {};
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        RendererTexture* texture = g_R.stageTexture[stage];
        imageInfos[stage].sampler = SamplerFor(stage);
        // Cube and volume entries route to their own bindings through the
        // stage masks; the 2D binding never samples them, so it keeps the
        // 2D dummy (a CUBE/3D view here would mismatch the sampler2D type).
        imageInfos[stage].imageView =
            g_R.stageDepthView[stage] != VK_NULL_HANDLE
                ? g_R.stageDepthView[stage]
            : g_R.stageOverrideView[stage] != VK_NULL_HANDLE
                ? g_R.stageOverrideView[stage]
                : (texture != nullptr && !texture->cube && !texture->volume
                       ? texture->view
                       : g_R.dummyView);
        imageInfos[stage].imageLayout =
            g_R.stageDepthView[stage] != VK_NULL_HANDLE
                ? VK_IMAGE_LAYOUT_GENERAL
            : g_R.stageOverrideView[stage] != VK_NULL_HANDLE
                ? VK_IMAGE_LAYOUT_GENERAL
                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        writes[stage].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[stage].dstSet = set;
        writes[stage].dstBinding = 0;
        writes[stage].dstArrayElement = stage;
        writes[stage].descriptorCount = 1;
        writes[stage].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[stage].pImageInfo = &imageInfos[stage];

        // Cube samplers: one binding-wide write below covers all four
        // slots; stages without a bound cube entry sample the white dummy.
        cubeInfos[stage].sampler = SamplerFor(stage);
        cubeInfos[stage].imageView =
            texture != nullptr && texture->cube
                ? texture->view
                : g_R.dummyCubeView;
        cubeInfos[stage].imageLayout =
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        volumeInfos[stage].sampler = SamplerFor(stage);
        volumeInfos[stage].imageView =
            texture != nullptr && texture->volume
                ? texture->view
                : g_R.dummyVolumeView;
        volumeInfos[stage].imageLayout =
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    bufferInfo.buffer = g_R.combinerBuffer;
    bufferInfo.offset = 0;
    bufferInfo.range = kCombinerSlotSize;
    writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[4].dstSet = set;
    writes[4].dstBinding = 1;
    writes[4].descriptorCount = 1;
    writes[4].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    writes[4].pBufferInfo = &bufferInfo;
    // One binding-wide write for the four cube-sampler slots.
    writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[5].dstSet = set;
    writes[5].dstBinding = 2;
    writes[5].dstArrayElement = 0;
    writes[5].descriptorCount = 4;
    writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[5].pImageInfo = cubeInfos;
    // And one for the four volume-sampler slots.
    writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[6].dstSet = set;
    writes[6].dstBinding = 3;
    writes[6].dstArrayElement = 0;
    writes[6].descriptorCount = 4;
    writes[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[6].pImageInfo = volumeInfos;
    vkUpdateDescriptorSets(g_R.device, 7, writes, 0, nullptr);
    const uint32_t combinerDynamicOffset =
        static_cast<uint32_t>(g_R.combinerActiveSlot * kCombinerSlotSize);
    vkCmdBindDescriptorSets(g_R.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            g_R.pipelineLayout, 0, 1, &set, 1,
                            &combinerDynamicOffset);

    std::uint32_t stageConstants[20] = {};
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        stageConstants[stage * 4 + 0] = g_R.stageColor[stage].Packed();
        stageConstants[stage * 4 + 1] = g_R.stageAlpha[stage].Packed();
    }
    stageConstants[2] = g_R.textureFactor;
    // Point sprites use the Xbox stage 3 sampler and generated coordinates.
    stageConstants[3] = (spriteSizeOffset != kNoSprite ? 1u : 0u) | (g_R.specularEnabled ? 2u : 0u);
    stageConstants[16] = g_R.useCombiner ? 1u : 0u;
    stageConstants[17] = g_R.alphaTest ? g_R.alphaFunc : 8u;
    stageConstants[18] = g_R.alphaRef;
    // extra.w packs the stage texture modes: bits 0..3 cube sampling,
    // bits 4..7 shadow-map sampling, bits 8..10 the D3DRS_SHADOWFUNC
    // comparison, bits 11..14 volume sampling, 15..18 texel coordinates,
    // and two bits per stage at 19..26 for the shadow reference range.
    unsigned int shadowMask = 0;
    unsigned int shadowRanges = 0;
    unsigned int texels = TexelCoordinateMask(data, bytes, stride, texCoordOffset, texCoordSets);
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        if(g_R.stageDepthView[stage] != VK_NULL_HANDLE)
        {
            shadowMask |= 1u << stage;
            const auto sampling = g_R.stageShadow[stage];
            shadowRanges |= static_cast<unsigned int>(sampling.depth) << (2u * stage);
            if(sampling.texelCoordinates)
            {
                texels |= 1u << stage;
            }
        }
    }
    stageConstants[19] = g_R.stageCubeMask | (shadowMask << 4u) |
                         ((g_R.shadowFunc & 7u) << 8u) |
                         ((g_R.stageVolumeMask & 0xFu) << 11u) |
                         (texels << 15u) | (shadowRanges << 19u);
    // The vertex range [0,100] overlaps these bytes, so the call's
    // stageFlags must include the vertex stage as well.
    vkCmdPushConstants(g_R.commandBuffer, g_R.pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       16, 80, stageConstants);
    vkCmdBindVertexBuffers(g_R.commandBuffer, 0, 1, &g_R.vertexStaging,
                           &offset);
    *outOffset = offset;
    return true;
}

bool RendererDrawUP(unsigned int primitiveType, unsigned int primitiveCount,
                    const void* data, unsigned int stride,
                    unsigned int diffuseOffset, unsigned int texCoordOffset,
                    unsigned int texCoordSets, unsigned int fogOffset, unsigned int specularOffset, unsigned int spriteSizeOffset,
                    const int* clip)
{
    RendererLockScope rendererLock;
    ProfileScope timer{ profile.costs.draw };
    if(!g_R.valid || data == nullptr || primitiveCount == 0 || stride == 0)
    {
        return false;
    }
    // DrawPrimitiveUP semantics: primitive count -> vertex count.
    unsigned int vertexCount = 0;
    switch(primitiveType)
    {
        case kPointList:
            vertexCount = primitiveCount;
            break;
        case kLineList:
            vertexCount = primitiveCount * 2;
            break;
        case kLineStrip:
            vertexCount = primitiveCount + 1;
            break;
        case kTriangleList:
            vertexCount = primitiveCount * 3;
            break;
        case kTriangleStrip:
        case kTriangleFan:
            vertexCount = primitiveCount + 2;
            break;
        default:
            return false;
    }
    VkDeviceSize offset = 0;
    if(!RecordDrawState(primitiveType, stride, diffuseOffset, texCoordOffset,
                        texCoordSets, fogOffset, specularOffset, spriteSizeOffset, data,
                        static_cast<VkDeviceSize>(stride) * vertexCount,
                        &offset, clip))
    {
        return false;
    }
    // CXBX_VK_DRAW_TRACE=1: first draws of every frame with the live raster
    // state the pipeline was bound under (bring-up diagnostics; the CPU
    // fallback's VSH| records carry the pre-backend side of the same draws).
    if(VkDrawTraceEnabled() && s_VkDrawTraceThisFrame < 8)
    {
        ++s_VkDrawTraceThisFrame;
        // The blend constants packed 0xAARRGGBB, like a D3DCOLOR.
        const auto channel = [](float value)
        {
            return static_cast<unsigned int>(value * 255.0f + 0.5f);
        };
        const unsigned int blendColor = (channel(g_R.blendColor[3]) << 24) |
                                        (channel(g_R.blendColor[0]) << 16) |
                                        (channel(g_R.blendColor[1]) << 8) |
                                        channel(g_R.blendColor[2]);
        printf("VKDRAW| draw=%u prim=%u vcount=%u vp=%.1f,%.1f,%.1f,%.1f "
               "z=%u/%u/%u cull=%u alpha=%u/%u/%u blend=%u/%u/%u op=%u bc=%08X "
               "cw=%u comb=%u "
               "tex0=%p tss0=%u,%u,%u sets=%u fog=%u stride=%u diff=%u tc=%u "
               "wrapU=%u wrapV=%u alpha0=%u,%u,%u tss1=%u,%u,%u alpha1=%u,%u,%u\n",
               s_VkDrawTraceThisFrame - 1, primitiveType, vertexCount,
               g_R.viewport[0], g_R.viewport[1], g_R.viewport[2],
               g_R.viewport[3], g_R.depthEnable ? 1u : 0u,
               g_R.depthWrite ? 1u : 0u, g_R.depthFunc, g_R.cullMode,
               g_R.alphaTest ? 1u : 0u, g_R.alphaFunc, g_R.alphaRef,
               g_R.blendEnable ? 1u : 0u, g_R.sourceBlend,
               g_R.destinationBlend, g_R.blendOp, blendColor,
               g_R.colorWriteMask,
               g_R.useCombiner ? 1u : 0u,
               static_cast<void*>(g_R.stageTexture[0] != nullptr
                                      ? g_R.stageTexture[0]->key
                                      : nullptr),
               g_R.stageColor[0].op, g_R.stageColor[0].arg1, g_R.stageColor[0].arg2,
               texCoordSets, fogOffset, stride, diffuseOffset,
               texCoordOffset, g_R.stageAddressU[0], g_R.stageAddressV[0],
               g_R.stageAlpha[0].op, g_R.stageAlpha[0].arg1, g_R.stageAlpha[0].arg2,
               g_R.stageColor[1].op, g_R.stageColor[1].arg1, g_R.stageColor[1].arg2,
               g_R.stageAlpha[1].op, g_R.stageAlpha[1].arg1, g_R.stageAlpha[1].arg2);
        if(stride >= 16 && data != nullptr &&
           (s_VkDrawTraceThisFrame == 1 || vertexCount <= 32))
        {
            // Immediate and UP draws use different layouts from CPU shader
            // output. Trace only the attributes present in this vertex.
            const auto* vertices = static_cast<const std::uint8_t*>(data);
            for(unsigned int vertex = 0; vertex < 3 && vertex < vertexCount;
                ++vertex)
            {
                float x, y, z, w, u = 0, v = 0;
                std::uint32_t diffuse = 0xFFFFFFFFu, specular = 0;
                std::memcpy(&x, vertices + vertex * stride + 0, 4);
                std::memcpy(&y, vertices + vertex * stride + 4, 4);
                std::memcpy(&z, vertices + vertex * stride + 8, 4);
                std::memcpy(&w, vertices + vertex * stride + 12, 4);
                const auto* base = vertices + vertex * stride;
                if(diffuseOffset <= stride - 4)
                {
                    std::memcpy(&diffuse, base + diffuseOffset, 4);
                }
                if(specularOffset <= stride - 4)
                {
                    std::memcpy(&specular, base + specularOffset, 4);
                }
                if(texCoordOffset <= stride - 8)
                {
                    std::memcpy(&u, base + texCoordOffset, 4);
                    std::memcpy(&v, base + texCoordOffset + 4, 4);
                }
                printf("VKVTX| v%u pos=%.2f,%.2f z=%.7f rhw=%.7f "
                       "diff=%08X spec=%08X st0=%.4f,%.4f\n",
                       vertex, x, y, z, w, diffuse, specular, u, v);
            }
        }
        fflush(stdout);
    }
    if(profile.enabled)
    {
        ++profile.costs.draws;
    }
    InsertDrawLabel();
    vkCmdDraw(g_R.commandBuffer, vertexCount, 1, 0, 0);
    return true;
}

bool RendererDrawIndexed(unsigned int primitiveType,
                         unsigned int primitiveCount, const void* vertexData,
                         unsigned int vertexCount, unsigned int stride,
                         unsigned int diffuseOffset,
                         unsigned int texCoordOffset, const void* indexData,
                         unsigned int indexCount, int vertexOffset,
                         unsigned int texCoordSets, unsigned int fogOffset,
                         unsigned int specularOffset, const int* clip)
{
    RendererLockScope rendererLock;
    ProfileScope timer{ profile.costs.draw };
    if(!g_R.valid || vertexData == nullptr || indexData == nullptr ||
       primitiveCount == 0 || indexCount == 0 || stride == 0)
    {
        return false;
    }
    const VkDeviceSize indexBytes =
        static_cast<VkDeviceSize>(indexCount) * sizeof(std::uint16_t);
    VkDeviceSize indexOffset = g_R.indexCursor;
    if(indexOffset + indexBytes > g_R.indexStagingSize)
    {
        // Mirrors the vertex path: submit first so no recorded bind
        // outlives the replaced buffer, then grow.
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        constexpr VkDeviceSize kIndexStagingMax = 16 * 1024 * 1024;
        const VkDeviceSize grown =
            indexBytes < g_R.indexStagingSize * 2 ? g_R.indexStagingSize * 2
                                                  : indexBytes;
        if(indexBytes > kIndexStagingMax || !EnsureIndexStaging(grown))
        {
            printf("VULKAN| renderer: draw exceeds index staging (%llu "
                   "bytes); draw dropped\n",
                   static_cast<unsigned long long>(indexBytes));
            return false;
        }
        indexOffset = g_R.indexCursor;
        if(indexOffset + indexBytes > g_R.indexStagingSize)
        {
            g_R.indexCursor = 0;
        }
    }
    // Index growth must finish before recording any state for this draw.
    // RecordDrawState may itself submit on vertex/constant-ring exhaustion.
    VkDeviceSize offset = 0;
    if(!RecordDrawState(primitiveType, stride, diffuseOffset, texCoordOffset,
                        texCoordSets, fogOffset, specularOffset, kNoSprite, vertexData,
                        static_cast<VkDeviceSize>(stride) * vertexCount,
                        &offset, clip))
    {
        return false;
    }
    indexOffset = g_R.indexCursor;
    memcpy(static_cast<char*>(g_R.indexMapped) + indexOffset, indexData,
           static_cast<size_t>(indexBytes));
    g_R.indexCursor = indexOffset + indexBytes;
    vkCmdBindIndexBuffer(g_R.commandBuffer, g_R.indexStaging, indexOffset,
                         VK_INDEX_TYPE_UINT16);
    if(profile.enabled)
    {
        ++profile.costs.draws;
    }
    InsertDrawLabel();
    vkCmdDrawIndexed(g_R.commandBuffer, indexCount, 1, 0, vertexOffset, 0);
    return true;
}

unsigned int RendererTargetWidth()
{
    return g_R.width;
}

unsigned int RendererTargetHeight()
{
    return g_R.height;
}

// Constant-size equality checks let the compiler compare whole vectors on
// i686. A variable-size CRT memcmp orders bytes individually on that target.
// Compare every byte, including the tail of small or odd-sized mip levels.
static bool TextureBytesEqual(const std::uint8_t* cached, const void* pixels, size_t size)
{
    const auto* source = static_cast<const std::uint8_t*>(pixels);
    constexpr size_t block = 64;
    while(size >= block)
    {
        std::uint32_t a[block / 4], b[block / 4];
        std::memcpy(a, cached, block);
        std::memcpy(b, source, block);
        std::uint32_t differences = 0;
        for(size_t i = 0; i < block / 4; ++i)
        {
            differences |= a[i] ^ b[i];
        }
        if(differences != 0)
        {
            return false;
        }
        cached += block;
        source += block;
        size -= block;
    }
    return size == 0 || std::memcmp(cached, source, size) == 0;
}

static bool EnsureTextureImage(RendererTexture* entry, unsigned int stage, void* key,
                               unsigned int paletteKey, unsigned int width, unsigned int height,
                               unsigned int hostFormat, VkFormat format)
{
    if(entry->image == VK_NULL_HANDLE)
    {
        entry->key = key;
        entry->paletteKey = paletteKey;
        entry->width = width;
        entry->height = height;
        entry->hostFormat = hostFormat;

        const VkImageCreateInfo imageInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = { width, height, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VkImageUsageFlags{ VK_IMAGE_USAGE_TRANSFER_DST_BIT } |
                     VkImageUsageFlags{ VK_IMAGE_USAGE_SAMPLED_BIT },
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if(vkCreateImage(g_R.device, &imageInfo, nullptr, &entry->image) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkMemoryRequirements requirements = {};
        vkGetImageMemoryRequirements(g_R.device, entry->image, &requirements);
        if(!AllocateDeviceMemory(&entry->memory, requirements.size,
                                 requirements.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
           vkBindImageMemory(g_R.device, entry->image, entry->memory, 0) !=
               VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = entry->image;
        // The unused byte in X8R8G8B8 must sample as opaque.
        viewInfo.components = TextureComponents(hostFormat);
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if(vkCreateImageView(g_R.device, &viewInfo, nullptr, &entry->view) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        {
            char name[32];
            snprintf(name, sizeof(name), "cxbx tex %p", key);
            NameDebugObject(VK_OBJECT_TYPE_IMAGE,
                            static_cast<std::uint64_t>(entry->image), name);
        }
        entry->lastUse = ++g_R.textureUseCounter;
    }

    return true;
}

bool RendererSetBackbufferTexture(unsigned int stage, bool opaque)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || stage >= 4)
        return false;

    // These private cache keys never depend on the lifetime of a transient
    // guest texture header. XRGB and ARGB need different alpha swizzles.
    static char keys[2];
    void* key = &keys[opaque ? 1 : 0];
    RendererTexture* entry = nullptr;
    for(auto& texture : g_R.textures)
    {
        if(texture.key == key)
        {
            entry = &texture;
            break;
        }
    }
    if(!entry)
        entry = AcquireTextureSlot(stage, static_cast<VkDeviceSize>(g_R.width) * g_R.height * 4);
    if(!entry || !EnsureTextureImage(entry, stage, key, 0, g_R.width, g_R.height, opaque ? 22u : 21u, VK_FORMAT_B8G8R8A8_UNORM) ||
       !OpenFrame())
        return false;

    CloseRendering();
    BarrierAfterTargetWrite();
    RecordTextureCopy(entry, nullptr);
    entry->uploaded = true;
    entry->linearLayout = true;
    entry->lastUse = ++g_R.textureUseCounter;
    g_R.stageTexture[stage] = entry;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    g_R.stageCubeMask &= ~(1u << stage);
    g_R.stageVolumeMask &= ~(1u << stage);
    return true;
}

bool RendererSetTexture(unsigned int stage, void* key, const void* pixels,
                        unsigned int pitch, unsigned int width,
                        unsigned int height, unsigned int hostFormat,
                        const unsigned long* palette,
                        const unsigned long* offsets, bool linearLayout, unsigned int paletteKey)
{
    RendererLockScope rendererLock;
    ProfileScope timer{ profile.costs.texture };
    if(!g_R.valid || stage >= 4)
    {
        return false;
    }
    // Every 2D bind clears the stage's cube-sampling bit (cube binds set
    // it again in RendererSetCubeTexture) and any shadow-map view.
    g_R.stageCubeMask &= ~(1u << stage);
    g_R.stageVolumeMask &= ~(1u << stage);
    g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    // A null/unsupported ordinary texture must also unbind an earlier RT.
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    if(key == nullptr || pixels == nullptr || width == 0 || height == 0)
    {
        if(VkDrawTraceEnabled())
        {
            printf("VKTEX| UNBIND stage=%u key=%p pixels=%p %ux%u fmt=%u\n",
                   stage, key, pixels, width, height, hostFormat);
            fflush(stdout);
        }
        g_R.stageTexture[stage] = nullptr;
        return true;
    }

    VkFormat format = VK_FORMAT_UNDEFINED;
    unsigned int bytesPerPixel =
        TextureFormatBytesPerPixel(hostFormat, &format);
    // Raw P8 draws can alternate palettes over an unchanged index plane.
    // Keep distinct images in the existing bounded pool. The guest can
    // edit either source, so a key match still requires the byte checks.
    if(hostFormat != 41 || !palette || !offsets)
        paletteKey = 0;
    RendererTexture* entry = nullptr;
    for(unsigned int i = 0; i < kMaxTextures; ++i)
    {
        if(g_R.textures[i].key == key && g_R.textures[i].paletteKey == paletteKey)
        {
            entry = &g_R.textures[i];
            break;
        }
    }

    // A guest may modify a texture in place without issuing a new lock.
    // Compare the actual source on every bind. Only snapshot tightly packed
    // levels up to 1 MiB, so padded rows never require reading past a lock.
    const bool indexed = hostFormat == 41 && palette &&
                         (offsets || (pitch == width && static_cast<VkDeviceSize>(width) * height <= kMediumTextureBytes / 4));
    const bool linearIndexed = indexed && !offsets;
    const bool compressed = !indexed && bytesPerPixel == 0;
    const unsigned int rowBytes = indexed ? width : compressed ? ((width + 3) / 4) * (hostFormat == 0x31545844 ? 8u : 16u)
                                                               : width * bytesPerPixel;
    const unsigned int rows = compressed ? (height + 3) / 4 : height;
    const VkDeviceSize sourceSize = static_cast<VkDeviceSize>(rowBytes) * rows;
    constexpr size_t paletteBytes = 256 * sizeof(*palette);
    const size_t offsetBytes = indexed && offsets ? (width + height) * sizeof(*offsets) : 0;
    const auto snapshotBytes = sourceSize + (indexed ? paletteBytes + offsetBytes : 0);
    const bool cacheable = pitch == rowBytes && sourceSize > 0 &&
                           sourceSize <= 1024ULL * 1024;
    const bool comparable = cacheable && entry != nullptr && entry->uploaded &&
                            !entry->cube && !entry->volume && entry->width == width &&
                            entry->height == height && entry->hostFormat == hostFormat &&
                            entry->source.size() == snapshotBytes;
    // The guest layout can change even on a cache hit with identical bytes.
    if(comparable)
    {
        entry->linearLayout = linearLayout;
    }
    // A rebind before the next draw supersedes the pending contents.
    // The source snapshot still describes the image used by prior draws.
    if(entry != nullptr && g_R.pendingTexture == entry)
    {
        g_R.pendingTexture = nullptr;
        if(profile.enabled)
        {
            ++profile.costs.superseded;
        }
    }
    const bool samePixels = comparable &&
                            TextureBytesEqual(entry->source.data(), pixels, static_cast<size_t>(sourceSize));
    if(samePixels &&
       (!indexed || (TextureBytesEqual(entry->source.data() + sourceSize, palette, paletteBytes) &&
                     (linearIndexed || TextureBytesEqual(entry->source.data() + sourceSize + paletteBytes,
                                                        offsets, offsetBytes)))))
    {
        if(profile.enabled)
        {
            ++profile.costs.hits;
        }
        entry->lastUse = ++g_R.textureUseCounter;
        g_R.stageTexture[stage] = entry;
        return true;
    }

    // A palette switch can temporarily replace a texture and restore its
    // original bytes before any draw. Keep one owned copy of a changed,
    // tightly packed level. Never retain the caller's lock or guest address.
    if(comparable && !compressed && (linearIndexed ? sourceSize <= kMediumTextureBytes / 4 : !indexed && sourceSize <= kMediumTextureBytes))
    {
        if(!FlushTextureUpdate())
        {
            return false;
        }
        const auto* source = static_cast<const std::uint8_t*>(pixels);
        g_R.pendingPixels.resize(static_cast<size_t>(snapshotBytes));
        std::memcpy(g_R.pendingPixels.data(), source, static_cast<size_t>(sourceSize));
        if(linearIndexed)
            std::memcpy(g_R.pendingPixels.data() + sourceSize, palette, paletteBytes);
        g_R.pendingTexture = entry;
        entry->lastUse = ++g_R.textureUseCounter;
        g_R.stageTexture[stage] = entry;
        return true;
    }

    std::vector<std::uint32_t> decodedStorage;
    const void* uploadPixels = pixels;
    unsigned int uploadPitch = pitch;
    if(linearIndexed)
    {
        format = VK_FORMAT_B8G8R8A8_UNORM;
        bytesPerPixel = 4;
    }
    else if(indexed)
    {
        ProfileScope decode{ profile.costs.decode };
        decodedStorage.resize(static_cast<size_t>(width) * height);
        const auto* indices = static_cast<const std::uint8_t*>(pixels);
        for(unsigned int y = 0; y < height; ++y)
        {
            const auto* row = indices + offsets[width + y];
            for(unsigned int x = 0; x < width; ++x)
            {
                decodedStorage[y * width + x] = palette[row[offsets[x]]];
            }
        }
        uploadPixels = decodedStorage.data();
        uploadPitch = width * 4;
        format = VK_FORMAT_B8G8R8A8_UNORM;
        bytesPerPixel = 4;
    }
    else if(compressed)
    {
        ProfileScope decode{ profile.costs.decode };
        // Decode only on a cache miss or a change to the compressed blocks.
        if(!DecodeDxtToBgra(hostFormat, pixels, pitch, width, height,
                            &decodedStorage))
        {
            if(!g_R.textureFormatLogged)
            {
                g_R.textureFormatLogged = true;
                printf("VULKAN| texture host format %u not mirrored yet; "
                       "stage samples white\n",
                       hostFormat);
            }
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        uploadPixels = decodedStorage.data();
        uploadPitch = width * 4;
        format = VK_FORMAT_B8G8R8A8_UNORM;
        bytesPerPixel = 4;
    }
    // CXBX_VK_DRAW_TRACE=1: alpha coverage of the first uploaded textures —
    // an alpha-test title discards every fragment of a zero-alpha upload.
    if(VkDrawTraceEnabled() && uploadPixels != nullptr)
    {
        static unsigned int tracedTextures = 0;
        if(tracedTextures < 4096)
        {
            ++tracedTextures;
            unsigned int opaque = 0;
            unsigned int transparent = 0;
            unsigned int sampledCount = 0;
            const auto* texels = static_cast<const std::uint8_t*>(uploadPixels);
            for(unsigned int y = 0; y < height;
                y += (std::max)(1u, height / 32u))
            {
                const auto* row =
                    texels + static_cast<size_t>(y) * uploadPitch;
                for(unsigned int x = 0; x < width;
                    x += (std::max)(1u, width / 32u))
                {
                    const unsigned int alphaValue =
                        hostFormat == 22     ? 255u
                        : linearIndexed      ? palette[row[x]] >> 24u
                        : bytesPerPixel == 4 ? row[static_cast<size_t>(x) * 4 + 3]
                                             : 255u;
                    if(alphaValue > 127u) { ++opaque; }
                    else { ++transparent; }
                    ++sampledCount;
                }
            }
            unsigned long long rgbSum = 0;
            unsigned int rgbMin = 255;
            unsigned int rgbMax = 0;
            const auto* statTexels =
                static_cast<const std::uint8_t*>(uploadPixels);
            for(unsigned int y = 0; y < height; y += (std::max)(1u, height / 32u))
            {
                const auto* row =
                    statTexels + static_cast<std::size_t>(y) * uploadPitch;
                for(unsigned int x = 0; x < width;
                    x += (std::max)(1u, width / 32u))
                {
                    unsigned long color = 0;
                    if(linearIndexed)
                        color = palette[row[x]];
                    else
                        std::memcpy(&color, row + static_cast<size_t>(x) * bytesPerPixel, bytesPerPixel);
                    const unsigned int rgb = (color | (color >> 8u) | (color >> 16u)) & 255u;
                    rgbSum += rgb;
                    rgbMin = (std::min)(rgbMin, rgb);
                    rgbMax = (std::max)(rgbMax, rgb);
                }
            }
            printf("VKTEX| key=%p tex=%u %ux%u fmt=%u pitch=%u alpha>127:%u "
                   "alpha<=127:%u rgbMin=%u rgbMax=%u rgbAvg=%u\n",
                   key, tracedTextures, width, height, hostFormat, uploadPitch,
                   opaque, transparent, rgbMin, rgbMax,
                   sampledCount != 0 ? static_cast<unsigned>(
                                           rgbSum / sampledCount)
                                     : 0u);
            fflush(stdout);
        }
    }
    if(width > 4096 || height > 4096 ||
       static_cast<VkDeviceSize>(uploadPitch) * height > 16 * 1024 * 1024)
    {
        printf("VULKAN| texture %ux%u exceeds the P3 upload budget\n", width,
               height);
        g_R.stageTexture[stage] = nullptr;
        return false;
    }

    if(entry != nullptr &&
       (entry->width != width || entry->height != height ||
        entry->hostFormat != hostFormat || entry->cube || entry->volume))
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        DestroyTextureEntry(entry);
        entry = nullptr;
    }
    if(entry == nullptr)
    {
        const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * bytesPerPixel;
        entry = AcquireTextureSlot(stage, size);
        if(entry == nullptr)
        {
            return false;
        }
    }
    if(!EnsureTextureImage(entry, stage, key, paletteKey, width, height, hostFormat, format))
        return false;
    if(!UploadTexture2D(entry, uploadPixels, uploadPitch, bytesPerPixel, linearIndexed ? palette : nullptr))
    {
        g_R.stageTexture[stage] = nullptr;
        return false;
    }
    if(profile.enabled)
    {
        profile.costs.indexed += indexed;
        profile.costs.paletteChanges += samePixels;
        if(!cacheable)
        {
            ++profile.costs.uncached;
        }
        else if(comparable)
        {
            ++profile.costs.changed;
        }
        else
        {
            ++profile.costs.cold;
        }
    }
    if(cacheable)
    {
        const auto* source = static_cast<const std::uint8_t*>(pixels);
        entry->source.resize(static_cast<size_t>(snapshotBytes));
        memcpy(entry->source.data(), source, static_cast<size_t>(sourceSize));
        if(indexed)
        {
            memcpy(entry->source.data() + sourceSize, palette, paletteBytes);
            if(offsets)
                memcpy(entry->source.data() + sourceSize + paletteBytes, offsets, offsetBytes);
        }
    }
    else
    {
        entry->source.clear();
    }
    entry->uploaded = true;
    entry->linearLayout = linearLayout;
    entry->lastUse = ++g_R.textureUseCounter;
    g_R.stageTexture[stage] = entry;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    return true;
}

// Cube-map bind: six square faces uploaded face-major into one
// cube-compatible 6-layer image; the stage samples it through binding 2
// with the direction texCoord[stage].xyz (stageCubeMask bit). Accepts the
// 4-byte host formats and the DXT1/2/3/4/5 fourccs (block-compressed
// faces decode to BGRA at bind time, exactly like the 2D path).
bool RendererSetCubeTexture(unsigned int stage, void* key, const void* pixels,
                            unsigned int pitch, unsigned int size,
                            unsigned int hostFormat)
{
    RendererLockScope rendererLock;
    ProfileScope timer{ profile.costs.texture };
    if(!g_R.valid || stage >= 4 || key == nullptr)
    {
        return false;
    }
    g_R.stageCubeMask &= ~(1u << stage);
    g_R.stageVolumeMask &= ~(1u << stage);
    g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    const bool dxt = hostFormat == 0x31545844 || hostFormat == 0x32545844 ||
                     hostFormat == 0x33545844 || hostFormat == 0x34545844 ||
                     hostFormat == 0x35545844;
    if(pixels == nullptr || size == 0 || size > 2048 ||
       (!dxt && hostFormat != 21 && hostFormat != 22))
    {
        g_R.stageTexture[stage] = nullptr;
        return false;
    }
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    const unsigned int bytesPerPixel = 4;

    RendererTexture* entry = nullptr;
    for(unsigned int i = 0; i < kMaxTextures; ++i)
    {
        if(g_R.textures[i].key == key && !g_R.textures[i].paletteKey)
        {
            entry = &g_R.textures[i];
            break;
        }
    }
    if(entry != nullptr &&
       (entry->width != size || entry->height != size ||
        entry->hostFormat != hostFormat || !entry->cube))
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        DestroyTextureEntry(entry, false);
        entry = nullptr;
    }
    if(entry == nullptr)
    {
        entry = AcquireTextureSlot(stage);
        if(entry == nullptr)
        {
            return false;
        }
    }
    if(entry->image == VK_NULL_HANDLE)
    {
        entry->key = key;
        entry->width = size;
        entry->height = size;
        entry->hostFormat = hostFormat;
        entry->layers = 6;
        entry->cube = true;

        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = { size, size, 1 };
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 6;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                          VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if(vkCreateImage(g_R.device, &imageInfo, nullptr, &entry->image) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkMemoryRequirements requirements = {};
        vkGetImageMemoryRequirements(g_R.device, entry->image,
                                     &requirements);
        if(!AllocateDeviceMemory(&entry->memory, requirements.size,
                                 requirements.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
           vkBindImageMemory(g_R.device, entry->image, entry->memory, 0) !=
               VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = entry->image;
        // The unused byte in X8R8G8B8 must sample as opaque.
        viewInfo.components = TextureComponents(hostFormat);
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 6;
        if(vkCreateImageView(g_R.device, &viewInfo, nullptr, &entry->view) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        {
            char name[32];
            snprintf(name, sizeof(name), "cxbx cube %p", key);
            NameDebugObject(VK_OBJECT_TYPE_IMAGE,
                            static_cast<std::uint64_t>(entry->image), name);
        }
        entry->lastUse = ++g_R.textureUseCounter;
    }

    // Face-major upload through the texture staging ring: one layerCount=6
    // copy (the buffer holds six contiguous tight BGRA face blocks). DXT
    // faces decode first (per face, at the caller's block pitch) into the
    // same face-major layout.
    const unsigned int tightPitch = size * bytesPerPixel;
    std::vector<std::uint32_t> decodedFaces;
    const void* uploadPixels = pixels;
    unsigned int uploadPitch = pitch;
    if(dxt)
    {
        decodedFaces.resize(static_cast<std::size_t>(size) * size * 6);
        for(unsigned int face = 0; face < 6; ++face)
        {
            std::vector<std::uint32_t> facePixels;
            if(!DecodeDxtToBgra(
                   hostFormat,
                   static_cast<const char*>(pixels) +
                       static_cast<std::size_t>(face) * (size / 4) * pitch,
                   pitch, size, size, &facePixels))
            {
                g_R.stageTexture[stage] = nullptr;
                return false;
            }
            memcpy(decodedFaces.data() +
                       static_cast<std::size_t>(face) * size * size,
                   facePixels.data(), facePixels.size() * 4);
        }
        uploadPixels = decodedFaces.data();
        uploadPitch = tightPitch;
    }
    const VkDeviceSize uploadBytes =
        static_cast<VkDeviceSize>(tightPitch) * size * 6;
    VkDeviceSize uploadOffset =
        (g_R.textureCursor + 15) & ~static_cast<VkDeviceSize>(15);
    if(uploadOffset + uploadBytes > g_R.textureStagingSize)
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        uploadOffset = 0;
        g_R.textureCursor = 0;
        if(!EnsureTextureStaging(uploadBytes))
        {
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
    }
    char* uploadBase = static_cast<char*>(g_R.textureMapped) + uploadOffset;
    for(unsigned int face = 0; face < 6; ++face)
    {
        for(unsigned int row = 0; row < size; ++row)
        {
            memcpy(uploadBase +
                       (static_cast<std::size_t>(face) * size + row) *
                           tightPitch,
                   static_cast<const char*>(uploadPixels) +
                       (static_cast<std::size_t>(face) * size + row) *
                           uploadPitch,
                   tightPitch);
        }
    }

    if(!OpenFrame())
    {
        g_R.valid = false;
        g_R.stageTexture[stage] = nullptr;
        return false;
    }
    CloseRendering();
    if(TextureTraceEnabled())
    {
        printf("VULKAN| cube upload key=0x%p %ux%u host format %u at staging "
               "offset %llu\n",
               key, size, size, hostFormat,
               static_cast<unsigned long long>(uploadOffset));
    }
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = entry->uploaded ? VK_ACCESS_SHADER_READ_BIT : 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = entry->uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                      : VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = entry->image;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 6;
    vkCmdPipelineBarrier(g_R.commandBuffer,
                         entry->uploaded ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                         : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);
    VkBufferImageCopy region = {};
    region.bufferOffset = uploadOffset;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 6;
    region.imageExtent = { size, size, 1 };
    vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging, entry->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier toShader = toDst;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toShader.subresourceRange.layerCount = 6;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &toShader);
    if(profile.enabled)
    {
        ++profile.costs.uploads;
        profile.costs.bytes += uploadBytes;
    }
    g_R.textureCursor = uploadOffset + uploadBytes;
    entry->uploaded = true;
    entry->lastUse = ++g_R.textureUseCounter;
    g_R.stageTexture[stage] = entry;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    g_R.stageCubeMask |= (1u << stage);
    return true;
}

// Volume-texture bind: slices uploaded slice-major into one 3D image; the
// stage samples it through binding 3 with the texcoord's xyz
// (stageVolumeMask bit). 4-byte host formats only.
bool RendererSetVolumeTexture(unsigned int stage, void* key,
                              const void* pixels, unsigned int rowPitch,
                              unsigned int width, unsigned int height,
                              unsigned int depth, unsigned int hostFormat)
{
    RendererLockScope rendererLock;
    ProfileScope timer{ profile.costs.texture };
    if(!g_R.valid || stage >= 4 || key == nullptr)
    {
        return false;
    }
    g_R.stageCubeMask &= ~(1u << stage);
    g_R.stageVolumeMask &= ~(1u << stage);
    g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    if(pixels == nullptr || width == 0 || height == 0 || depth == 0 ||
       width > 512 || height > 512 || depth > 512 ||
       (hostFormat != 21 && hostFormat != 22))
    {
        g_R.stageTexture[stage] = nullptr;
        return false;
    }

    RendererTexture* entry = nullptr;
    for(unsigned int i = 0; i < kMaxTextures; ++i)
    {
        if(g_R.textures[i].key == key && !g_R.textures[i].paletteKey)
        {
            entry = &g_R.textures[i];
            break;
        }
    }
    if(entry != nullptr &&
       (entry->width != width || entry->height != height ||
        entry->depth != depth || entry->hostFormat != hostFormat ||
        !entry->volume))
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return false;
        }
        DestroyTextureEntry(entry, false);
        entry = nullptr;
    }
    if(entry == nullptr)
    {
        entry = AcquireTextureSlot(stage);
        if(entry == nullptr)
        {
            return false;
        }
    }
    if(entry->image == VK_NULL_HANDLE)
    {
        entry->key = key;
        entry->width = width;
        entry->height = height;
        entry->depth = depth;
        entry->hostFormat = hostFormat;
        entry->volume = true;

        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_3D;
        imageInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        imageInfo.extent = { width, height, depth };
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                          VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if(vkCreateImage(g_R.device, &imageInfo, nullptr, &entry->image) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkMemoryRequirements requirements = {};
        vkGetImageMemoryRequirements(g_R.device, entry->image, &requirements);
        if(!AllocateDeviceMemory(&entry->memory, requirements.size,
                                 requirements.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
           vkBindImageMemory(g_R.device, entry->image, entry->memory, 0) !=
               VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        VkImageViewCreateInfo viewInfo = {};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = entry->image;
        // The unused byte in X8R8G8B8 must sample as opaque.
        viewInfo.components = TextureComponents(hostFormat);
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
        viewInfo.format = VK_FORMAT_B8G8R8A8_UNORM;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if(vkCreateImageView(g_R.device, &viewInfo, nullptr, &entry->view) !=
           VK_SUCCESS)
        {
            DestroyTextureEntry(entry);
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        {
            char name[32];
            snprintf(name, sizeof(name), "cxbx vol %p", key);
            NameDebugObject(VK_OBJECT_TYPE_IMAGE,
                            static_cast<std::uint64_t>(entry->image), name);
        }
        entry->lastUse = ++g_R.textureUseCounter;
    }

    // Slice-major upload through the texture staging ring: one full-extent
    // copy (the buffer holds tight rowslice after tight rowslice).
    const unsigned int tightPitch = width * 4;
    const VkDeviceSize uploadBytes =
        static_cast<VkDeviceSize>(tightPitch) * height * depth;
    VkDeviceSize uploadOffset =
        (g_R.textureCursor + 15) & ~static_cast<VkDeviceSize>(15);
    if(uploadOffset + uploadBytes > g_R.textureStagingSize)
    {
        if(!SubmitFrame())
        {
            g_R.valid = false;
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
        uploadOffset = 0;
        g_R.textureCursor = 0;
        if(!EnsureTextureStaging(uploadBytes))
        {
            g_R.stageTexture[stage] = nullptr;
            return false;
        }
    }
    char* uploadBase = static_cast<char*>(g_R.textureMapped) + uploadOffset;
    for(unsigned int slice = 0; slice < depth; ++slice)
    {
        for(unsigned int row = 0; row < height; ++row)
        {
            memcpy(uploadBase +
                       (static_cast<std::size_t>(slice) * height + row) *
                           tightPitch,
                   static_cast<const char*>(pixels) +
                       (static_cast<std::size_t>(slice) * height + row) *
                           rowPitch,
                   tightPitch);
        }
    }

    if(!OpenFrame())
    {
        g_R.valid = false;
        g_R.stageTexture[stage] = nullptr;
        return false;
    }
    CloseRendering();
    if(TextureTraceEnabled())
    {
        printf("VULKAN| volume upload key=0x%p %ux%ux%u host format %u at "
               "staging offset %llu\n",
               key, width, height, depth, hostFormat,
               static_cast<unsigned long long>(uploadOffset));
    }
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = entry->uploaded ? VK_ACCESS_SHADER_READ_BIT : 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = entry->uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                      : VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = entry->image;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer,
                         entry->uploaded ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                         : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);
    VkBufferImageCopy region = {};
    region.bufferOffset = uploadOffset;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = { width, height, depth };
    vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging, entry->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier toShader = toDst;
    toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &toShader);
    if(profile.enabled)
    {
        ++profile.costs.uploads;
        profile.costs.bytes += uploadBytes;
    }
    g_R.textureCursor = uploadOffset + uploadBytes;
    entry->uploaded = true;
    entry->lastUse = ++g_R.textureUseCounter;
    g_R.stageTexture[stage] = entry;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    g_R.stageVolumeMask |= (1u << stage);
    return true;
}

// Binds a registered render target as a stage texture (render-to-texture
// sampling). Returns false when the key has no target; the caller then
// falls back to the host-texture pull.
bool RendererSetStageRenderTargetTexture(unsigned int stage, void* key)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || stage >= 4 || key == nullptr)
    {
        return false;
    }
    // Slice C: the override binds by the OWNING TEXTURE's guest pointer
    // (what SetTexture hands the HLE), not the RT surface identity.
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].textureKey == key || g_R.rtTargets[i].key == key)
        {
            g_R.stageTexture[stage] = nullptr;
            g_R.stageOverrideView[stage] = g_R.rtTargets[i].view;
            g_R.stageOverrideKey[stage] = g_R.rtTargets[i].key;
            g_R.stageCubeMask &= ~(1u << stage);
            g_R.stageVolumeMask &= ~(1u << stage);
            g_R.stageDepthView[stage] = VK_NULL_HANDLE;
            if(VkDrawTraceEnabled())
            {
                printf("VKRTTEX| stage=%u bound target=%u\n", stage, i);
                fflush(stdout);
            }
            return true;
        }
    }
    return false;
}

// Two colour passes can bind the same depth surface. Keep one owner for
// each depth image so both passes see the preceding writes and destruction
// still releases every allocation exactly once.
static void BindTargetDepth(RTEntry& target, void* depthKey)
{
    if(!depthKey || target.depthKey == depthKey)
        return;
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        auto& owner = g_R.rtTargets[i];
        if(owner.depthKey != depthKey || owner.width != target.width ||
           owner.height != target.height)
            continue;
        std::swap(target.depthImage, owner.depthImage);
        std::swap(target.depthMemory, owner.depthMemory);
        std::swap(target.depthView, owner.depthView);
        std::swap(target.sampledDepth, owner.sampledDepth);
        std::swap(target.depthKey, owner.depthKey);
        return;
    }
    target.depthKey = depthKey;
}

bool RendererSetRenderTarget(void* key, unsigned int width,
                             unsigned int height, void* depthKey,
                             void* textureKey)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return false;
    }
    if(VkDrawTraceEnabled())
    {
        printf("VKRT| target=%p %ux%u textureKey=%p\n", key, width, height,
               textureKey);
        fflush(stdout);
    }
    FlushPendingClears();
    if(key == nullptr)
    {
        // Main (backbuffer) target.
        CloseRendering();
        g_R.rtCurrent = -1;
        g_R.viewport[0] = 0.0f;
        g_R.viewport[1] = 0.0f;
        g_R.viewport[2] = static_cast<float>(g_R.width);
        g_R.viewport[3] = static_cast<float>(g_R.height);
        g_R.mainDepthKey = depthKey;
        return true;
    }
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].key == key)
        {
            if(g_R.rtTargets[i].width != width ||
               g_R.rtTargets[i].height != height)
            {
                // A recycled key with different geometry: drop the stale
                // entry and create fresh (defends even if a release
                // notification was missed).
                if(!SubmitFrame())
                {
                    g_R.valid = false;
                    return false;
                }
                const VkImageView view = g_R.rtTargets[i].view;
                for(unsigned int stage = 0; stage < 4; ++stage)
                {
                    if(g_R.stageOverrideView[stage] == view)
                    {
                        g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
                    }
                    if(g_R.stageOverrideKey[stage] == key)
                    {
                        g_R.stageOverrideKey[stage] = nullptr;
                    }
                }
                DestroyRenderTargetEntry(g_R.rtTargets[i]);
                const bool wasCurrent = (g_R.rtCurrent == static_cast<int>(i));
                const unsigned int last = g_R.rtTargetCount - 1;
                if(i != last)
                {
                    g_R.rtTargets[i] = g_R.rtTargets[last];
                    if(g_R.rtCurrent == static_cast<int>(last))
                    {
                        g_R.rtCurrent = static_cast<int>(i);
                    }
                }
                g_R.rtTargetCount = last;
                if(wasCurrent)
                {
                    g_R.rtCurrent = -1;
                }
                break;
            }
            CloseRendering();
            g_R.rtCurrent = static_cast<int>(i);
            BindTargetDepth(g_R.rtTargets[i], depthKey);
            g_R.rtTargets[i].textureKey = textureKey;
            return true;
        }
    }
    if(width == 0 || height == 0 || !CreateRenderableTarget(key, width, height))
    {
        printf("VULKAN| render target %ux%u creation failed\n",
               width, height);
        return false;
    }
    CloseRendering();
    g_R.rtCurrent = static_cast<int>(g_R.rtTargetCount) - 1;
    BindTargetDepth(g_R.rtTargets[g_R.rtTargetCount - 1], depthKey);
    g_R.rtTargets[g_R.rtTargetCount - 1].textureKey = textureKey;
    return true;
}

// The main and offscreen targets share the guest depth key namespace.
bool RendererSetDepthStageTexture(unsigned int stage, void* depthKey,
                                 ShadowSampling sampling)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || stage >= 4 || depthKey == nullptr)
    {
        return false;
    }
    VkImageView view = g_R.mainDepthKey == depthKey ? g_R.mainSampledDepth : VK_NULL_HANDLE;
    for(unsigned int i = 0; !view && i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].depthKey == depthKey)
        {
            view = g_R.rtTargets[i].sampledDepth;
        }
    }
    if(!view)
    {
        return false;
    }
    g_R.stageTexture[stage] = nullptr;
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    g_R.stageDepthView[stage] = view;
    g_R.stageDepthKey[stage] = depthKey;
    g_R.stageShadow[stage] = sampling;
    g_R.stageCubeMask &= ~(1u << stage);
    g_R.stageVolumeMask &= ~(1u << stage);
    return true;
}

void RendererSetShadowFunc(unsigned int func)
{
    RendererLockScope rendererLock;
    // The d3d8 comparison enumeration (1..8); the shader maps it.
    g_R.shadowFunc = func;
}

static void SetTextureOpLocked(unsigned int stage, unsigned int type,
                               unsigned int value)
{
    if(stage >= 4)
    {
        return;
    }
    switch(type)
    {
        case 0:
            g_R.stageColor[stage].op = value;
            break;
        case 1:
            g_R.stageColor[stage].arg1 = value;
            break;
        case 2:
            g_R.stageColor[stage].arg2 = value;
            break;
        case 3:
            g_R.stageAlpha[stage].op = value;
            break;
        case 4:
            g_R.stageAlpha[stage].arg1 = value;
            break;
        case 5:
            g_R.stageAlpha[stage].arg2 = value;
            break;
        case 6:
            g_R.stageColor[stage].arg0 = value;
            break;
        case 7:
            g_R.stageAlpha[stage].arg0 = value;
            break;
        default:
            break;
    }
}

static void SetSamplerStateLocked(unsigned int stage, unsigned int type,
                                  unsigned int value)
{
    if(stage >= 4)
    {
        return;
    }
    switch(type)
    {
        case 0:
            g_R.stageAddressU[stage] = value;
            break;
        case 1:
            g_R.stageAddressV[stage] = value;
            break;
        case 2:
            g_R.stageMagFilter[stage] = value;
            break;
        case 3:
            g_R.stageMinFilter[stage] = value;
            break;
        case 4:
            g_R.stageBorderColor[stage] = value;
            break;
        default:
            break;
    }
}

void RendererApplyTextureStates(std::span<const TextureStageUpdate> updates)
{
    RendererLockScope rendererLock;
    for(const auto& update : updates)
    {
        switch(update.target)
        {
            case TextureStateTarget::Sampler:
                SetSamplerStateLocked(update.stage, update.slot, update.value);
                break;
            case TextureStateTarget::Combiner:
                SetTextureOpLocked(update.stage, update.slot, update.value);
                break;
            case TextureStateTarget::Mirror:
                break;
        }
    }
}

void RendererSetTextureOp(unsigned int stage, unsigned int type, unsigned int value)
{
    RendererLockScope rendererLock;
    SetTextureOpLocked(stage, type, value);
}

void RendererSetSamplerState(unsigned int stage, unsigned int type, unsigned int value)
{
    RendererLockScope rendererLock;
    SetSamplerStateLocked(stage, type, value);
}

// UBO map (std140 offsets into the CombinConfig block):
//   constants[8] vec4 @ 0, stageA[8] uvec4 @ 128, stageB[8] uvec4 @ 256,
//   meta uvec4 @ 384, meta2 uvec4 @ 400, meta3 uvec4 @ 416,
//   bumpMat[3] vec4 @ 432, bumpLum[2] vec4 @ 480 (512 bytes total).
// Config words are host-written into 512-byte ring slots (coherent mapping)
// and each draw binds its slot through a dynamic UBO offset, so every draw
// samples the config that was active when it was recorded (a single shared
// UBO would show the LAST config to every draw in the batch).
void RendererSetPixelShader(const std::uint32_t* def60)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return;
    }
    if(def60 == nullptr)
    {
        g_R.useCombiner = false;
        return;
    }
    std::uint32_t config[128] = {};
    // Runtime constants and the bump-environment state are device state,
    // independent of the shader handle.
    memcpy(config, g_R.lastConfig, 32 * sizeof(std::uint32_t));
    memcpy(&config[108], &g_R.lastConfig[108], 20 * sizeof(std::uint32_t));
    for(unsigned int i = 0; i < 8; ++i)
    {
        config[32 + i * 4 + 0] = def60[34 + i]; // stageA.x = PSRGBInputs
        config[32 + i * 4 + 1] = def60[0 + i];  // stageA.y = PSAlphaInputs
        config[32 + i * 4 + 2] = def60[45 + i]; // stageA.z = PSRGBOutputs
        config[32 + i * 4 + 3] = def60[26 + i]; // stageA.w = PSAlphaOutputs
        config[64 + i * 4 + 0] = def60[10 + i]; // stageB.x = PSConstants0[i]
        config[64 + i * 4 + 1] = def60[18 + i]; // stageB.y = PSConstants1[i]
        config[64 + i * 4 + 2] = def60[57];     // stageB.z = PSC0Mapping
        config[64 + i * 4 + 3] = def60[58];     // stageB.w = PSC1Mapping
    }
    config[96 + 0] = def60[53]; // meta.x = PSCombinerCount (+ flags)
    config[96 + 1] = def60[8];  // meta.y = FinalInputsABCD
    config[96 + 2] = def60[9];  // meta.z = FinalInputsEFG
    config[96 + 3] = def60[59]; // meta.w = FinalCombinerConstants
    config[100 + 0] = def60[43];
    config[100 + 1] = def60[44];
    config[104] = def60[54] & 0x00FFFFFFu;   // meta3.x = PSTextureModes
    config[105] = (def60[56] >> 16) & 0xFFu; // meta3.y = PSInputTexture
    // Fog start/end/density/state are device state like the bump-environment
    // words below; the shaders read them from meta3.zw and bumpLum[1].zw.
    config[106] = g_R.lastConfig[106]; // meta3.z = FOGSTART float bits
    config[107] = g_R.lastConfig[107]; // meta3.w = FOGEND float bits
    config[102] = g_R.lastConfig[102];       // runtime constant validity
    // CXBX_VK_PSH_DUMP=1: the first three mirrored combiner definitions.
    {
        static int pshDumpEnabled = -1;
        if(pshDumpEnabled < 0)
        {
            char value[8] = {};
            GetEnvironmentVariableA("CXBX_VK_PSH_DUMP", value, sizeof(value));
            pshDumpEnabled = value[0] == '1' ? 1 : 0;
        }
        static unsigned int pshDumps = 0;
        if(pshDumpEnabled == 1 && pshDumps < 3)
        {
            ++pshDumps;
            for(unsigned int row = 0; row < 10; ++row)
            {
                printf("VKPSH| def=%u words[%2u..%2u] = "
                       "%08X %08X %08X %08X %08X %08X\n",
                       pshDumps, row * 6, row * 6 + 5, def60[row * 6 + 0],
                       def60[row * 6 + 1], def60[row * 6 + 2],
                       def60[row * 6 + 3], def60[row * 6 + 4],
                       def60[row * 6 + 5]);
            }
            printf("VKPSH| def=%u count=%u finalABCD=%08X finalEFG=%08X "
                   "texModes=%08X c0map=%08X c1map=%08X rtValid=%08X\n",
                   pshDumps, def60[53] & 15u, def60[8], def60[9], def60[54],
                   def60[57], def60[58], def60[43]);
            fflush(stdout);
        }
    }

    g_R.useCombiner = true;
    if(memcmp(g_R.lastConfig, config, sizeof(config)) == 0)
    {
        return; // identical to the active revision; draws keep its slot
    }
    memcpy(g_R.lastConfig, config, sizeof(config));
    g_R.combinerDirty = true;
}

void RendererSetPixelShaderConstant(unsigned int registerIndex,
                                    const float* value)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || registerIndex >= 8)
    {
        return;
    }
    std::uint32_t updated[4] = {};
    for(unsigned int c = 0; c < 4; ++c)
    {
        memcpy(&updated[c], value + c, 4);
    }
    if((g_R.lastConfig[102] & (1u << registerIndex)) != 0 &&
       memcmp(&g_R.lastConfig[registerIndex * 4], updated, 16) == 0)
    {
        return; // identical to the active revision
    }
    memcpy(&g_R.lastConfig[registerIndex * 4], updated, sizeof(updated));
    g_R.lastConfig[102] |= 1u << registerIndex;
    g_R.combinerDirty = true;
}

// Bump-environment state for a BUMPENVMAP(_LUM) sampled stage (1..3; a bump
// destination always follows its source). type 0..3 = BUMPENVMAT00/01/10/11,
// 4 = BUMPENVLSCALE, 5 = BUMPENVLOFFSET; value is the float bit pattern.
// Device state like the runtime constants: preserved across SetPixelShader
// revisions and snapshotted per draw through the same combiner ring.
void RendererSetBumpEnvState(unsigned int stage, unsigned int type,
                             unsigned int value)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || stage == 0 || stage >= 4 || type > 5)
    {
        return;
    }
    const unsigned int word = type <= 3
                                  ? 108 + (stage - 1) * 4 + type
                                  : 120 + (stage - 1) * 2 + (type - 4);
    if(g_R.lastConfig[word] == value)
    {
        return; // identical to the active revision
    }
    g_R.lastConfig[word] = value;
    g_R.combinerDirty = true;
}

// Pixel-fog state (D3DRS_FOGENABLE/FOGTABLEMODE/FOGSTART/FOGEND/FOGDENSITY,
// Xbox render states 92..96, re-asserted per draw from the deferred array).
// mode is the raw Xbox D3DFOGMODE (NONE=0, EXP=1, EXP2=2, LINEAR=3); the
// float arguments arrive as their bit patterns. Packed with the fog color
// into the spare config word the shaders read (bumpLum[1].w: bit 0 enable,
// bits 1..3 mode, bits 8..31 the D3DCOLOR rgb shifted up one byte).
void RendererSetFogState(unsigned int enable, unsigned int mode,
                         unsigned int startBits, unsigned int endBits,
                         unsigned int densityBits)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return;
    }
    const unsigned int packed = (mode & 7u) << 1u | (enable != 0u ? 1u : 0u);
    if(g_R.lastConfig[106] == startBits && g_R.lastConfig[107] == endBits &&
       g_R.lastConfig[126] == densityBits &&
       (g_R.lastConfig[127] & 0x000000FFu) == packed)
    {
        return; // identical to the active revision
    }
    g_R.lastConfig[106] = startBits;
    g_R.lastConfig[107] = endBits;
    g_R.lastConfig[126] = densityBits;
    g_R.lastConfig[127] = (g_R.lastConfig[127] & 0xFFFFFF00u) | packed;
    g_R.combinerDirty = true;
}

void RendererSetFogColor(unsigned int color)
{
    RendererLockScope rendererLock;
    if(!g_R.valid)
    {
        return;
    }
    // rgb only (alpha is not part of the blend), lifted above the flag byte.
    const unsigned int shifted = (color & 0x00FFFFFFu) << 8u;
    if((g_R.lastConfig[127] & 0xFFFFFF00u) == shifted)
    {
        return; // identical to the active revision
    }
    g_R.lastConfig[127] = (g_R.lastConfig[127] & 0x000000FFu) | shifted;
    g_R.combinerDirty = true;
}

bool RendererStateBlockCapture(unsigned int token)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || token == 0)
    {
        return false;
    }
    RendererStateBlock* block = nullptr;
    for(auto& candidate : g_StateBlocks)
    {
        if(candidate.used && candidate.token == token)
        {
            block = &candidate;
            break;
        }
    }
    if(block == nullptr)
    {
        for(auto& candidate : g_StateBlocks)
        {
            if(!candidate.used)
            {
                block = &candidate;
                break;
            }
            if(block == nullptr || candidate.lastUse < block->lastUse)
            {
                block = &candidate;
            }
        }
        if(block->used && !g_StateBlockEvictLogged)
        {
            g_StateBlockEvictLogged = true;
            printf("VULKAN| renderer: state block registry full; evicting "
                   "token %u\n",
                   block->token);
        }
        block->token = token;
    }
    block->used = true;
    block->lastUse = ++g_StateBlockUseCounter;
    RendererStateSnapshot& snapshot = block->snapshot;
    for(unsigned int i = 0; i < 4; ++i)
    {
        snapshot.viewport[i] = g_R.viewport[i];
        snapshot.stageAlpha[i] = g_R.stageAlpha[i];
        snapshot.stageColor[i] = g_R.stageColor[i];
        snapshot.stageAddressU[i] = g_R.stageAddressU[i];
        snapshot.stageAddressV[i] = g_R.stageAddressV[i];
        snapshot.stageBorderColor[i] = g_R.stageBorderColor[i];
        snapshot.stageMagFilter[i] = g_R.stageMagFilter[i];
        snapshot.stageMinFilter[i] = g_R.stageMinFilter[i];
        snapshot.stageTextureKey[i] = g_R.stageTexture[i] != nullptr
                                          ? g_R.stageTexture[i]->key
                                          : nullptr;
        snapshot.stagePaletteKey[i] = g_R.stageTexture[i] ? g_R.stageTexture[i]->paletteKey : 0;
        snapshot.stageRenderTargetKey[i] = g_R.stageOverrideKey[i];
        snapshot.stageDepthKey[i] = g_R.stageDepthView[i] ? g_R.stageDepthKey[i] : nullptr;
        snapshot.stageShadow[i] = g_R.stageShadow[i];
    }
    snapshot.shadowFunc = g_R.shadowFunc;
    snapshot.stencil = g_R.stencil;
    snapshot.depthEnable = g_R.depthEnable;
    snapshot.depthWrite = g_R.depthWrite;
    snapshot.depthFunc = g_R.depthFunc;
    snapshot.blendEnable = g_R.blendEnable;
    snapshot.sourceBlend = g_R.sourceBlend;
    snapshot.destinationBlend = g_R.destinationBlend;
    snapshot.blendOp = g_R.blendOp;
    snapshot.textureFactor = g_R.textureFactor;
    snapshot.specularEnabled = g_R.specularEnabled;
    memcpy(snapshot.blendColor, g_R.blendColor, sizeof(g_R.blendColor));
    snapshot.colorWriteMask = g_R.colorWriteMask;
    snapshot.cullMode = g_R.cullMode;
    snapshot.alphaTest = g_R.alphaTest;
    snapshot.alphaRef = g_R.alphaRef;
    snapshot.alphaFunc = g_R.alphaFunc;
    snapshot.useCombiner = g_R.useCombiner;
    memcpy(snapshot.lastConfig, g_R.lastConfig, sizeof(snapshot.lastConfig));
    return true;
}

bool RendererStateBlockApply(unsigned int token)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || token == 0)
    {
        return false;
    }
    RendererStateBlock* block = nullptr;
    for(auto& candidate : g_StateBlocks)
    {
        if(candidate.used && candidate.token == token)
        {
            block = &candidate;
            break;
        }
    }
    if(block == nullptr)
    {
        return false;
    }
    block->lastUse = ++g_StateBlockUseCounter;
    const RendererStateSnapshot& snapshot = block->snapshot;
    for(unsigned int i = 0; i < 4; ++i)
    {
        g_R.viewport[i] = snapshot.viewport[i];
        g_R.stageAlpha[i] = snapshot.stageAlpha[i];
        g_R.stageColor[i] = snapshot.stageColor[i];
        g_R.stageAddressU[i] = snapshot.stageAddressU[i];
        g_R.stageAddressV[i] = snapshot.stageAddressV[i];
        g_R.stageBorderColor[i] = snapshot.stageBorderColor[i];
        g_R.stageMagFilter[i] = snapshot.stageMagFilter[i];
        g_R.stageMinFilter[i] = snapshot.stageMinFilter[i];
        // Re-resolve texture bindings by key: the entry the block captured
        // may have been evicted since; binding then falls back to white.
        g_R.stageOverrideView[i] = VK_NULL_HANDLE;
        g_R.stageTexture[i] = nullptr;
        g_R.stageOverrideKey[i] = nullptr;
        g_R.stageDepthView[i] = VK_NULL_HANDLE;
        if(snapshot.stageDepthKey[i] != nullptr)
        {
            RendererSetDepthStageTexture(i, snapshot.stageDepthKey[i], snapshot.stageShadow[i]);
        }
        else if(snapshot.stageRenderTargetKey[i] != nullptr)
        {
            for(unsigned int target = 0; target < g_R.rtTargetCount; ++target)
            {
                if(g_R.rtTargets[target].key ==
                   snapshot.stageRenderTargetKey[i])
                {
                    g_R.stageOverrideView[i] = g_R.rtTargets[target].view;
                    g_R.stageOverrideKey[i] = snapshot.stageRenderTargetKey[i];
                    break;
                }
            }
        }
        else if(snapshot.stageTextureKey[i] != nullptr)
        {
            for(auto& entry : g_R.textures)
            {
                if(entry.key == snapshot.stageTextureKey[i] && entry.paletteKey == snapshot.stagePaletteKey[i])
                {
                    entry.lastUse = ++g_R.textureUseCounter;
                    g_R.stageTexture[i] = &entry;
                    break;
                }
            }
        }
    }
    g_R.shadowFunc = snapshot.shadowFunc;
    g_R.stencil = snapshot.stencil;
    g_R.depthEnable = snapshot.depthEnable;
    g_R.depthWrite = snapshot.depthWrite;
    g_R.depthFunc = snapshot.depthFunc;
    g_R.blendEnable = snapshot.blendEnable;
    g_R.sourceBlend = snapshot.sourceBlend;
    g_R.destinationBlend = snapshot.destinationBlend;
    g_R.blendOp = snapshot.blendOp;
    g_R.textureFactor = snapshot.textureFactor;
    g_R.specularEnabled = snapshot.specularEnabled;
    memcpy(g_R.blendColor, snapshot.blendColor, sizeof(g_R.blendColor));
    g_R.colorWriteMask = snapshot.colorWriteMask;
    g_R.cullMode = snapshot.cullMode;
    g_R.alphaTest = snapshot.alphaTest;
    g_R.alphaRef = snapshot.alphaRef;
    g_R.alphaFunc = snapshot.alphaFunc;
    g_R.useCombiner = snapshot.useCombiner;
    memcpy(g_R.lastConfig, snapshot.lastConfig, sizeof(g_R.lastConfig));
    // Restoring bypasses the Set* dedupe paths; force the next draw to
    // record a fresh combiner ring slot for the restored revision.
    g_R.combinerDirty = true;
    return true;
}

void RendererStateBlockDelete(unsigned int token)
{
    RendererLockScope rendererLock;
    for(auto& block : g_StateBlocks)
    {
        if(block.used && block.token == token)
        {
            block.used = false;
            block.token = 0;
            return;
        }
    }
}

bool RendererRebindStageTexture(unsigned int stage, void* key)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || stage >= 4)
    {
        return false;
    }
    g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
    g_R.stageOverrideKey[stage] = nullptr;
    g_R.stageDepthView[stage] = VK_NULL_HANDLE;
    if(key == nullptr)
    {
        g_R.stageTexture[stage] = nullptr;
        return true;
    }
    for(auto& entry : g_R.textures)
    {
        if(entry.key == key && !entry.paletteKey)
        {
            entry.lastUse = ++g_R.textureUseCounter;
            g_R.stageTexture[stage] = &entry;
            return true;
        }
    }
    // Not cached (evicted since the block captured it): bind white.
    g_R.stageTexture[stage] = nullptr;
    return false;
}

void RendererReleaseTexture(void* key)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || key == nullptr)
    {
        return;
    }
    for(auto& entry : g_R.textures)
    {
        if(entry.key == key && entry.image != VK_NULL_HANDLE)
        {
            // No recorded work may outlive the destroyed upload: submit
            // first (the same discipline as eviction and growth).
            if(!SubmitFrame())
            {
                g_R.valid = false;
                return;
            }
            DestroyTextureEntry(&entry);
        }
    }
    // Slice C: a released texture also kills the render target its level-0
    // surface backs (the RT entry keyed by the owning texture). Release the
    // whole entry; the colour surface's own release is a no-op then.
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].textureKey == key)
        {
            RendererReleaseRenderTarget(g_R.rtTargets[i].key);
            return;
        }
    }
}

void RendererReleaseRenderTarget(void* key)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || key == nullptr)
    {
        return;
    }
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].key != key)
        {
            continue;
        }
        if(!SubmitFrame())
        {
            g_R.valid = false;
            return;
        }
        const VkImageView view = g_R.rtTargets[i].view;
        // Stage override views referencing the destroyed target revert to
        // the ordinary stage texture (the next bind re-resolves).
        for(unsigned int stage = 0; stage < 4; ++stage)
        {
            if(g_R.stageOverrideView[stage] == view)
            {
                g_R.stageOverrideView[stage] = VK_NULL_HANDLE;
            }
            if(g_R.stageOverrideKey[stage] == key)
            {
                g_R.stageOverrideKey[stage] = nullptr;
            }
        }
        DestroyRenderTargetEntry(g_R.rtTargets[i]);
        // Keep the registry dense: move the last entry into the hole. A
        // current-target index is fixed up before the released entry's
        // fall-back to main is applied.
        const bool wasCurrent = (g_R.rtCurrent == static_cast<int>(i));
        const unsigned int last = g_R.rtTargetCount - 1;
        if(i != last)
        {
            g_R.rtTargets[i] = g_R.rtTargets[last];
            if(g_R.rtCurrent == static_cast<int>(last))
            {
                g_R.rtCurrent = static_cast<int>(i);
            }
        }
        g_R.rtTargetCount = last;
        if(wasCurrent)
        {
            g_R.rtCurrent = -1;
        }
        return;
    }
}

bool RendererHasPendingFrame()
{
    RendererLockScope rendererLock;
    return g_R.frameOpen;
}

bool RendererEndFrameForPresent()
{
    RendererLockScope rendererLock;
    return SubmitFrame();
}

namespace
{
// Submits the pending batch, then copies one color target into dst through
// the bounded readback staging buffer. Caller holds the renderer lock.
bool ReadTargetImage(VkImage image, unsigned int readWidth,
                     unsigned int readHeight, void* dst, unsigned int pitch)
{
    if(!g_R.valid || dst == nullptr || image == VK_NULL_HANDLE)
    {
        return false;
    }
    if(!readWidth || !readHeight || pitch / 4 < readWidth ||
       static_cast<VkDeviceSize>(readWidth) * readHeight >
           static_cast<VkDeviceSize>(g_R.width) * g_R.height * kReadbackSamples)
    {
        return false;
    }
    const TargetReadback readback{ image, readWidth, readHeight, dst, pitch };
    if(!g_R.frameOpen && g_R.readbackImage == image && g_R.readbackWidth == readWidth &&
       g_R.readbackHeight == readHeight)
    {
        CopyReadback(readback);
        return true;
    }
    if(!OpenFrame() || !SubmitFrame(&readback))
    {
        g_R.valid = false;
        return false;
    }
    return true;
}

// Uploads writeWidth x writeHeight BGRA8 rows from host memory into a
// target image through the texture staging buffer, synchronously. Caller
// holds the renderer lock.
bool WriteTargetImage(VkImage image, unsigned int writeWidth,
                      unsigned int writeHeight, const void* source,
                      unsigned int pitch)
{
    if(!g_R.valid || source == nullptr || image == VK_NULL_HANDLE ||
       writeWidth == 0 || writeHeight == 0 || pitch < writeWidth * 4)
    {
        return false;
    }
    g_R.readbackImage = VK_NULL_HANDLE;
    // Drain guest draws and clears first: the upload reuses the staging
    // ring from its start and must not overtake queued work.
    if(!SubmitFrame())
    {
        g_R.valid = false;
        return false;
    }
    const VkDeviceSize bytes =
        static_cast<VkDeviceSize>(writeWidth) * writeHeight * 4;
    if(!EnsureTextureStaging(bytes))
    {
        return false;
    }
    for(unsigned int row = 0; row < writeHeight; ++row)
    {
        memcpy(static_cast<char*>(g_R.textureMapped) +
                   static_cast<size_t>(row) * writeWidth * 4,
               static_cast<const char*>(source) + static_cast<size_t>(row) * pitch,
               writeWidth * 4);
    }
    g_R.textureCursor = bytes;

    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g_R.commandBuffer, 0);
    if(vkBeginCommandBuffer(g_R.commandBuffer, &begin) != VK_SUCCESS)
    {
        return false;
    }
    // Targets live in GENERAL (attachment, clear and readback layout); the
    // broad masks cover every earlier writer across the submission boundary.
    VkImageMemoryBarrier toDst = {};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = image;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.levelCount = 1;
    toDst.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);
    VkBufferImageCopy region = {};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = { writeWidth, writeHeight, 1 };
    vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging, image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier toGeneral = toDst;
    toGeneral.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toGeneral.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    toGeneral.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toGeneral);
    vkEndCommandBuffer(g_R.commandBuffer);
    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g_R.commandBuffer;
    if(vkQueueSubmit(g_R.queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        g_R.valid = false;
        return false;
    }
    vkQueueWaitIdle(g_R.queue);
    return true;
}
} // namespace

void RendererCurrentTargetSize(unsigned int* width, unsigned int* height)
{
    RendererLockScope rendererLock;
    const bool boundTarget = g_R.rtCurrent >= 0;
    if(width != nullptr)
    {
        *width = boundTarget ? g_R.rtTargets[g_R.rtCurrent].width : g_R.width;
    }
    if(height != nullptr)
    {
        *height =
            boundTarget ? g_R.rtTargets[g_R.rtCurrent].height : g_R.height;
    }
}

bool RendererReadTarget(void* dst, unsigned int pitch)
{
    RendererLockScope rendererLock;
    if(g_R.rtCurrent >= 0)
    {
        const auto& target = g_R.rtTargets[g_R.rtCurrent];
        return ReadTargetImage(target.image, target.width, target.height, dst,
                               pitch);
    }
    return ReadTargetImage(g_R.target, g_R.width, g_R.height, dst, pitch);
}

bool RendererReadMainTarget(void* dst, unsigned int pitch)
{
    RendererLockScope rendererLock;
    return ReadTargetImage(g_R.target, g_R.width, g_R.height, dst, pitch);
}

// Reads a keyed registry target's pixels (BGRA8 rows) into dst. Returns
// false when no target is registered under the key or the requested extent
// exceeds the target -- the caller falls back to the host surface, which
// holds stale content for render targets but is authoritative otherwise.
bool RendererReadTargetPixels(void* key, void* dst, unsigned int pitch,
                              unsigned int width, unsigned int height)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || key == nullptr)
    {
        return false;
    }
    for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
    {
        if(g_R.rtTargets[i].key == key)
        {
            const auto& target = g_R.rtTargets[i];
            if(width == 0 || height == 0 || target.width < width ||
               target.height < height)
            {
                return false;
            }
            return ReadTargetImage(target.image, width, height, dst, pitch);
        }
    }
    return false;
}

bool RendererWriteTargetPixels(void* key, const void* source, unsigned int pitch,
                               unsigned int width, unsigned int height)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || source == nullptr || width == 0 || height == 0)
    {
        return false;
    }
    VkImage image = VK_NULL_HANDLE;
    unsigned int targetWidth = 0;
    unsigned int targetHeight = 0;
    if(key == nullptr)
    {
        image = g_R.target;
        targetWidth = g_R.width;
        targetHeight = g_R.height;
    }
    else
    {
        for(unsigned int i = 0; i < g_R.rtTargetCount; ++i)
        {
            if(g_R.rtTargets[i].key == key)
            {
                image = g_R.rtTargets[i].image;
                targetWidth = g_R.rtTargets[i].width;
                targetHeight = g_R.rtTargets[i].height;
                break;
            }
        }
    }
    if(image == VK_NULL_HANDLE || targetWidth < width || targetHeight < height)
    {
        return false;
    }
    return WriteTargetImage(image, width, height, source, pitch);
}

bool RendererComposeOverlay(const void* pixels, unsigned int width,
                            unsigned int height, unsigned int pitch)
{
    RendererLockScope rendererLock;
    if(!g_R.valid || pixels == nullptr || width == 0 || height == 0 ||
       width > 4096 || height > 4096 || pitch < width * 4)
    {
        return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
    if(bytes > 16 * 1024 * 1024)
    {
        return false;
    }
    // Drain guest draws/clears before reusing upload memory or resizing the
    // dedicated video image. Presentation already uses this synchronous queue.
    if(!SubmitFrame())
    {
        g_R.valid = false;
        return false;
    }
    auto& overlay = g_R.overlayTexture;
    if(overlay.width != width || overlay.height != height)
    {
        DestroyTextureEntry(&overlay);
    }
    if(overlay.image == VK_NULL_HANDLE)
    {
        VkImageCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_B8G8R8A8_UNORM;
        info.extent = { width, height, 1 };
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if(vkCreateImage(g_R.device, &info, nullptr, &overlay.image) != VK_SUCCESS)
        {
            return false;
        }
        VkMemoryRequirements requirements = {};
        vkGetImageMemoryRequirements(g_R.device, overlay.image, &requirements);
        if(!AllocateDeviceMemory(&overlay.memory, requirements.size,
                                 requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
           vkBindImageMemory(g_R.device, overlay.image, overlay.memory, 0) != VK_SUCCESS)
        {
            DestroyTextureEntry(&overlay);
            return false;
        }
        overlay.width = width;
        overlay.height = height;
    }
    if(!EnsureTextureStaging(bytes) || !OpenFrame())
    {
        return false;
    }
    for(unsigned int row = 0; row < height; ++row)
    {
        memcpy(static_cast<char*>(g_R.textureMapped) + static_cast<size_t>(row) * width * 4,
               static_cast<const char*>(pixels) + static_cast<size_t>(row) * pitch, width * 4);
    }
    g_R.textureCursor = bytes;

    VkImageMemoryBarrier upload = {};
    upload.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    upload.srcAccessMask = overlay.uploaded ? VK_ACCESS_TRANSFER_READ_BIT : 0;
    upload.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    upload.oldLayout = overlay.uploaded ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                        : VK_IMAGE_LAYOUT_UNDEFINED;
    upload.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    upload.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    upload.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    upload.image = overlay.image;
    upload.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    upload.subresourceRange.levelCount = 1;
    upload.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &upload);
    VkBufferImageCopy copy = {};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = { width, height, 1 };
    vkCmdCopyBufferToImage(g_R.commandBuffer, g_R.textureStaging, overlay.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    VkImageMemoryBarrier barriers[2] = { upload, upload };
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[1].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barriers[1].image = g_R.target;
    vkCmdPipelineBarrier(g_R.commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

    VkImageBlit blit = {};
    blit.srcSubresource = copy.imageSubresource;
    blit.dstSubresource = copy.imageSubresource;
    blit.srcOffsets[1] = { static_cast<int>(width), static_cast<int>(height), 1 };
    blit.dstOffsets[1] = { static_cast<int>(g_R.width), static_cast<int>(g_R.height), 1 };
    vkCmdBlitImage(g_R.commandBuffer, overlay.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g_R.target, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
    overlay.uploaded = true;
    g_R.gpuWroteTarget = true;
    return true;
}

bool RendererCopyToSwapchain(std::uint64_t swapchainImageHandle,
                             unsigned int imageWidth, unsigned int imageHeight,
                             std::uint64_t acquireSemaphoreHandle, PresentPacing* pacing)
{
    RendererLockScope rendererLock;
    const VkImage swapchainImage = static_cast<VkImage>(swapchainImageHandle);
    if(!g_R.valid || swapchainImage == VK_NULL_HANDLE)
    {
        return false;
    }
    const PresentTarget target{ swapchainImage, imageWidth, imageHeight,
                                static_cast<VkSemaphore>(acquireSemaphoreHandle), pacing };
    if(!OpenFrame() || !SubmitFrame(nullptr, &target))
    {
        g_R.valid = false;
        return false;
    }
    return true;
}

void RendererShutdownAfterDeviceLoss()
{
    g_R.valid = false;
}

} // namespace vulkan
} // namespace d3d8
} // namespace cxbx
