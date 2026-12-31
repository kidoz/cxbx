// The D3D8 HLE's device object without a host Direct3D runtime (see
// native_device.h). Nothing here throws across the interface boundary:
// allocations that fail report D3DERR_OUTOFVIDEOMEMORY or leave the state
// unchanged.
#include "native_device.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

namespace cxbx
{
namespace d3d8
{
namespace native
{

namespace
{

constexpr UINT kAdapterRefreshRate = 60;
constexpr UINT kReportedFreeTextureMemory = 64u * 1024u * 1024u;
constexpr std::size_t kConstantBytes = 4 * sizeof(float);
constexpr UINT kMaxResourceExtent = 4096; // the NV2A texture limit
constexpr UINT kMaxResourceBytes = 64u * 1024u * 1024u;

// The largest point size the captured host runtime reported (0x44FFFE00).
constexpr float kMaxPointSize = 2047.9375f;

DWORD FloatBits(float value)
{
    DWORD bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// row-major (a * b) as D3D8's MultiplyTransform applies it: `a` first.
D3DMATRIX MultiplyMatrices(const D3DMATRIX& a, const D3DMATRIX& b)
{
    D3DMATRIX result = {};
    for(int row = 0; row < 4; ++row)
    {
        for(int column = 0; column < 4; ++column)
        {
            result.m[row][column] =
                a.m[row][0] * b.m[0][column] + a.m[row][1] * b.m[1][column] +
                a.m[row][2] * b.m[2][column] + a.m[row][3] * b.m[3][column];
        }
    }
    return result;
}

D3DMATRIX IdentityMatrix()
{
    D3DMATRIX matrix = {};
    matrix._11 = 1.0f;
    matrix._22 = 1.0f;
    matrix._33 = 1.0f;
    matrix._44 = 1.0f;
    return matrix;
}

bool SameLayout(const FormatLayout& a, const FormatLayout& b)
{
    return a.IsKnown() && b.IsKnown() && a.texelBytes == b.texelBytes &&
           a.blockWidth == b.blockWidth && a.blockHeight == b.blockHeight &&
           a.blockBytes == b.blockBytes;
}

bool IsTextureKind(D3DRESOURCETYPE type)
{
    return type == D3DRTYPE_TEXTURE || type == D3DRTYPE_CUBETEXTURE ||
           type == D3DRTYPE_VOLUMETEXTURE;
}

// A partial last block is safe only when it ends at both image edges.
bool ValidCopyRange(LONG first, LONG last, LONG destination, UINT sourceExtent,
                    UINT destinationExtent, UINT blockSize)
{
    if(first < 0 || last <= first || static_cast<UINT>(last) > sourceExtent ||
       destination < 0 || static_cast<UINT>(destination) >= destinationExtent)
    {
        return false;
    }
    const UINT length = static_cast<UINT>(last - first);
    const UINT available = destinationExtent - static_cast<UINT>(destination);
    return length <= available && static_cast<UINT>(first) % blockSize == 0 &&
           static_cast<UINT>(destination) % blockSize == 0 &&
           (length % blockSize == 0 || (static_cast<UINT>(last) == sourceExtent && length == available));
}

struct IndexBinding
{
    ::IDirect3DIndexBuffer8* buffer;
    UINT baseVertexIndex;
};

constexpr std::size_t BytesPerItem(StateKind kind)
{
    switch(kind)
    {
        case StateKind::Transform:
            return sizeof(D3DMATRIX);
        case StateKind::Viewport:
            return sizeof(D3DVIEWPORT8);
        case StateKind::Material:
            return sizeof(D3DMATERIAL8);
        case StateKind::ClipPlane:
            return kConstantBytes;
        case StateKind::ClipStatus:
            return sizeof(D3DCLIPSTATUS8);
        case StateKind::Light:
            return sizeof(D3DLIGHT8);
        case StateKind::Stream:
            return sizeof(DeviceState::Stream);
        case StateKind::Indices:
            return sizeof(IndexBinding);
        case StateKind::Texture:
            return sizeof(::IDirect3DBaseTexture8*);
        case StateKind::VertexShaderConstant:
        case StateKind::PixelShaderConstant:
            return kConstantBytes;
        case StateKind::RenderState:
        case StateKind::TextureStageState:
        case StateKind::LightEnable:
        case StateKind::VertexShader:
        case StateKind::PixelShader:
            break;
    }
    return sizeof(DWORD);
}

// Staging rows are tightly packed. A row spans one block in height.
struct CopyShape
{
    UINT rowBytes;
    UINT rowCount;
    bool backendCompatible;
};

// Writes `rowCount` tightly packed rows of `rowBytes` bytes into a region
// at the top-left corner of `rect` of a CPU image.
void CopyRowsToImage(LevelImage& image, const RECT& rect, UINT rowCount, UINT rowBytes,
                     const std::uint8_t* rows)
{
    const auto offset = image.OffsetOf(static_cast<UINT>(rect.left), static_cast<UINT>(rect.top), 0);
    auto* bytes = static_cast<std::uint8_t*>(image.Bytes()) + offset;
    for(UINT row = 0; row < rowCount; ++row)
    {
        std::memcpy(bytes + static_cast<std::size_t>(row) * image.pitch,
                    rows + static_cast<std::size_t>(row) * rowBytes, rowBytes);
    }
}

// Backend serve of a surface region. False when the surface is not a
// backend target, the hooks are missing, or the backend has no target under
// the surface's key; the caller then falls back to CPU storage, so a
// target the backend cannot reach degrades to its (possibly stale) image
// instead of failing the copy.
bool ReadBackendRect(const BackendHooks& hooks, Surface& surface, const RECT& rect,
                     UINT rowBytes, UINT rowCount, std::uint8_t* rows)
{
    if(!surface.IsBackendTarget())
    {
        return false;
    }
    const D3DSURFACE_DESC& description = surface.Description();
    if(description.Width == 0 || description.Height == 0)
    {
        return false;
    }
    const UINT pitch = description.Width * 4;
    std::vector<std::uint8_t> target(static_cast<std::size_t>(pitch) * description.Height);
    if(hooks.readTarget == nullptr ||
       !hooks.readTarget(surface.TargetKey(), target.data(), pitch, description.Width,
                         description.Height))
    {
        return false;
    }
    for(UINT row = 0; row < rowCount; ++row)
    {
        std::memcpy(rows + static_cast<std::size_t>(row) * rowBytes,
                    target.data() +
                        static_cast<std::size_t>(rect.top + row) * pitch +
                        static_cast<std::size_t>(rect.left) * 4,
                    rowBytes);
    }
    return true;
}

bool WriteBackendRect(const BackendHooks& hooks, Surface& surface, const RECT& rect,
                      UINT rowBytes, UINT rowCount, const std::uint8_t* rows)
{
    if(!surface.IsBackendTarget())
    {
        return false;
    }
    const D3DSURFACE_DESC& description = surface.Description();
    const UINT pitch = description.Width * 4;
    const bool whole = rect.left == 0 && rect.top == 0 &&
                       static_cast<UINT>(rect.right) == description.Width &&
                       static_cast<UINT>(rect.bottom) == description.Height;
    if(whole)
    {
        return hooks.writeTarget != nullptr &&
               hooks.writeTarget(surface.TargetKey(), rows, pitch, description.Width,
                                 description.Height);
    }
    // A partial write reads the target back, patches the rows and uploads
    // the whole image again.
    if(hooks.readTarget == nullptr || description.Width == 0 || description.Height == 0)
    {
        return false;
    }
    std::vector<std::uint8_t> target(static_cast<std::size_t>(pitch) * description.Height);
    if(!hooks.readTarget(surface.TargetKey(), target.data(), pitch, description.Width,
                         description.Height))
    {
        return false;
    }
    for(UINT row = 0; row < rowCount; ++row)
    {
        std::memcpy(target.data() +
                        static_cast<std::size_t>(rect.top + row) * pitch +
                        static_cast<std::size_t>(rect.left) * 4,
                    rows + static_cast<std::size_t>(row) * rowBytes, rowBytes);
    }
    return hooks.writeTarget(surface.TargetKey(), target.data(), pitch, description.Width,
                             description.Height);
}

// Copies `rowCount` rows of `rowBytes` bytes out of a surface region: from
// the backend when it holds the surface, else from the CPU image.
// `backendMissed` is set when the surface is a backend target the backend
// could not serve, so the rows came from (possibly stale) CPU storage.
bool ReadSurfaceRect(const BackendHooks& hooks, Surface& surface, const RECT& rect,
                     CopyShape shape, std::uint8_t* rows, bool* backendMissed)
{
    const auto [rowBytes, rowCount, backendCompatible] = shape;
    if(backendCompatible)
    {
        if(ReadBackendRect(hooks, surface, rect, rowBytes, rowCount, rows))
        {
            return true;
        }
        if(surface.IsBackendTarget())
        {
            *backendMissed = true;
        }
    }
    LevelImage* image = surface.Image();
    if(image == nullptr)
    {
        return false;
    }
    const auto offset = image->OffsetOf(static_cast<UINT>(rect.left), static_cast<UINT>(rect.top), 0);
    const auto* bytes = static_cast<const std::uint8_t*>(image->Bytes()) + offset;
    for(UINT row = 0; row < rowCount; ++row)
    {
        std::memcpy(rows + static_cast<std::size_t>(row) * rowBytes,
                    bytes + static_cast<std::size_t>(row) * image->pitch,
                    rowBytes);
    }
    return true;
}

// Copies `rowCount` rows of `rowBytes` bytes into a surface region. A
// backend target receives the rows through the backend (so they reach the
// rendered image) and, like every other surface, its CPU image keeps a
// mirror: a later lock or texture upload reads it.
// `backendMissed` is set when the surface is a backend target the backend
// could not serve, so the rows only reached CPU storage.
bool WriteSurfaceRect(const BackendHooks& hooks, Surface& surface, const RECT& rect,
                      CopyShape shape, const std::uint8_t* rows, bool* backendMissed)
{
    const auto [rowBytes, rowCount, backendCompatible] = shape;
    if(backendCompatible)
    {
        if(WriteBackendRect(hooks, surface, rect, rowBytes, rowCount, rows))
        {
            // The mirror is best effort: without CPU storage the backend
            // still holds the rows.
            if(LevelImage* image = surface.Image())
            {
                CopyRowsToImage(*image, rect, rowCount, rowBytes, rows);
            }
            return true;
        }
        if(surface.IsBackendTarget())
        {
            *backendMissed = true;
        }
    }
    LevelImage* image = surface.Image();
    if(image == nullptr)
    {
        return false;
    }
    CopyRowsToImage(*image, rect, rowCount, rowBytes, rows);
    return true;
}

// The packed texel a clear writes for a color, per format.
void PackColor(D3DFORMAT format, D3DCOLOR color, std::uint8_t* texel, UINT texelBytes)
{
    const UINT red = (color >> 16u) & 0xFFu;
    const UINT green = (color >> 8u) & 0xFFu;
    const UINT blue = color & 0xFFu;
    const UINT alpha = (color >> 24u) & 0xFFu;
    DWORD packed = color;
    switch(format)
    {
        case D3DFMT_R5G6B5:
            packed = ((red >> 3u) << 11u) | ((green >> 2u) << 5u) | (blue >> 3u);
            break;
        case D3DFMT_X1R5G5B5:
            packed = ((red >> 3u) << 10u) | ((green >> 3u) << 5u) | (blue >> 3u);
            break;
        case D3DFMT_A1R5G5B5:
            packed = ((alpha >> 7u) << 15u) | ((red >> 3u) << 10u) | ((green >> 3u) << 5u) |
                     (blue >> 3u);
            break;
        case D3DFMT_A4R4G4B4:
            packed = ((alpha >> 4u) << 12u) | ((red >> 4u) << 8u) | ((green >> 4u) << 4u) |
                     (blue >> 4u);
            break;
        case D3DFMT_X4R4G4B4:
            packed = ((red >> 4u) << 8u) | ((green >> 4u) << 4u) | (blue >> 4u);
            break;
        case D3DFMT_A8:
            packed = alpha;
            break;
        case D3DFMT_L8:
            packed = (red + green + blue) / 3;
            break;
        default:
            break;
    }
    std::memset(texel, 0, texelBytes);
    std::memcpy(texel, &packed, texelBytes < sizeof(packed) ? texelBytes : sizeof(packed));
}

// The packed texel a clear writes for a depth and stencil value.
void PackDepth(D3DFORMAT format, float z, DWORD stencil, std::uint8_t* texel, UINT texelBytes)
{
    const float clamped = z < 0.0f ? 0.0f : (z > 1.0f ? 1.0f : z);
    DWORD packed = 0;
    switch(format)
    {
        case D3DFMT_D24S8:
            packed = (static_cast<DWORD>(clamped * 16777215.0f) << 8u) | (stencil & 0xFFu);
            break;
        case D3DFMT_D24X4S4:
            packed = (static_cast<DWORD>(clamped * 16777215.0f) << 8u) | (stencil & 0xFu);
            break;
        case D3DFMT_D24X8:
        case D3DFMT_D32:
            packed = static_cast<DWORD>(clamped * 4294967295.0f);
            break;
        case D3DFMT_D16:
        case D3DFMT_D16_LOCKABLE:
            packed = static_cast<DWORD>(clamped * 65535.0f);
            break;
        case D3DFMT_D15S1:
            packed = (static_cast<DWORD>(clamped * 32767.0f) << 1u) | (stencil & 0x1u);
            break;
        default:
            break;
    }
    std::memset(texel, 0, texelBytes);
    std::memcpy(texel, &packed, texelBytes < sizeof(packed) ? texelBytes : sizeof(packed));
}

// Fills the given rectangles (clipped to the surface; all of it when there
// are none) of a CPU surface with a packed texel. False for a format
// without storage.
bool FillCpuSurface(Surface& surface, const RECT* rects, UINT rectCount,
                    const std::uint8_t* texel, UINT texelBytes)
{
    LevelImage* image = surface.Image();
    if(image == nullptr)
    {
        return false;
    }
    std::uint8_t* bytes = static_cast<std::uint8_t*>(image->Bytes());
    const auto fill = [&](const RECT& rect)
    {
        const LONG left = rect.left < 0 ? 0 : rect.left;
        const LONG top = rect.top < 0 ? 0 : rect.top;
        const LONG right = rect.right > static_cast<LONG>(image->width)
                               ? static_cast<LONG>(image->width)
                               : rect.right;
        const LONG bottom = rect.bottom > static_cast<LONG>(image->height)
                                ? static_cast<LONG>(image->height)
                                : rect.bottom;
        for(LONG y = top; y < bottom; ++y)
        {
            std::uint8_t* row = bytes + image->OffsetOf(static_cast<UINT>(left),
                                                        static_cast<UINT>(y), 0);
            for(LONG x = left; x < right; ++x)
            {
                std::memcpy(row, texel, texelBytes);
                row += texelBytes;
            }
        }
    };
    if(rectCount == 0)
    {
        const RECT whole = { 0, 0, static_cast<LONG>(image->width),
                             static_cast<LONG>(image->height) };
        fill(whole);
        return true;
    }
    for(UINT index = 0; index < rectCount; ++index)
    {
        fill(rects[index]);
    }
    return true;
}

// Fills `rects` (clipped to the image, all of it when there are none) of a
// packed 32-bit color image with `color`.
void FillColorRects(std::uint8_t* image, UINT pitch, UINT width, UINT height,
                    const RECT* rects, UINT rectCount, D3DCOLOR color)
{
    const auto fill = [&](const RECT& rect)
    {
        const LONG left = rect.left < 0 ? 0 : rect.left;
        const LONG top = rect.top < 0 ? 0 : rect.top;
        const LONG right = rect.right > static_cast<LONG>(width)
                               ? static_cast<LONG>(width)
                               : rect.right;
        const LONG bottom = rect.bottom > static_cast<LONG>(height)
                                ? static_cast<LONG>(height)
                                : rect.bottom;
        for(LONG y = top; y < bottom; ++y)
        {
            std::uint8_t* row = image + static_cast<std::size_t>(y) * pitch +
                                static_cast<std::size_t>(left) * 4;
            for(LONG x = left; x < right; ++x)
            {
                std::memcpy(row, &color, sizeof(color));
                row += 4;
            }
        }
    };
    if(rectCount == 0)
    {
        fill(RECT{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) });
        return;
    }
    for(UINT index = 0; index < rectCount; ++index)
    {
        fill(rects[index]);
    }
}

} // namespace

struct StateBlock
{
    struct Entry
    {
        StateKind kind;
        DWORD index;
        DWORD count;
        DWORD offset; // into data
    };

    std::vector<Entry> entries;
    std::vector<std::uint8_t> data;
    bool resetsFirst = false;
    bool truncated = false;
};

namespace
{

void AppendEntry(StateBlock* block, StateKind kind, DWORD index, DWORD count, const void* value)
{
    if(block->truncated)
    {
        return;
    }
    try
    {
        block->entries.push_back(StateBlock::Entry{
            kind, index, count, static_cast<DWORD>(block->data.size()) });
        const std::uint8_t* bytes = static_cast<const std::uint8_t*>(value);
        block->data.insert(block->data.end(), bytes, bytes + BytesPerItem(kind) * count);
    }
    catch(const std::bad_alloc&)
    {
        block->truncated = true;
    }
}

// Zeroes the bound-resource pointer of an entry that refers to
// `resourceInterface`.
void ForgetBlockEntry(StateBlock* block, const StateBlock::Entry& entry, void* resourceInterface)
{
    void* pointer = nullptr;
    if(entry.kind != StateKind::Texture && entry.kind != StateKind::Stream &&
       entry.kind != StateKind::Indices)
    {
        return;
    }
    if(entry.offset + sizeof(pointer) > block->data.size())
    {
        return;
    }
    std::memcpy(&pointer, block->data.data() + entry.offset, sizeof(pointer));
    if(pointer != resourceInterface)
    {
        return;
    }
    std::memset(block->data.data() + entry.offset, 0, sizeof(pointer));
}

} // namespace

const DeviceState& DefaultState()
{
    static const DeviceState state = []
    {
        DeviceState defaults;
        defaults.transforms.fill(IdentityMatrix());
        const auto renderState = [&defaults](D3DRENDERSTATETYPE state, DWORD value)
        {
            defaults.renderStates[state] = value;
        };
        const auto renderStateFloat = [&renderState](D3DRENDERSTATETYPE state, float value)
        {
            renderState(state, FloatBits(value));
        };
        // The device is created with its implicit depth buffer, and depth
        // testing starts enabled with one attached.
        renderState(D3DRS_ZENABLE, D3DZB_TRUE);
        renderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        renderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
        renderState(D3DRS_ZWRITEENABLE, TRUE);
        renderState(D3DRS_ALPHATESTENABLE, FALSE);
        renderState(D3DRS_LASTPIXEL, TRUE);
        renderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        renderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
        renderState(D3DRS_CULLMODE, D3DCULL_CCW);
        renderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        renderState(D3DRS_ALPHAREF, 0);
        renderState(D3DRS_ALPHAFUNC, D3DCMP_ALWAYS);
        renderState(D3DRS_DITHERENABLE, FALSE);
        renderState(D3DRS_ALPHABLENDENABLE, FALSE);
        renderState(D3DRS_FOGENABLE, FALSE);
        renderState(D3DRS_SPECULARENABLE, FALSE);
        renderState(D3DRS_ZVISIBLE, 0);
        renderState(D3DRS_FOGCOLOR, 0);
        renderState(D3DRS_FOGTABLEMODE, D3DFOG_NONE);
        renderStateFloat(D3DRS_FOGSTART, 0.0f);
        renderStateFloat(D3DRS_FOGEND, 1.0f);
        renderStateFloat(D3DRS_FOGDENSITY, 1.0f);
        renderState(D3DRS_EDGEANTIALIAS, FALSE);
        renderState(D3DRS_ZBIAS, 0);
        renderState(D3DRS_RANGEFOGENABLE, FALSE);
        renderState(D3DRS_STENCILENABLE, FALSE);
        renderState(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
        renderState(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
        renderState(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
        renderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
        renderState(D3DRS_STENCILREF, 0);
        renderState(D3DRS_STENCILMASK, 0xFFFFFFFFu);
        renderState(D3DRS_STENCILWRITEMASK, 0xFFFFFFFFu);
        renderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
        for(DWORD wrap = D3DRS_WRAP0; wrap <= D3DRS_WRAP7; ++wrap)
        {
            renderState(static_cast<D3DRENDERSTATETYPE>(wrap), 0);
        }
        renderState(D3DRS_CLIPPING, TRUE);
        // The device proxy's one adjustment: the Xbox starts with
        // fixed-function lighting off.
        renderState(D3DRS_LIGHTING, FALSE);
        renderState(D3DRS_AMBIENT, 0);
        renderState(D3DRS_FOGVERTEXMODE, D3DFOG_NONE);
        renderState(D3DRS_COLORVERTEX, TRUE);
        renderState(D3DRS_LOCALVIEWER, TRUE);
        renderState(D3DRS_NORMALIZENORMALS, FALSE);
        renderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
        renderState(D3DRS_SPECULARMATERIALSOURCE, D3DMCS_COLOR2);
        renderState(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL);
        renderState(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
        renderState(D3DRS_VERTEXBLEND, D3DVBF_DISABLE);
        renderState(D3DRS_CLIPPLANEENABLE, 0);
        renderStateFloat(D3DRS_POINTSIZE, 1.0f);
        // The runtime the HLE observed reported this default as zero, not
        // the documented 1.0.
        renderStateFloat(D3DRS_POINTSIZE_MIN, 0.0f);
        renderState(D3DRS_POINTSIZE_MAX, FloatBits(kMaxPointSize));
        renderState(D3DRS_POINTSPRITEENABLE, FALSE);
        renderState(D3DRS_POINTSCALEENABLE, FALSE);
        renderStateFloat(D3DRS_POINTSCALE_A, 1.0f);
        renderStateFloat(D3DRS_POINTSCALE_B, 0.0f);
        renderStateFloat(D3DRS_POINTSCALE_C, 0.0f);
        renderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE);
        renderState(D3DRS_MULTISAMPLEMASK, 0xFFFFFFFFu);
        renderState(D3DRS_PATCHEDGESTYLE, D3DPATCHEDGE_DISCRETE);
        renderStateFloat(D3DRS_PATCHSEGMENTS, 1.0f);
        renderState(D3DRS_DEBUGMONITORTOKEN, 0);
        renderState(D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE);
        renderState(D3DRS_COLORWRITEENABLE, 0x0000000Fu);
        renderStateFloat(D3DRS_TWEENFACTOR, 0.0f);
        renderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        renderState(D3DRS_POSITIONORDER, D3DORDER_CUBIC);
        renderState(D3DRS_NORMALORDER, D3DORDER_LINEAR);

        for(UINT stage = 0; stage < kTextureStageCount; ++stage)
        {
            const auto stageState = [&defaults, stage](D3DTEXTURESTAGESTATETYPE type,
                                                       DWORD value)
            {
                defaults.textureStageStates[stage * kTextureStageStateCount + type] = value;
            };
            stageState(D3DTSS_COLOROP, stage == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE);
            stageState(D3DTSS_COLORARG1, D3DTA_TEXTURE);
            stageState(D3DTSS_COLORARG2, D3DTA_CURRENT);
            stageState(D3DTSS_COLORARG0, D3DTA_CURRENT);
            stageState(D3DTSS_ALPHAOP, stage == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE);
            stageState(D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            stageState(D3DTSS_ALPHAARG2, D3DTA_CURRENT);
            stageState(D3DTSS_ALPHAARG0, D3DTA_CURRENT);
            // The runtime the HLE observed reported CURRENT here, not the
            // documented TEMP.
            stageState(D3DTSS_RESULTARG, D3DTA_CURRENT);
            stageState(D3DTSS_TEXCOORDINDEX, stage);
            stageState(D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
            stageState(D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
            stageState(D3DTSS_ADDRESSW, D3DTADDRESS_WRAP);
            stageState(D3DTSS_MAGFILTER, D3DTEXF_POINT);
            stageState(D3DTSS_MINFILTER, D3DTEXF_POINT);
            stageState(D3DTSS_MIPFILTER, D3DTEXF_NONE);
            stageState(D3DTSS_MAXANISOTROPY, 1);
        }
        return defaults;
    }();
    return state;
}

Device* CreateDevice(const BackendHooks& hooks)
{
    return new(std::nothrow) Device(hooks);
}

Device::Device(const BackendHooks& hooks) : m_hooks(hooks), m_state(DefaultState())
{
}

Device::~Device()
{
    if(m_secondBackBuffer)
        m_secondBackBuffer->Release();
    // Surviving resources must not reach the device again.
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    for(Resource* resource : m_resources)
    {
        resource->m_device = nullptr;
    }
    m_resources.clear();
}

void Device::RegisterResource(Resource* resource)
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    m_resources.push_back(resource);
}

void Device::UnregisterResource(Resource* resource)
{
    // The resource is dying: drop it from the live state and from every
    // block, so no stored pointer can dangle.
    void* resourceInterface = resource->Interface();
    if(resourceInterface != nullptr)
    {
        std::lock_guard<std::mutex> stateLock(m_stateMutex);
        ForgetResource(resourceInterface);
    }
    std::lock_guard<std::mutex> resourceLock(m_resourceMutex);
    m_resources.erase(std::remove(m_resources.begin(), m_resources.end(), resource),
                      m_resources.end());
}

const std::vector<D3DDISPLAYMODE>& Device::AdapterModes()
{
    static const std::vector<D3DDISPLAYMODE> modes = []
    {
        std::size_t count = 0;
        // Qualified: the class member of the same name hides the table.
        const DisplayMode* table = ::cxbx::d3d8::native::AdapterModes(&count);
        std::vector<D3DDISPLAYMODE> list;
        for(std::size_t index = 0; index < count; ++index)
        {
            list.push_back(D3DDISPLAYMODE{ table[index].width, table[index].height,
                                           table[index].refreshRate,
                                           static_cast<D3DFORMAT>(table[index].format) });
        }
        return list;
    }();
    return modes;
}

void Device::FillCaps(D3DCAPS8* caps)
{
    if(caps == nullptr)
    {
        return;
    }
    *caps = {};
    const DeviceCaps reported = ReportedCaps();
    caps->DeviceType = static_cast<D3DDEVTYPE>(reported.deviceType);
    caps->AdapterOrdinal = 0;
    caps->PresentationIntervals = reported.presentationIntervals;
    caps->DevCaps = reported.devCaps;
    caps->MaxPointSize = reported.maxPointSize;
}

HRESULT Device::Initialize(UINT backBufferWidth, UINT backBufferHeight,
                           D3DFORMAT backBufferFormat, D3DFORMAT depthStencilFormat,
                           UINT backBufferCount)
{
    if(m_backBuffer != nullptr || backBufferWidth == 0 || backBufferHeight == 0 ||
       !LayoutOf(backBufferFormat).IsKnown())
    {
        return D3DERR_INVALIDCALL;
    }
    try
    {
        D3DSURFACE_DESC backBufferDescription = {};
        backBufferDescription.Format = backBufferFormat;
        backBufferDescription.Type = D3DRTYPE_SURFACE;
        backBufferDescription.Usage = D3DUSAGE_RENDERTARGET;
        backBufferDescription.Pool = D3DPOOL_DEFAULT;
        backBufferDescription.MultiSampleType = D3DMULTISAMPLE_NONE;
        backBufferDescription.Width = backBufferWidth;
        backBufferDescription.Height = backBufferHeight;
        m_backBuffer = new Surface(this, backBufferDescription, false);
        if(depthStencilFormat != D3DFMT_UNKNOWN)
        {
            if(!LayoutOf(depthStencilFormat).depthStencil)
            {
                m_backBuffer->Release();
                m_backBuffer = nullptr;
                return D3DERR_INVALIDCALL;
            }
            D3DSURFACE_DESC depthDescription = backBufferDescription;
            depthDescription.Format = depthStencilFormat;
            depthDescription.Usage = D3DUSAGE_DEPTHSTENCIL;
            m_depthStencil = new Surface(this, depthDescription, false);
        }
        if(backBufferCount == 2)
        {
            m_secondBackBuffer = new Surface(this, backBufferDescription, false);
        }
    }
    catch(...)
    {
        if(m_depthStencil != nullptr)
        {
            m_depthStencil->Release();
            m_depthStencil = nullptr;
        }
        if(m_backBuffer != nullptr)
        {
            m_backBuffer->Release();
            m_backBuffer = nullptr;
        }
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    m_backBufferWidth = backBufferWidth;
    m_backBufferHeight = backBufferHeight;
    m_backBufferFormat = backBufferFormat;
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_renderTarget = m_backBuffer;
    m_defaultViewport = {};
    m_defaultViewport.Width = backBufferWidth;
    m_defaultViewport.Height = backBufferHeight;
    m_defaultViewport.MaxZ = 1.0f;
    m_state.viewport = m_defaultViewport;
    return D3D_OK;
}

void Device::LogOnce(const char* message)
{
    if(m_hooks.log != nullptr && message != nullptr)
    {
        m_hooks.log(message);
    }
}

DWORD Device::MintToken()
{
    return m_nextToken++;
}

DWORD Device::MintShaderHandle()
{
    return m_nextShaderHandle++;
}

StateBlock* Device::FindStateBlock(DWORD token)
{
    for(const auto& entry : m_stateBlocks)
    {
        if(entry.first == token)
        {
            return entry.second.get();
        }
    }
    return nullptr;
}

void Device::Record(StateKind kind, DWORD index, const void* value, DWORD count)
{
    if(m_recording == nullptr)
    {
        return;
    }
    const bool wasTruncated = m_recording->truncated;
    AppendEntry(m_recording.get(), kind, index, count, value);
    if(!wasTruncated && m_recording->truncated)
    {
        LogOnce("state block recording ran out of memory; the block is incomplete");
    }
}

void Device::CaptureInto(StateBlock& block)
{
    StateBlock fresh;
    fresh.resetsFirst = true;
    const DeviceState& defaults = DefaultState();
    for(DWORD state = 0; state < kRenderStateCount; ++state)
    {
        if(m_state.renderStates[state] != defaults.renderStates[state])
        {
            AppendEntry(&fresh, StateKind::RenderState, state, 1, &m_state.renderStates[state]);
        }
    }
    for(DWORD index = 0; index < kTextureStageCount * kTextureStageStateCount; ++index)
    {
        if(m_state.textureStageStates[index] != defaults.textureStageStates[index])
        {
            AppendEntry(&fresh, StateKind::TextureStageState, index, 1,
                        &m_state.textureStageStates[index]);
        }
    }
    for(DWORD index = 0; index < kTransformCount; ++index)
    {
        if(std::memcmp(&m_state.transforms[index], &defaults.transforms[index],
                       sizeof(D3DMATRIX)) != 0)
        {
            AppendEntry(&fresh, StateKind::Transform, index, 1, &m_state.transforms[index]);
        }
    }
    if(std::memcmp(&m_state.viewport, &m_defaultViewport, sizeof(D3DVIEWPORT8)) != 0)
    {
        AppendEntry(&fresh, StateKind::Viewport, 0, 1, &m_state.viewport);
    }
    if(std::memcmp(&m_state.material, &defaults.material, sizeof(D3DMATERIAL8)) != 0)
    {
        AppendEntry(&fresh, StateKind::Material, 0, 1, &m_state.material);
    }
    for(DWORD index = 0; index < kClipPlaneCount; ++index)
    {
        const float* plane = &m_state.clipPlanes[index * 4];
        const bool zero = plane[0] == 0.0f && plane[1] == 0.0f && plane[2] == 0.0f &&
                          plane[3] == 0.0f;
        if(!zero)
        {
            AppendEntry(&fresh, StateKind::ClipPlane, index, 1, plane);
        }
    }
    if(m_state.clipStatus.ClipUnion != defaults.clipStatus.ClipUnion ||
       m_state.clipStatus.ClipIntersection != defaults.clipStatus.ClipIntersection)
    {
        AppendEntry(&fresh, StateKind::ClipStatus, 0, 1, &m_state.clipStatus);
    }
    for(DWORD index = 0; index < kLightCount; ++index)
    {
        if(m_state.lightsSet[index])
        {
            AppendEntry(&fresh, StateKind::Light, index, 1, &m_state.lights[index]);
            AppendEntry(&fresh, StateKind::LightEnable, index, 1, &m_state.lightsEnabled[index]);
        }
    }
    for(DWORD stage = 0; stage < kTextureStageCount; ++stage)
    {
        if(m_state.textures[stage] != nullptr)
        {
            AppendEntry(&fresh, StateKind::Texture, stage, 1, &m_state.textures[stage]);
        }
    }
    for(DWORD stream = 0; stream < kStreamCount; ++stream)
    {
        const DeviceState::Stream& binding = m_state.streams[stream];
        if(binding.buffer != nullptr || binding.stride != 0)
        {
            AppendEntry(&fresh, StateKind::Stream, stream, 1, &binding);
        }
    }
    if(m_state.indices != nullptr)
    {
        const IndexBinding indices{ m_state.indices, m_state.baseVertexIndex };
        AppendEntry(&fresh, StateKind::Indices, 0, 1, &indices);
    }
    if(m_state.vertexShader != 0)
    {
        AppendEntry(&fresh, StateKind::VertexShader, 0, 1, &m_state.vertexShader);
    }
    if(m_state.pixelShader != 0)
    {
        AppendEntry(&fresh, StateKind::PixelShader, 0, 1, &m_state.pixelShader);
    }
    const std::uint8_t zero[kConstantBytes] = {};
    // Records each run of non-default registers as one entry.
    const auto captureConstants = [&](StateKind kind, const float* constants, UINT count)
    {
        UINT index = 0;
        while(index < count)
        {
            if(std::memcmp(&constants[index * 4], zero, kConstantBytes) == 0)
            {
                ++index;
                continue;
            }
            UINT length = 1;
            while(index + length < count &&
                  std::memcmp(&constants[(index + length) * 4], zero, kConstantBytes) != 0)
            {
                ++length;
            }
            AppendEntry(&fresh, kind, index, length, &constants[index * 4]);
            index += length;
        }
    };
    captureConstants(StateKind::VertexShaderConstant, m_state.vertexShaderConstants.data(),
                     kVertexShaderConstantCount);
    captureConstants(StateKind::PixelShaderConstant, m_state.pixelShaderConstants.data(),
                     kPixelShaderConstantCount);
    block = std::move(fresh);
}

void Device::ResetToDefaults()
{
    m_state = DefaultState();
    m_state.viewport = m_defaultViewport;
}

void Device::Replay(const StateBlock& block)
{
    if(block.truncated)
    {
        return;
    }
    if(block.resetsFirst)
    {
        ResetToDefaults();
    }
    const std::uint8_t* data = block.data.data();
    for(const StateBlock::Entry& entry : block.entries)
    {
        if(static_cast<std::size_t>(entry.offset) + BytesPerItem(entry.kind) * entry.count >
           block.data.size())
        {
            continue;
        }
        const std::uint8_t* value = data + entry.offset;
        switch(entry.kind)
        {
            case StateKind::RenderState:
                if(entry.index < kRenderStateCount)
                {
                    std::memcpy(&m_state.renderStates[entry.index], value, sizeof(DWORD));
                }
                break;
            case StateKind::TextureStageState:
                if(entry.index < kTextureStageCount * kTextureStageStateCount)
                {
                    std::memcpy(&m_state.textureStageStates[entry.index], value, sizeof(DWORD));
                }
                break;
            case StateKind::Transform:
                if(entry.index < kTransformCount)
                {
                    std::memcpy(&m_state.transforms[entry.index], value, sizeof(D3DMATRIX));
                }
                break;
            case StateKind::Viewport:
                std::memcpy(&m_state.viewport, value, sizeof(D3DVIEWPORT8));
                break;
            case StateKind::Material:
                std::memcpy(&m_state.material, value, sizeof(D3DMATERIAL8));
                break;
            case StateKind::ClipPlane:
                if(entry.index < kClipPlaneCount)
                {
                    std::memcpy(&m_state.clipPlanes[entry.index * 4], value, kConstantBytes);
                }
                break;
            case StateKind::ClipStatus:
                std::memcpy(&m_state.clipStatus, value, sizeof(D3DCLIPSTATUS8));
                break;
            case StateKind::Light:
                if(entry.index < kLightCount)
                {
                    std::memcpy(&m_state.lights[entry.index], value, sizeof(D3DLIGHT8));
                    m_state.lightsSet[entry.index] = true;
                }
                break;
            case StateKind::LightEnable:
                if(entry.index < kLightCount)
                {
                    std::memcpy(&m_state.lightsEnabled[entry.index], value, sizeof(BOOL));
                }
                break;
            case StateKind::Texture:
                if(entry.index < kTextureStageCount)
                {
                    std::memcpy(&m_state.textures[entry.index], value, sizeof(void*));
                }
                break;
            case StateKind::Stream:
                if(entry.index < kStreamCount)
                {
                    std::memcpy(&m_state.streams[entry.index], value, sizeof(DeviceState::Stream));
                }
                break;
            case StateKind::Indices:
            {
                IndexBinding binding{};
                std::memcpy(&binding, value, sizeof(binding));
                m_state.indices = binding.buffer;
                m_state.baseVertexIndex = binding.buffer ? binding.baseVertexIndex : 0;
                break;
            }
            case StateKind::VertexShader:
                std::memcpy(&m_state.vertexShader, value, sizeof(DWORD));
                break;
            case StateKind::PixelShader:
                std::memcpy(&m_state.pixelShader, value, sizeof(DWORD));
                break;
            case StateKind::VertexShaderConstant:
                if(entry.index + entry.count <= kVertexShaderConstantCount)
                {
                    std::memcpy(&m_state.vertexShaderConstants[entry.index * 4], value,
                                entry.count * kConstantBytes);
                }
                break;
            case StateKind::PixelShaderConstant:
                if(entry.index + entry.count <= kPixelShaderConstantCount)
                {
                    std::memcpy(&m_state.pixelShaderConstants[entry.index * 4], value,
                                entry.count * kConstantBytes);
                }
                break;
        }
    }
}

void Device::ForgetResource(void* resourceInterface)
{
    for(DWORD stage = 0; stage < kTextureStageCount; ++stage)
    {
        if(m_state.textures[stage] == resourceInterface)
        {
            m_state.textures[stage] = nullptr;
        }
    }
    for(DWORD stream = 0; stream < kStreamCount; ++stream)
    {
        if(m_state.streams[stream].buffer == resourceInterface)
        {
            m_state.streams[stream] = DeviceState::Stream{};
        }
    }
    if(m_state.indices == resourceInterface)
    {
        m_state.indices = nullptr;
        m_state.baseVertexIndex = 0;
    }
    const auto sweep = [resourceInterface](StateBlock* block)
    {
        if(block == nullptr)
        {
            return;
        }
        for(const StateBlock::Entry& entry : block->entries)
        {
            ForgetBlockEntry(block, entry, resourceInterface);
        }
    };
    sweep(m_recording.get());
    for(const auto& entry : m_stateBlocks)
    {
        sweep(entry.second.get());
    }
}

// ******************************************************************
// * IUnknown
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::QueryInterface(REFIID, void** object)
{
    if(object != nullptr)
    {
        *object = nullptr;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Device::AddRef()
{
    return ++m_references;
}

ULONG STDMETHODCALLTYPE Device::Release()
{
    ULONG remaining = m_references.load();
    while(remaining > 1)
    {
        if(m_references.compare_exchange_weak(remaining, remaining - 1))
        {
            return remaining - 1;
        }
    }
    return remaining;
}

// ******************************************************************
// * Device-level queries and presentation
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::TestCooperativeLevel()
{
    return D3D_OK;
}

UINT STDMETHODCALLTYPE Device::GetAvailableTextureMem()
{
    return kReportedFreeTextureMemory;
}

HRESULT STDMETHODCALLTYPE Device::ResourceManagerDiscardBytes(DWORD)
{
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetDirect3D(::IDirect3D8** d3d8)
{
    if(d3d8 != nullptr)
    {
        *d3d8 = nullptr;
    }
    return E_NOINTERFACE;
}

HRESULT STDMETHODCALLTYPE Device::GetDeviceCaps(D3DCAPS8* caps)
{
    FillCaps(caps);
    return caps == nullptr ? D3DERR_INVALIDCALL : D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetDisplayMode(D3DDISPLAYMODE* mode)
{
    if(mode == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *mode = {};
    mode->Width = m_backBufferWidth;
    mode->Height = m_backBufferHeight;
    mode->RefreshRate = kAdapterRefreshRate;
    mode->Format = m_backBufferFormat;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* parameters)
{
    if(parameters == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *parameters = {};
    parameters->DeviceType = D3DDEVTYPE_HAL;
    parameters->BehaviorFlags = D3DCREATE_HARDWARE_VERTEXPROCESSING;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetCursorProperties(UINT, UINT, ::IDirect3DSurface8*)
{
    return E_NOTIMPL;
}

void STDMETHODCALLTYPE Device::SetCursorPosition(UINT, UINT, DWORD)
{
}

BOOL STDMETHODCALLTYPE Device::ShowCursor(BOOL show)
{
    const BOOL previous = m_cursorVisible;
    m_cursorVisible = show;
    return previous;
}

HRESULT STDMETHODCALLTYPE Device::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS*,
                                                            ::IDirect3DSwapChain8** swapChain)
{
    if(swapChain != nullptr)
    {
        *swapChain = nullptr;
    }
    LogOnce("CreateAdditionalSwapChain is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::Reset(D3DPRESENT_PARAMETERS*)
{
    LogOnce("Reset is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::Present(const RECT*, const RECT*, HWND, const RGNDATA*)
{
    // The HLE presents through the backend.
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetBackBuffer(UINT backBuffer, D3DBACKBUFFER_TYPE type,
                                                ::IDirect3DSurface8** surface)
{
    if(surface == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *surface = nullptr;
    auto* selected = backBuffer == 0 ? m_backBuffer : m_secondBackBuffer;
    if(backBuffer > 1 || type != D3DBACKBUFFER_TYPE_MONO || !selected)
    {
        return D3DERR_INVALIDCALL;
    }
    *surface = selected;
    selected->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRasterStatus(D3DRASTER_STATUS* rasterStatus)
{
    return D3DERR_INVALIDCALL;
}

void STDMETHODCALLTYPE Device::SetGammaRamp(DWORD, const D3DGAMMARAMP*)
{
}

void STDMETHODCALLTYPE Device::GetGammaRamp(D3DGAMMARAMP* ramp)
{
    if(ramp == nullptr)
    {
        return;
    }
    for(UINT index = 0; index < 256; ++index)
    {
        const WORD value = static_cast<WORD>(index * 257);
        ramp->red[index] = value;
        ramp->green[index] = value;
        ramp->blue[index] = value;
    }
}

// ******************************************************************
// * Resource creation
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::CreateTexture(UINT width, UINT height, UINT levels,
                                                DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                                ::IDirect3DTexture8** texture)
{
    if(texture == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *texture = nullptr;
    if(width == 0 || height == 0 || width > kMaxResourceExtent ||
       height > kMaxResourceExtent)
    {
        return D3DERR_INVALIDCALL;
    }
    Texture* created = nullptr;
    try
    {
        created = new Texture(this, width, height, levels, usage, format, pool);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    if(!created->Built())
    {
        created->Release();
        return D3DERR_NOTAVAILABLE;
    }
    *texture = created;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateVolumeTexture(UINT width, UINT height, UINT depth,
                                                      UINT levels, DWORD usage, D3DFORMAT format,
                                                      D3DPOOL pool,
                                                      ::IDirect3DVolumeTexture8** volumeTexture)
{
    if(volumeTexture == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *volumeTexture = nullptr;
    if(width == 0 || height == 0 || depth == 0 || width > kMaxResourceExtent ||
       height > kMaxResourceExtent || depth > kMaxResourceExtent)
    {
        return D3DERR_INVALIDCALL;
    }
    VolumeTexture* created = nullptr;
    try
    {
        created = new VolumeTexture(this, width, height, depth, levels, usage, format, pool);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    if(!created->Built())
    {
        created->Release();
        return D3DERR_NOTAVAILABLE;
    }
    *volumeTexture = created;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateCubeTexture(UINT edgeLength, UINT levels, DWORD usage,
                                                    D3DFORMAT format, D3DPOOL pool,
                                                    ::IDirect3DCubeTexture8** cubeTexture)
{
    if(cubeTexture == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *cubeTexture = nullptr;
    if(edgeLength == 0 || edgeLength > kMaxResourceExtent)
    {
        return D3DERR_INVALIDCALL;
    }
    CubeTexture* created = nullptr;
    try
    {
        created = new CubeTexture(this, edgeLength, levels, usage, format, pool);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    if(!created->Built())
    {
        created->Release();
        return D3DERR_NOTAVAILABLE;
    }
    *cubeTexture = created;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf,
                                                     D3DPOOL pool,
                                                     ::IDirect3DVertexBuffer8** vertexBuffer)
{
    if(vertexBuffer == nullptr || length > kMaxResourceBytes)
    {
        return D3DERR_INVALIDCALL;
    }
    *vertexBuffer = nullptr;
    try
    {
        *vertexBuffer = new VertexBuffer(this, length, usage, fvf, pool);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format,
                                                    D3DPOOL pool,
                                                    ::IDirect3DIndexBuffer8** indexBuffer)
{
    if(indexBuffer == nullptr || (format != D3DFMT_INDEX16 && format != D3DFMT_INDEX32) ||
       length > kMaxResourceBytes)
    {
        return D3DERR_INVALIDCALL;
    }
    *indexBuffer = nullptr;
    try
    {
        *indexBuffer = new IndexBuffer(this, length, usage, format, pool);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateRenderTarget(UINT width, UINT height, D3DFORMAT format,
                                                     D3DMULTISAMPLE_TYPE multiSample,
                                                     BOOL, ::IDirect3DSurface8** surface)
{
    if(surface == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *surface = nullptr;
    if(width == 0 || height == 0 || width > kMaxResourceExtent ||
       height > kMaxResourceExtent || multiSample != D3DMULTISAMPLE_NONE ||
       !LayoutOf(format).IsKnown())
    {
        return D3DERR_INVALIDCALL;
    }
    // Render targets refuse direct locks, as host render targets did; the
    // HLE stages such locks through image-surface copies.
    D3DSURFACE_DESC description = {};
    description.Format = format;
    description.Type = D3DRTYPE_SURFACE;
    description.Usage = D3DUSAGE_RENDERTARGET;
    description.Pool = D3DPOOL_DEFAULT;
    description.MultiSampleType = D3DMULTISAMPLE_NONE;
    description.Width = width;
    description.Height = height;
    try
    {
        *surface = new Surface(this, description, false);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateDepthStencilSurface(UINT width, UINT height,
                                                            D3DFORMAT format,
                                                            D3DMULTISAMPLE_TYPE multiSample,
                                                            ::IDirect3DSurface8** surface)
{
    if(surface == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *surface = nullptr;
    if(width == 0 || height == 0 || width > kMaxResourceExtent ||
       height > kMaxResourceExtent || multiSample != D3DMULTISAMPLE_NONE ||
       !LayoutOf(format).depthStencil)
    {
        return D3DERR_INVALIDCALL;
    }
    D3DSURFACE_DESC description = {};
    description.Format = format;
    description.Type = D3DRTYPE_SURFACE;
    description.Usage = D3DUSAGE_DEPTHSTENCIL;
    description.Pool = D3DPOOL_DEFAULT;
    description.MultiSampleType = D3DMULTISAMPLE_NONE;
    description.Width = width;
    description.Height = height;
    try
    {
        *surface = new Surface(this, description, false);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateImageSurface(UINT width, UINT height, D3DFORMAT format,
                                                     ::IDirect3DSurface8** surface)
{
    if(surface == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *surface = nullptr;
    const FormatLayout layout = LayoutOf(format);
    if(width == 0 || height == 0 || width > kMaxResourceExtent ||
       height > kMaxResourceExtent || !layout.IsKnown() || layout.depthStencil)
    {
        // Image surfaces refuse depth-stencil formats: the HLE's staged
        // locks rely on that refusal to fall back to a raw buffer.
        return D3DERR_INVALIDCALL;
    }
    D3DSURFACE_DESC description = {};
    description.Format = format;
    description.Type = D3DRTYPE_SURFACE;
    description.Pool = D3DPOOL_SYSTEMMEM;
    description.MultiSampleType = D3DMULTISAMPLE_NONE;
    description.Width = width;
    description.Height = height;
    description.Size = static_cast<UINT>(LevelByteSize(format, width, height, 1));
    try
    {
        *surface = new Surface(this, description, true);
    }
    catch(...)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

// ******************************************************************
// * Copies and clears
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::CopyRects(::IDirect3DSurface8* sourceSurface,
                                            const RECT* sourceRects, UINT rectCount,
                                            ::IDirect3DSurface8* destinationSurface,
                                            const POINT* destinationPoints)
{
    Surface* source = AsSurface(sourceSurface);
    Surface* destination = AsSurface(destinationSurface);
    if(source == nullptr || destination == nullptr || source == destination)
    {
        return D3DERR_INVALIDCALL;
    }
    const D3DSURFACE_DESC& sourceDescription = source->Description();
    const D3DSURFACE_DESC& destinationDescription = destination->Description();
    const FormatLayout sourceLayout = LayoutOf(sourceDescription.Format);
    const FormatLayout destinationLayout = LayoutOf(destinationDescription.Format);
    if(!SameLayout(sourceLayout, destinationLayout))
    {
        LogOnce("CopyRects refused: the surfaces must share a texel layout");
        return D3DERR_INVALIDCALL;
    }
    const UINT blockWidth = sourceLayout.blockWidth;
    const UINT blockHeight = sourceLayout.blockHeight;

    struct Copy
    {
        RECT source;
        LONG x;
        LONG y;
    };
    std::vector<Copy> copies;
    try
    {
        if(sourceRects == nullptr)
        {
            // The whole surface goes to each destination point (one when
            // there is no point list).
            const UINT points = rectCount == 0 ? 1 : rectCount;
            const RECT whole = { 0, 0, static_cast<LONG>(sourceDescription.Width),
                                 static_cast<LONG>(sourceDescription.Height) };
            for(UINT index = 0; index < points; ++index)
            {
                const POINT point = destinationPoints != nullptr ? destinationPoints[index]
                                                                 : POINT{ 0, 0 };
                copies.push_back(Copy{ whole, point.x, point.y });
            }
        }
        else
        {
            for(UINT index = 0; index < rectCount; ++index)
            {
                const POINT point = destinationPoints != nullptr ? destinationPoints[index]
                                                                 : POINT{ 0, 0 };
                copies.push_back(Copy{ sourceRects[index], point.x, point.y });
            }
        }
        // Everything is validated before anything is copied.
        for(const Copy& copy : copies)
        {
            if(!ValidCopyRange(copy.source.left, copy.source.right, copy.x, sourceDescription.Width,
                               destinationDescription.Width, blockWidth) ||
               !ValidCopyRange(copy.source.top, copy.source.bottom, copy.y, sourceDescription.Height,
                               destinationDescription.Height, blockHeight))
            {
                return D3DERR_INVALIDCALL;
            }
        }
        std::vector<std::uint8_t> rows;
        bool readMissed = false;
        bool writeMissed = false;
        for(const Copy& copy : copies)
        {
            const UINT width = static_cast<UINT>(copy.source.right - copy.source.left);
            const UINT height = static_cast<UINT>(copy.source.bottom - copy.source.top);
            const CopyShape shape{
                ((width + blockWidth - 1) / blockWidth) * sourceLayout.blockBytes,
                (height + blockHeight - 1) / blockHeight,
                sourceLayout.texelBytes == 4
            };
            rows.resize(static_cast<std::size_t>(shape.rowBytes) * shape.rowCount);
            RECT target = { copy.x, copy.y, copy.x + static_cast<LONG>(width),
                            copy.y + static_cast<LONG>(height) };
            if(!ReadSurfaceRect(m_hooks, *source, copy.source, shape, rows.data(),
                                &readMissed) ||
               !WriteSurfaceRect(m_hooks, *destination, target, shape, rows.data(),
                                 &writeMissed))
            {
                return D3DERR_INVALIDCALL;
            }
        }
        // A backend target the backend could not reach keeps a CPU image;
        // the copy went through it and says so.
        if(readMissed)
        {
            LogOnce("CopyRects: the source is a backend target the backend could not "
                    "read; its CPU storage was copied instead");
        }
        if(writeMissed)
        {
            LogOnce("CopyRects: the destination is a backend target the backend could "
                    "not write; the pixels only reached its CPU storage");
        }
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::UpdateTexture(::IDirect3DBaseTexture8*,
                                                ::IDirect3DBaseTexture8*)
{
    LogOnce("UpdateTexture is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::GetFrontBuffer(::IDirect3DSurface8*)
{
    // There is no desktop to read: the HLE's front-buffer query falls back
    // to the backbuffer.
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::SetRenderTarget(::IDirect3DSurface8* renderTarget,
                                                  ::IDirect3DSurface8* newZStencil)
{
    Surface* target = renderTarget == nullptr ? m_backBuffer : AsSurface(renderTarget);
    Surface* depth = AsSurface(newZStencil);
    if(target == nullptr || (newZStencil != nullptr && depth == nullptr))
    {
        return D3DERR_INVALIDCALL;
    }
    if(target != m_backBuffer && (target->Description().Usage & D3DUSAGE_RENDERTARGET) == 0)
    {
        return D3DERR_INVALIDCALL;
    }
    if(depth != nullptr && (depth->Description().Usage & D3DUSAGE_DEPTHSTENCIL) == 0)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_renderTarget = target;
    m_depthStencil = depth;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRenderTarget(::IDirect3DSurface8** renderTarget)
{
    if(renderTarget == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *renderTarget = m_renderTarget;
    if(m_renderTarget != nullptr)
    {
        m_renderTarget->AddRef();
    }
    return m_renderTarget != nullptr ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::GetDepthStencilSurface(::IDirect3DSurface8** zStencilSurface)
{
    if(zStencilSurface == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *zStencilSurface = m_depthStencil;
    if(m_depthStencil == nullptr)
    {
        return D3DERR_NOTFOUND;
    }
    m_depthStencil->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::BeginScene()
{
    m_inScene = true;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::EndScene()
{
    m_inScene = false;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::Clear(DWORD count, const D3DRECT* rects, DWORD flags,
                                        D3DCOLOR color, float z, DWORD stencil)
{
    if((flags & ~(D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) != 0 ||
       (count != 0 && rects == nullptr) ||
       ((flags & D3DCLEAR_ZBUFFER) != 0 && !(z >= 0.0f && z <= 1.0f)))
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    Surface* target = m_renderTarget;
    Surface* depth = m_depthStencil;
    const bool clearTarget = (flags & D3DCLEAR_TARGET) != 0;
    const bool clearDepth = (flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) != 0;
    if(clearTarget && target == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::vector<RECT> regions;
    try
    {
        for(DWORD index = 0; index < count; ++index)
        {
            regions.push_back(RECT{ rects[index].x1, rects[index].y1, rects[index].x2,
                                    rects[index].y2 });
        }
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    // A backend target is served through the hooks. With the clear hook a
    // clear, whole or rectangular, is the backend's own, planes and all.
    // Without it the color rectangles go through a read-modify-write and the
    // depth and stencil rectangles are dropped. Whatever the backend does
    // not take ends in CPU storage below.
    bool depthOnBackend = false;
    bool depthRectsDropped = false;
    if(target != nullptr && target->IsBackendTarget())
    {
        if(m_hooks.clear != nullptr)
        {
            m_hooks.clear(flags, color, z, stencil,
                          count != 0 ? reinterpret_cast<const int*>(rects)
                                     : nullptr,
                          count);
            depthOnBackend = clearDepth;
        }
        else
        {
            depthRectsDropped = clearDepth && count != 0;
            if(clearTarget)
            {
                bool targetOnBackend = false;
                const UINT width = target->Description().Width;
                const UINT height = target->Description().Height;
                const UINT pitch = width * 4;
                try
                {
                    std::vector<std::uint8_t> image(static_cast<std::size_t>(pitch) * height,
                                                    0);
                    bool served = count == 0;
                    if(!served)
                    {
                        served = m_hooks.readTarget != nullptr &&
                                 m_hooks.readTarget(target->TargetKey(), image.data(),
                                                    pitch, width, height);
                    }
                    if(served)
                    {
                        FillColorRects(image.data(), pitch, width, height, regions.data(),
                                       count, color);
                        targetOnBackend =
                            m_hooks.writeTarget != nullptr &&
                            m_hooks.writeTarget(target->TargetKey(), image.data(),
                                                pitch, width, height);
                    }
                }
                catch(const std::bad_alloc&)
                {
                    return D3DERR_OUTOFVIDEOMEMORY;
                }
                if(!targetOnBackend)
                {
                    LogOnce("Clear: the backend target could not be served; its CPU "
                            "storage was filled instead");
                }
            }
        }
    }
    if(clearDepth && !depthOnBackend && depth == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    // CPU storage: the authority for what the backend did not take, and the
    // mirror of a backend target's color, so a later lock or texture upload
    // never reads what this clear replaced.
    if(clearTarget)
    {
        const FormatLayout layout = LayoutOf(target->Description().Format);
        std::uint8_t texel[16] = {};
        PackColor(target->Description().Format, color, texel, layout.blockBytes);
        if(!FillCpuSurface(*target, regions.data(), count, texel, layout.blockBytes))
        {
            return D3DERR_INVALIDCALL;
        }
    }
    if(clearDepth && !depthOnBackend)
    {
        if(depthRectsDropped)
        {
            LogOnce("Clear: a rectangle list on a backend target clears color "
                    "only; the depth and stencil rectangles were dropped");
        }
        const FormatLayout layout = LayoutOf(depth->Description().Format);
        std::uint8_t texel[16] = {};
        PackDepth(depth->Description().Format, z, stencil, texel, layout.blockBytes);
        if(!FillCpuSurface(*depth, regions.data(), count, texel, layout.blockBytes))
        {
            return D3DERR_INVALIDCALL;
        }
    }
    return D3D_OK;
}

// ******************************************************************
// * State
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::SetTransform(D3DTRANSFORMSTATETYPE state,
                                               const D3DMATRIX* matrix)
{
    const DWORD index = static_cast<DWORD>(state);
    if(matrix == nullptr || index >= kTransformCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.transforms[index] = *matrix;
    Record(StateKind::Transform, index, matrix, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* matrix)
{
    const DWORD index = static_cast<DWORD>(state);
    if(matrix == nullptr || index >= kTransformCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *matrix = m_state.transforms[index];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::MultiplyTransform(D3DTRANSFORMSTATETYPE state,
                                                    const D3DMATRIX* matrix)
{
    const DWORD index = static_cast<DWORD>(state);
    if(matrix == nullptr || index >= kTransformCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.transforms[index] = MultiplyMatrices(*matrix, m_state.transforms[index]);
    Record(StateKind::Transform, index, &m_state.transforms[index], 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetViewport(const D3DVIEWPORT8* viewport)
{
    if(viewport == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.viewport = *viewport;
    Record(StateKind::Viewport, 0, viewport, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetViewport(D3DVIEWPORT8* viewport)
{
    if(viewport == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *viewport = m_state.viewport;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetMaterial(const D3DMATERIAL8* material)
{
    if(material == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.material = *material;
    Record(StateKind::Material, 0, material, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetMaterial(D3DMATERIAL8* material)
{
    if(material == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *material = m_state.material;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetLight(DWORD index, const D3DLIGHT8* light)
{
    if(light == nullptr || index >= kLightCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.lights[index] = *light;
    m_state.lightsSet[index] = true;
    Record(StateKind::Light, index, light, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetLight(DWORD index, D3DLIGHT8* light)
{
    if(light == nullptr || index >= kLightCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    // A light that was never set has no readable definition.
    if(!m_state.lightsSet[index])
    {
        return D3DERR_INVALIDCALL;
    }
    *light = m_state.lights[index];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::LightEnable(DWORD index, BOOL enable)
{
    if(index >= kLightCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.lightsEnabled[index] = enable ? TRUE : FALSE;
    Record(StateKind::LightEnable, index, &m_state.lightsEnabled[index], 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetLightEnable(DWORD index, BOOL* enable)
{
    if(enable == nullptr || index >= kLightCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(!m_state.lightsSet[index])
    {
        return D3DERR_INVALIDCALL;
    }
    *enable = m_state.lightsEnabled[index];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetClipPlane(DWORD index, const float* plane)
{
    if(plane == nullptr || index >= kClipPlaneCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(&m_state.clipPlanes[index * 4], plane, kConstantBytes);
    Record(StateKind::ClipPlane, index, plane, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetClipPlane(DWORD index, float* plane)
{
    if(plane == nullptr || index >= kClipPlaneCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(plane, &m_state.clipPlanes[index * 4], kConstantBytes);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
    const DWORD index = static_cast<DWORD>(state);
    if(index >= kRenderStateCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.renderStates[index] = value;
    Record(StateKind::RenderState, index, &value, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRenderState(D3DRENDERSTATETYPE state, DWORD* value)
{
    const DWORD index = static_cast<DWORD>(state);
    if(value == nullptr || index >= kRenderStateCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *value = m_state.renderStates[index];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::BeginStateBlock()
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording != nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    try
    {
        m_recording = std::make_unique<StateBlock>();
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::EndStateBlock(DWORD* token)
{
    if(token == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *token = 0;
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::unique_ptr<StateBlock> block = std::move(m_recording);
    if(block->truncated)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    const DWORD minted = MintToken();
    try
    {
        m_stateBlocks.emplace_back(minted, std::move(block));
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    *token = minted;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ApplyStateBlock(DWORD token)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording != nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    // An unknown token is a no-op, as it was on the runtime the HLE
    // observed (a deleted block may still be applied).
    StateBlock* block = FindStateBlock(token);
    if(block != nullptr)
    {
        Replay(*block);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CaptureStateBlock(DWORD token)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording != nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    StateBlock* found = FindStateBlock(token);
    if(found == nullptr)
    {
        return D3D_OK;
    }
    CaptureInto(*found);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DeleteStateBlock(DWORD token)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording != nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    const auto found = std::find_if(
        m_stateBlocks.begin(), m_stateBlocks.end(),
        [token](const std::pair<DWORD, std::unique_ptr<StateBlock>>& entry)
        {
            return entry.first == token;
        });
    if(found != m_stateBlocks.end())
    {
        m_stateBlocks.erase(found);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD* token)
{
    if(token == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *token = 0;
    if(type != D3DSBT_ALL)
    {
        // The HLE only captures whole states.
        LogOnce("CreateStateBlock: only D3DSBT_ALL is available on the native device");
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(m_recording != nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    try
    {
        std::unique_ptr<StateBlock> block = std::make_unique<StateBlock>();
        CaptureInto(*block);
        if(block->truncated)
        {
            return D3DERR_OUTOFVIDEOMEMORY;
        }
        const DWORD minted = MintToken();
        m_stateBlocks.emplace_back(minted, std::move(block));
        *token = minted;
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetClipStatus(const D3DCLIPSTATUS8* clipStatus)
{
    if(clipStatus == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.clipStatus = *clipStatus;
    Record(StateKind::ClipStatus, 0, clipStatus, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetClipStatus(D3DCLIPSTATUS8* clipStatus)
{
    if(clipStatus == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *clipStatus = m_state.clipStatus;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTexture(DWORD stage, ::IDirect3DBaseTexture8** texture)
{
    if(texture == nullptr || stage >= kTextureStageCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    ::IDirect3DBaseTexture8* bound = m_state.textures[stage];
    if(bound != nullptr)
    {
        // Only a native resource can be retained; anything else is cleared
        // rather than handed back.
        if(AsResource(bound) == nullptr)
        {
            m_state.textures[stage] = nullptr;
            bound = nullptr;
        }
        else
        {
            bound->AddRef();
        }
    }
    *texture = bound;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetTexture(DWORD stage, ::IDirect3DBaseTexture8* texture)
{
    if(stage >= kTextureStageCount)
    {
        return D3DERR_INVALIDCALL;
    }
    if(texture != nullptr)
    {
        const Resource* resource = AsResource(texture);
        if(resource == nullptr || !IsTextureKind(resource->Kind()))
        {
            LogOnce("SetTexture refused: the pointer is not a native texture");
            return D3DERR_INVALIDCALL;
        }
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.textures[stage] = texture;
    Record(StateKind::Texture, stage, &texture, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTextureStageState(DWORD stage,
                                                       D3DTEXTURESTAGESTATETYPE type,
                                                       DWORD* value)
{
    const DWORD index = stage * kTextureStageStateCount + static_cast<DWORD>(type);
    if(value == nullptr || stage >= kTextureStageCount ||
       static_cast<DWORD>(type) >= kTextureStageStateCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *value = m_state.textureStageStates[index];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetTextureStageState(DWORD stage,
                                                       D3DTEXTURESTAGESTATETYPE type,
                                                       DWORD value)
{
    const DWORD index = stage * kTextureStageStateCount + static_cast<DWORD>(type);
    if(stage >= kTextureStageCount || static_cast<DWORD>(type) >= kTextureStageStateCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.textureStageStates[index] = value;
    Record(StateKind::TextureStageState, index, &value, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ValidateDevice(DWORD*)
{
    LogOnce("ValidateDevice is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::GetInfo(DWORD, void*, DWORD)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::SetPaletteEntries(UINT, const PALETTEENTRY*)
{
    LogOnce("texture palettes are not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::GetPaletteEntries(UINT, PALETTEENTRY*)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::SetCurrentTexturePalette(UINT)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::GetCurrentTexturePalette(UINT*)
{
    return E_NOTIMPL;
}

// ******************************************************************
// * Shaders and streams
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::CreateVertexShader(const DWORD* declaration,
                                                     const DWORD* function, DWORD* handle,
                                                     DWORD)
{
    if(handle == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *handle = 0;
    // A shader is an identity here: its body stays in the HLE's registries.
    // Null declaration and function select the FVF path, as in D3D8.
    (void)declaration;
    (void)function;
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const DWORD minted = MintShaderHandle();
    try
    {
        m_vertexShaders.push_back(minted);
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    *handle = minted;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetVertexShader(DWORD handle)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.vertexShader = handle;
    Record(StateKind::VertexShader, 0, &handle, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexShader(DWORD* handle)
{
    if(handle == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *handle = m_state.vertexShader;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DeleteVertexShader(DWORD handle)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const auto found = std::find(m_vertexShaders.begin(), m_vertexShaders.end(), handle);
    if(found == m_vertexShaders.end())
    {
        return D3DERR_INVALIDCALL;
    }
    m_vertexShaders.erase(found);
    if(m_state.vertexShader == handle)
    {
        m_state.vertexShader = 0;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetVertexShaderConstant(DWORD registerIndex,
                                                          const void* constantData,
                                                          DWORD constantCount)
{
    if(constantData == nullptr ||
       registerIndex + constantCount > kVertexShaderConstantCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(&m_state.vertexShaderConstants[registerIndex * 4], constantData,
                static_cast<std::size_t>(constantCount) * kConstantBytes);
    Record(StateKind::VertexShaderConstant, registerIndex, constantData, constantCount);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexShaderConstant(DWORD registerIndex,
                                                          void* constantData,
                                                          DWORD constantCount)
{
    if(constantData == nullptr ||
       registerIndex + constantCount > kVertexShaderConstantCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(constantData, &m_state.vertexShaderConstants[registerIndex * 4],
                static_cast<std::size_t>(constantCount) * kConstantBytes);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexShaderDeclaration(DWORD, void* data,
                                                             DWORD* sizeOfData)
{
    if(sizeOfData != nullptr)
    {
        *sizeOfData = 0;
    }
    return data == nullptr ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexShaderFunction(DWORD, void* data, DWORD* sizeOfData)
{
    if(sizeOfData != nullptr)
    {
        *sizeOfData = 0;
    }
    return data == nullptr ? D3D_OK : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::SetStreamSource(UINT streamNumber,
                                                  ::IDirect3DVertexBuffer8* streamData,
                                                  UINT stride)
{
    if(streamNumber >= kStreamCount)
    {
        return D3DERR_INVALIDCALL;
    }
    if(streamData != nullptr)
    {
        const Resource* resource = AsResource(streamData);
        if(resource == nullptr || resource->Kind() != D3DRTYPE_VERTEXBUFFER)
        {
            LogOnce("SetStreamSource refused: the pointer is not a native vertex buffer");
            return D3DERR_INVALIDCALL;
        }
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    DeviceState::Stream& binding = m_state.streams[streamNumber];
    binding.buffer = streamData;
    binding.stride = streamData != nullptr ? stride : 0;
    Record(StateKind::Stream, streamNumber, &binding, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetStreamSource(UINT streamNumber,
                                                  ::IDirect3DVertexBuffer8** streamData,
                                                  UINT* stride)
{
    if(streamData == nullptr || stride == nullptr || streamNumber >= kStreamCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const DeviceState::Stream& binding = m_state.streams[streamNumber];
    ::IDirect3DVertexBuffer8* buffer = binding.buffer;
    if(buffer != nullptr)
    {
        if(AsResource(buffer) == nullptr)
        {
            m_state.streams[streamNumber].buffer = nullptr;
            buffer = nullptr;
        }
        else
        {
            buffer->AddRef();
        }
    }
    *streamData = buffer;
    *stride = binding.stride;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetIndices(::IDirect3DIndexBuffer8* indexData,
                                             UINT baseVertexIndex)
{
    if(indexData != nullptr)
    {
        const Resource* resource = AsResource(indexData);
        if(resource == nullptr || resource->Kind() != D3DRTYPE_INDEXBUFFER)
        {
            LogOnce("SetIndices refused: the pointer is not a native index buffer");
            return D3DERR_INVALIDCALL;
        }
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_state.indices = indexData;
    m_state.baseVertexIndex = indexData != nullptr ? baseVertexIndex : 0;
    const IndexBinding indices{ indexData, m_state.baseVertexIndex };
    Record(StateKind::Indices, 0, &indices, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetIndices(::IDirect3DIndexBuffer8** indexData,
                                             UINT* baseVertexIndex)
{
    if(indexData == nullptr || baseVertexIndex == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    ::IDirect3DIndexBuffer8* buffer = m_state.indices;
    if(buffer != nullptr)
    {
        if(AsResource(buffer) == nullptr)
        {
            m_state.indices = nullptr;
            buffer = nullptr;
        }
        else
        {
            buffer->AddRef();
        }
    }
    *indexData = buffer;
    *baseVertexIndex = m_state.baseVertexIndex;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreatePixelShader(const DWORD* function, DWORD* handle)
{
    if(function == nullptr || handle == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    *handle = 0;
    // A shader is an identity here: the combiner definition stays in the
    // HLE's registries.
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const DWORD minted = MintShaderHandle();
    try
    {
        m_pixelShaders.push_back(minted);
    }
    catch(const std::bad_alloc&)
    {
        return D3DERR_OUTOFVIDEOMEMORY;
    }
    *handle = minted;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetPixelShader(DWORD handle)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if(handle != 0 &&
       std::find(m_pixelShaders.begin(), m_pixelShaders.end(), handle) == m_pixelShaders.end())
    {
        return D3DERR_INVALIDCALL;
    }
    m_state.pixelShader = handle;
    Record(StateKind::PixelShader, 0, &handle, 1);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetPixelShader(DWORD* handle)
{
    if(handle == nullptr)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    *handle = m_state.pixelShader;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DeletePixelShader(DWORD handle)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const auto found = std::find(m_pixelShaders.begin(), m_pixelShaders.end(), handle);
    if(found == m_pixelShaders.end())
    {
        return D3DERR_INVALIDCALL;
    }
    m_pixelShaders.erase(found);
    if(m_state.pixelShader == handle)
    {
        m_state.pixelShader = 0;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetPixelShaderConstant(DWORD registerIndex,
                                                         const void* constantData,
                                                         DWORD constantCount)
{
    if(constantData == nullptr ||
       registerIndex + constantCount > kPixelShaderConstantCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(&m_state.pixelShaderConstants[registerIndex * 4], constantData,
                static_cast<std::size_t>(constantCount) * kConstantBytes);
    Record(StateKind::PixelShaderConstant, registerIndex, constantData, constantCount);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetPixelShaderConstant(DWORD registerIndex,
                                                         void* constantData,
                                                         DWORD constantCount)
{
    if(constantData == nullptr ||
       registerIndex + constantCount > kPixelShaderConstantCount)
    {
        return D3DERR_INVALIDCALL;
    }
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::memcpy(constantData, &m_state.pixelShaderConstants[registerIndex * 4],
                static_cast<std::size_t>(constantCount) * kConstantBytes);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetPixelShaderFunction(DWORD, void* data, DWORD* sizeOfData)
{
    if(sizeOfData != nullptr)
    {
        *sizeOfData = 0;
    }
    return data == nullptr ? D3D_OK : D3DERR_INVALIDCALL;
}

// ******************************************************************
// * Drawing: refused, the HLE routes it through the backend
// ******************************************************************

HRESULT STDMETHODCALLTYPE Device::DrawPrimitive(D3DPRIMITIVETYPE, UINT, UINT)
{
    LogOnce("DrawPrimitive reached the native device; the HLE routes draws through the backend");
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::DrawIndexedPrimitive(D3DPRIMITIVETYPE, UINT, UINT, UINT, UINT)
{
    LogOnce("DrawIndexedPrimitive reached the native device; the HLE routes draws through "
            "the backend");
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::DrawPrimitiveUP(D3DPRIMITIVETYPE, UINT, const void*, UINT)
{
    LogOnce("DrawPrimitiveUP reached the native device; the HLE routes draws through the "
            "backend");
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE, UINT, UINT, UINT,
                                                         const void*, D3DFORMAT, const void*,
                                                         UINT)
{
    LogOnce("DrawIndexedPrimitiveUP reached the native device; the HLE routes draws through "
            "the backend");
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::ProcessVertices(UINT, UINT, UINT,
                                                  ::IDirect3DVertexBuffer8*, DWORD)
{
    LogOnce("ProcessVertices is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::DrawRectPatch(UINT, const float*, const D3DRECTPATCH_INFO*)
{
    LogOnce("DrawRectPatch is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::DrawTriPatch(UINT, const float*, const D3DTRIPATCH_INFO*)
{
    LogOnce("DrawTriPatch is not available on the native device");
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE Device::DeletePatch(UINT)
{
    return E_NOTIMPL;
}

// ******************************************************************
// * HLE bridge (native_bridge.h)
// ******************************************************************

Device* CreateInitializedDevice(const BackendHooks& hooks, UINT backBufferWidth,
                                UINT backBufferHeight, UINT backBufferFormat,
                                UINT depthStencilFormat, long* result, UINT backBufferCount)
{
    if(result == nullptr)
    {
        return nullptr;
    }
    Device* device = CreateDevice(hooks);
    if(device == nullptr)
    {
        *result = E_OUTOFMEMORY;
        return nullptr;
    }
    const HRESULT initialized =
        device->Initialize(backBufferWidth, backBufferHeight,
                           static_cast<D3DFORMAT>(backBufferFormat),
                           static_cast<D3DFORMAT>(depthStencilFormat), backBufferCount);
    if(FAILED(initialized))
    {
        delete device;
        device = nullptr;
    }
    *result = initialized;
    return device;
}

void DestroyDevice(Device* device)
{
    delete device;
}

void* DeviceInterface(Device* device)
{
    return device == nullptr ? nullptr : device->Interface();
}

void* CreateRegisteredVertexBuffer(Device* device, unsigned int length)
{
    if(device == nullptr || length == 0 || length > kMaxResourceBytes)
        return nullptr;
    try
    {
        return static_cast<::IDirect3DVertexBuffer8*>(new VertexBuffer(device, length));
    }
    catch(...)
    {
        return nullptr;
    }
}

void SetSurfaceBackendTarget(void* surfaceInterface, void* targetKey)
{
    Surface* surface = AsSurface(static_cast<::IDirect3DSurface8*>(surfaceInterface));
    if(surface != nullptr)
    {
        surface->SetBackendTarget(targetKey);
    }
}

const DisplayMode* AdapterModes(std::size_t* count)
{
    // The Xbox display modes (X8R8G8B8), 640x480 first: it is the mode a
    // title gets when it asks for the adapter's current mode.
    static const DisplayMode modes[] = {
        { 640, 480, kAdapterRefreshRate, D3DFMT_X8R8G8B8 },
        { 720, 480, kAdapterRefreshRate, D3DFMT_X8R8G8B8 },
        { 1280, 720, kAdapterRefreshRate, D3DFMT_X8R8G8B8 },
        { 1920, 1080, kAdapterRefreshRate, D3DFMT_X8R8G8B8 },
        { 640, 480, 50, D3DFMT_X8R8G8B8 },
        { 720, 576, 50, D3DFMT_X8R8G8B8 },
    };
    if(count != nullptr)
    {
        *count = sizeof(modes) / sizeof(modes[0]);
    }
    return modes;
}

DeviceCaps ReportedCaps()
{
    return DeviceCaps{ D3DDEVTYPE_HAL,
                       D3DPRESENT_INTERVAL_IMMEDIATE | D3DPRESENT_INTERVAL_ONE,
                       D3DDEVCAPS_HWTRANSFORMANDLIGHT, kMaxPointSize };
}

} // namespace native
} // namespace d3d8
} // namespace cxbx
