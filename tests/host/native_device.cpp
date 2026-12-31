// The D3D8 HLE's native device (no host Direct3D runtime behind it): lock
// semantics over CPU storage, level/face/slice geometry, reference
// counting, CPU CopyRects, the captured default state, state-block tokens
// and shader handles, and the backend hooks that serve render targets.
#include "native_device.h"
#include "resource_registry.h"
#include "resource_bindings.h"
#include "indexed_draw.h"
#include "texture_creation.h"

#include <array>
#include <barrier>
#include <thread>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{

using cxbx::d3d8::native::AdapterModes;
using cxbx::d3d8::native::AsSurface;
using cxbx::d3d8::native::BackendHooks;
using cxbx::d3d8::native::CreateDevice;
using cxbx::d3d8::native::CreateInitializedDevice;
using cxbx::d3d8::native::DefaultState;
using cxbx::d3d8::native::DestroyDevice;
using cxbx::d3d8::native::Device;
using cxbx::d3d8::native::DeviceCaps;
using cxbx::d3d8::native::DeviceInterface;
using cxbx::d3d8::native::DeviceState;
using cxbx::d3d8::native::DisplayMode;
using cxbx::d3d8::native::ReportedCaps;
using cxbx::d3d8::native::SetSurfaceBackendTarget;

using cxbx::d3d8::PlanTexture;
using cxbx::d3d8::TextureKind;
using cxbx::d3d8::TextureUse;

constexpr auto depthPlan = PlanTexture(TextureKind::Flat, D3DFMT_D16, 0x30, 1, true, true, false);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_UNKNOWN, 0, 1, false, false, false).format == D3DFMT_L8);
static_assert(depthPlan.use == TextureUse::DepthStencil && depthPlan.format == D3DFMT_D16 &&
              depthPlan.fallback == D3DFMT_X8R8G8B8);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_D24S8, 0x2a, 1, false, false, false).format == D3DFMT_X8R8G8B8);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_P8, 0xb, 1, false, false, false).format == D3DFMT_P8);
static_assert(PlanTexture(TextureKind::Volume, D3DFMT_P8, 0xb, 1, true, false, false).format == D3DFMT_X8R8G8B8);
static_assert(PlanTexture(TextureKind::Cube, D3DFMT_YUY2, 0x24, 1, false, false, false).unsupported);
static_assert(PlanTexture(TextureKind::Volume, D3DFMT_YUY2, 0x24, 1, false, false, false).overlay);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_A8R8G8B8, 6, 1, true, false, true).use == TextureUse::Managed);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_A8R8G8B8, 6, 2, true, false, true).use == TextureUse::RenderTarget);
static_assert(PlanTexture(TextureKind::Flat, D3DFMT_A8, 0x1b, 1, true, false, false).use == TextureUse::Managed);

int g_failures = 0;

bool Check(bool condition, const char* message)
{
    if(!condition)
    {
        std::fprintf(stderr, "native device: %s\n", message);
        ++g_failures;
    }
    return condition;
}

bool CheckHr(HRESULT actual, HRESULT expected, const char* message)
{
    if(actual == expected)
    {
        return true;
    }
    std::fprintf(stderr, "native device: %s: expected hr=0x%08lX, got hr=0x%08lX\n", message,
                 static_cast<unsigned long>(expected), static_cast<unsigned long>(actual));
    ++g_failures;
    return false;
}

template <typename T>
ULONG Refs(T* object)
{
    object->AddRef();
    return object->Release();
}

// A software stand-in for the render backend: keyed BGRA8 targets.
struct FakeBackend
{
    std::map<void*, std::vector<std::uint8_t>> targets;
    unsigned int clearCalls = 0;
    unsigned int clearFlags = 0;
    unsigned int clearColor = 0;
    float clearZ = 0.0f;
    unsigned int clearStencil = 0;
    unsigned int clearRectCount = 0;
    std::vector<std::string> logs;
    bool reachable = true;

    static BackendHooks Hooks()
    {
        BackendHooks hooks = {};
        hooks.readTarget = ReadTarget;
        hooks.writeTarget = WriteTarget;
        hooks.clear = Clear;
        hooks.log = Log;
        return hooks;
    }

    DWORD Texel(void* key, unsigned int x, unsigned int y)
    {
        DWORD value = 0;
        std::memcpy(&value, targets[key].data() + (y * 4 + x) * 4, sizeof(value));
        return value;
    }

    void SetTexel(void* key, unsigned int x, unsigned int y, DWORD value)
    {
        std::memcpy(targets[key].data() + (y * 4 + x) * 4, &value, sizeof(value));
    }

    bool Logged(const char* fragment) const
    {
        for(const std::string& message : logs)
        {
            if(message.find(fragment) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }

    static FakeBackend* current;

    static bool ReadTarget(void* key, void* dst, unsigned int pitch, unsigned int width,
                           unsigned int height)
    {
        const auto found = current->targets.find(key);
        if(!current->reachable || found == current->targets.end())
        {
            return false;
        }
        for(unsigned int y = 0; y < height; ++y)
        {
            std::memcpy(static_cast<std::uint8_t*>(dst) + y * pitch,
                        found->second.data() + y * width * 4, width * 4);
        }
        return true;
    }

    static bool WriteTarget(void* key, const void* source, unsigned int pitch,
                            unsigned int width, unsigned int height)
    {
        if(!current->reachable || current->targets.find(key) == current->targets.end())
        {
            return false;
        }
        std::vector<std::uint8_t>& image = current->targets[key];
        for(unsigned int y = 0; y < height; ++y)
        {
            std::memcpy(image.data() + y * width * 4,
                        static_cast<const std::uint8_t*>(source) + y * pitch, width * 4);
        }
        return true;
    }

    static void Clear(unsigned int flags, unsigned int color, float z, unsigned int stencil,
                      const int* rects, unsigned int rectCount)
    {
        ++current->clearCalls;
        current->clearFlags = flags;
        current->clearColor = color;
        current->clearZ = z;
        current->clearStencil = stencil;
        current->clearRectCount = rectCount;
        // The fake targets are 4x2 BGRA8: like the backend, a target clear
        // fills its rectangles, or all of the target without a list.
        if((flags & D3DCLEAR_TARGET) != 0 && current->reachable)
        {
            const std::uint8_t texel[4] = { static_cast<std::uint8_t>(color & 0xFF),
                                            static_cast<std::uint8_t>((color >> 8) & 0xFF),
                                            static_cast<std::uint8_t>((color >> 16) & 0xFF),
                                            static_cast<std::uint8_t>((color >> 24) & 0xFF) };
            for(auto& target : current->targets)
            {
                const unsigned int count = rectCount != 0 ? rectCount : 1u;
                for(unsigned int index = 0; index < count; ++index)
                {
                    const int x1 = rectCount != 0 ? rects[index * 4] : 0;
                    const int y1 = rectCount != 0 ? rects[index * 4 + 1] : 0;
                    const int x2 = rectCount != 0 ? rects[index * 4 + 2] : 4;
                    const int y2 = rectCount != 0 ? rects[index * 4 + 3] : 2;
                    for(int y = y1; y < y2; ++y)
                    {
                        for(int x = x1; x < x2; ++x)
                        {
                            std::memcpy(target.second.data() + (y * 4 + x) * 4, texel, 4);
                        }
                    }
                }
            }
        }
    }

    static void Log(const char* message)
    {
        current->logs.push_back(message);
    }
};

FakeBackend* FakeBackend::current = nullptr;

Device* NewDevice(const BackendHooks& hooks = BackendHooks{})
{
    Device* device = CreateDevice(hooks);
    if(device == nullptr)
    {
        std::fputs("native device: CreateDevice returned null\n", stderr);
        ++g_failures;
        return nullptr;
    }
    device->AddRef();
    CheckHr(device->Initialize(640, 480, D3DFMT_A8R8G8B8, D3DFMT_D24S8), D3D_OK,
            "Initialize");
    device->Release();
    return device;
}

// Releases every reference of a COM object the test may have gained.
template <typename T>
void Release(T* resource)
{
    if(resource != nullptr)
    {
        while(resource->Release() != 0)
        {
        }
    }
}

DWORD ReadTexel(IDirect3DTexture8* texture, UINT level, UINT x, UINT y)
{
    D3DLOCKED_RECT locked = {};
    if(FAILED(texture->LockRect(level, &locked, nullptr, D3DLOCK_READONLY)) || locked.Pitch <= 0)
    {
        return 0xDEADBEEF;
    }
    DWORD value = 0;
    std::memcpy(&value, static_cast<const std::uint8_t*>(locked.pBits) + y * locked.Pitch + x * 4,
                sizeof(value));
    texture->UnlockRect(level);
    return value;
}

void WriteTexel(IDirect3DTexture8* texture, UINT level, UINT x, UINT y, DWORD value)
{
    D3DLOCKED_RECT locked = {};
    if(FAILED(texture->LockRect(level, &locked, nullptr, 0)) || locked.Pitch <= 0)
    {
        Check(false, "LockRect for writing a texel");
        return;
    }
    std::memcpy(static_cast<std::uint8_t*>(locked.pBits) + y * locked.Pitch + x * 4, &value,
                sizeof(value));
    texture->UnlockRect(level);
}

DWORD SurfaceTexel(IDirect3DSurface8* surface, UINT x, UINT y, bool write, DWORD value)
{
    D3DLOCKED_RECT locked = {};
    const HRESULT result = surface->LockRect(&locked, nullptr,
                                             write ? 0 : D3DLOCK_READONLY);
    if(FAILED(result) || locked.Pitch <= 0)
    {
        Check(false, "surface LockRect");
        return 0xDEADBEEF;
    }
    Check(reinterpret_cast<std::uintptr_t>(locked.pBits) % 16 == 0,
          "full surface locks support aligned SIMD stores");
    void* address = static_cast<std::uint8_t*>(locked.pBits) + y * locked.Pitch + x * 4;
    if(write)
    {
        std::memcpy(address, &value, sizeof(value));
    }
    else
    {
        std::memcpy(&value, address, sizeof(value));
    }
    surface->UnlockRect();
    return value;
}

// ******************************************************************
// * The default state is the one the captured runtime reported
// ******************************************************************

// Every nonzero render-state default of a fresh device on the runtime the
// HLE observed, as {state, value}; states 0..173 are the D3D8 set and every
// other one of them was zero.
const DWORD kCapturedRenderStateDefaults[][2] = {
    { 7, 0x00000001 },
    { 8, 0x00000003 },
    { 9, 0x00000002 },
    { 14, 0x00000001 },
    { 16, 0x00000001 },
    { 19, 0x00000002 },
    { 20, 0x00000001 },
    { 22, 0x00000003 },
    { 23, 0x00000004 },
    { 25, 0x00000008 },
    { 37, 0x3F800000 },
    { 38, 0x3F800000 },
    { 53, 0x00000001 },
    { 54, 0x00000001 },
    { 55, 0x00000001 },
    { 56, 0x00000008 },
    { 58, 0xFFFFFFFF },
    { 59, 0xFFFFFFFF },
    { 60, 0xFFFFFFFF },
    { 136, 0x00000001 },
    { 141, 0x00000001 },
    { 142, 0x00000001 },
    { 145, 0x00000001 },
    { 146, 0x00000002 },
    { 154, 0x3F800000 },
    { 158, 0x3F800000 },
    { 161, 0x00000001 },
    { 162, 0xFFFFFFFF },
    { 164, 0x3F800000 },
    { 166, 0x44FFFE00 },
    { 168, 0x0000000F },
    { 171, 0x00000001 },
    { 172, 0x00000003 },
    { 173, 0x00000001 },
};

// The stage-0 texture-stage defaults of the same capture. Every other
// stage repeats the row with COLOROP and ALPHAOP disabled and
// TEXCOORDINDEX equal to the stage number.
const DWORD kCapturedStage0TextureStageDefaults[32] = {
    0,
    4,
    2,
    1,
    2,
    2,
    1,
    0,
    0,
    0,
    0,
    0,
    0,
    1,
    1,
    0,
    1,
    1,
    0,
    0,
    0,
    1,
    0,
    0,
    0,
    1,
    1,
    1,
    1,
    0,
    0,
    0,
};

void TestDefaultState()
{
    const DeviceState& defaults = DefaultState();
    for(DWORD state = 0; state < cxbx::d3d8::native::kRenderStateCount; ++state)
    {
        DWORD expected = 0;
        for(const auto& entry : kCapturedRenderStateDefaults)
        {
            if(entry[0] == state)
            {
                expected = entry[1];
            }
        }
        if(defaults.renderStates[state] != expected)
        {
            std::fprintf(stderr, "native device: render state %lu default is 0x%08lX, "
                                 "captured 0x%08lX\n",
                         static_cast<unsigned long>(state),
                         static_cast<unsigned long>(defaults.renderStates[state]),
                         static_cast<unsigned long>(expected));
            ++g_failures;
        }
    }
    for(DWORD stage = 0; stage < cxbx::d3d8::native::kTextureStageCount; ++stage)
    {
        for(DWORD type = 0; type < cxbx::d3d8::native::kTextureStageStateCount; ++type)
        {
            DWORD expected = kCapturedStage0TextureStageDefaults[type];
            if(stage != 0 && (type == D3DTSS_COLOROP || type == D3DTSS_ALPHAOP))
            {
                expected = D3DTOP_DISABLE;
            }
            if(type == D3DTSS_TEXCOORDINDEX)
            {
                expected = stage;
            }
            const DWORD actual =
                defaults.textureStageStates[stage * cxbx::d3d8::native::kTextureStageStateCount +
                                            type];
            if(actual != expected)
            {
                std::fprintf(stderr, "native device: texture stage %lu type %lu default is %lu, "
                                     "captured %lu\n",
                             static_cast<unsigned long>(stage),
                             static_cast<unsigned long>(type),
                             static_cast<unsigned long>(actual),
                             static_cast<unsigned long>(expected));
                ++g_failures;
            }
        }
    }
    D3DMATRIX identity = {};
    identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
    const DWORD transformStates[] = { D3DTS_VIEW, D3DTS_PROJECTION, D3DTS_TEXTURE0,
                                      D3DTS_TEXTURE7, D3DTS_WORLDMATRIX(0), D3DTS_WORLDMATRIX(255) };
    for(const DWORD state : transformStates)
    {
        Check(std::memcmp(&defaults.transforms[state], &identity, sizeof(identity)) == 0,
              "transform defaults are identity");
    }
    const D3DVIEWPORT8 zeroViewport = {};
    Check(std::memcmp(&defaults.viewport, &zeroViewport, sizeof(zeroViewport)) == 0,
          "the default viewport is zero");
    for(const IDirect3DBaseTexture8* texture : defaults.textures)
    {
        Check(texture == nullptr, "no texture is bound by default");
    }
    Check(defaults.vertexShader == 0 && defaults.pixelShader == 0,
          "no shader is selected by default");
    for(const float constant : defaults.vertexShaderConstants)
    {
        Check(constant == 0.0f, "vertex shader constants default to zero");
        if(constant != 0.0f)
        {
            break;
        }
    }
    for(const float constant : defaults.pixelShaderConstants)
    {
        Check(constant == 0.0f, "pixel shader constants default to zero");
    }
    Check(defaults.material.Diffuse.r == 0.0f && defaults.material.Power == 0.0f,
          "the default material is zero");
    Check(defaults.clipStatus.ClipUnion == 0 && defaults.clipStatus.ClipIntersection == 0xFFFFFFFF,
          "the default clip status is an empty clip volume");
    Check(!defaults.lightsSet[0] && !defaults.lightsEnabled[0], "no light is set by default");
}

// ******************************************************************
// * Device bring-up, the implicit chain and reference counts
// ******************************************************************

void TestInitialization()
{
    Device* device = NewDevice();
    if(device == nullptr)
    {
        return;
    }
    CheckHr(device->Initialize(320, 240, D3DFMT_X8R8G8B8, D3DFMT_UNKNOWN), D3DERR_INVALIDCALL,
            "a second Initialize");
    IDirect3DSurface8* backBuffer = nullptr;
    CheckHr(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backBuffer), D3D_OK,
            "GetBackBuffer");
    Check(backBuffer != nullptr && backBuffer == device->BackBuffer(),
          "GetBackBuffer returns the one backbuffer object");
    if(backBuffer != nullptr)
    {
        D3DLOCKED_RECT locked = {};
        CheckHr(backBuffer->LockRect(&locked, nullptr, D3DLOCK_READONLY), D3DERR_INVALIDCALL,
                "the backbuffer refuses direct locks");
        D3DSURFACE_DESC description = {};
        backBuffer->GetDesc(&description);
        Check(description.Width == 640 && description.Height == 480 &&
                  description.Format == D3DFMT_A8R8G8B8 &&
                  (description.Usage & D3DUSAGE_RENDERTARGET) != 0,
              "backbuffer description");
        Check(backBuffer->Release() == 1, "the device holds the backbuffer");
    }
    CheckHr(device->GetBackBuffer(1, D3DBACKBUFFER_TYPE_MONO, &backBuffer), D3DERR_INVALIDCALL,
            "GetBackBuffer beyond index 0");
    IDirect3DSurface8* renderTarget = nullptr;
    CheckHr(device->GetRenderTarget(&renderTarget), D3D_OK, "GetRenderTarget");
    Check(renderTarget == device->BackBuffer(), "the backbuffer is the initial render target");
    if(renderTarget != nullptr)
    {
        renderTarget->Release();
    }
    IDirect3DSurface8* depth = nullptr;
    CheckHr(device->GetDepthStencilSurface(&depth), D3D_OK, "GetDepthStencilSurface");
    if(depth != nullptr)
    {
        D3DSURFACE_DESC description = {};
        depth->GetDesc(&description);
        Check(description.Format == D3DFMT_D24S8 && description.Width == 640 &&
                  (description.Usage & D3DUSAGE_DEPTHSTENCIL) != 0,
              "depth-stencil description");
        D3DLOCKED_RECT locked = {};
        CheckHr(depth->LockRect(&locked, nullptr, D3DLOCK_READONLY), D3DERR_INVALIDCALL,
                "the depth surface refuses direct locks");
        Check(depth->Release() == 1, "the device holds the depth surface");
    }
    D3DVIEWPORT8 viewport = {};
    CheckHr(device->GetViewport(&viewport), D3D_OK, "GetViewport");
    Check(viewport.X == 0 && viewport.Y == 0 && viewport.Width == 640 && viewport.Height == 480 &&
              viewport.MinZ == 0.0f && viewport.MaxZ == 1.0f,
          "the initial viewport covers the backbuffer");
    D3DDISPLAYMODE mode = {};
    CheckHr(device->GetDisplayMode(&mode), D3D_OK, "GetDisplayMode");
    Check(mode.Width == 640 && mode.Height == 480 && mode.Format == D3DFMT_A8R8G8B8,
          "GetDisplayMode reports the emulated device's mode");
    Check(device->AddRef() == 2 && device->Release() == 1 && device->Release() == 1,
          "the device's reference count is floored at one");
    CheckHr(device->TestCooperativeLevel(), D3D_OK, "TestCooperativeLevel");
    delete device;

    // Bring-up validation on fresh devices.
    struct Case
    {
        UINT width;
        UINT height;
        D3DFORMAT format;
        D3DFORMAT depthFormat;
    };
    const Case cases[] = {
        { 640, 480, D3DFMT_UNKNOWN, D3DFMT_D24S8 },
        { 640, 480, D3DFMT_A8R8G8B8, D3DFMT_A8R8G8B8 },
        { 0, 480, D3DFMT_A8R8G8B8, D3DFMT_D24S8 },
    };
    for(const Case& item : cases)
    {
        Device* fresh = CreateDevice(BackendHooks{});
        CheckHr(fresh->Initialize(item.width, item.height, item.format, item.depthFormat),
                D3DERR_INVALIDCALL, "Initialize validation");
        delete fresh;
    }
    D3DCAPS8 caps = {};
    Device::FillCaps(&caps);
    Check(caps.DeviceType == D3DDEVTYPE_HAL && (caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0 &&
              caps.MaxPointSize == 2047.9375f,
          "FillCaps");
    Check(!Device::AdapterModes().empty() && Device::AdapterModes().front().Width == 640 &&
              Device::AdapterModes().front().Height == 480,
          "AdapterModes");
}

// ******************************************************************
// * Textures: levels, lock pitch and rectangle origin, level surfaces
// ******************************************************************

void TestTextureLocks(Device* device)
{
    IDirect3DTexture8* texture = nullptr;
    CheckHr(device->CreateTexture(64, 32, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture),
            D3D_OK, "CreateTexture");
    if(texture == nullptr)
    {
        return;
    }
    Check(texture->GetType() == D3DRTYPE_TEXTURE && texture->GetLevelCount() == 7,
          "a zero level count builds the complete chain");
    D3DSURFACE_DESC description = {};
    CheckHr(texture->GetLevelDesc(0, &description), D3D_OK, "GetLevelDesc");
    Check(description.Width == 64 && description.Height == 32 && description.Size == 8192 &&
              description.Format == D3DFMT_A8R8G8B8 && description.Pool == D3DPOOL_MANAGED &&
              description.Type == D3DRTYPE_SURFACE,
          "level description");
    CheckHr(texture->GetLevelDesc(7, &description), D3DERR_INVALIDCALL,
            "GetLevelDesc past the chain");

    D3DLOCKED_RECT locked = {};
    CheckHr(texture->LockRect(0, &locked, nullptr, 0), D3D_OK, "LockRect level 0");
    Check(locked.Pitch == 256, "a 64-wide 32-bit level locks with pitch 256");
    std::uint8_t* base = static_cast<std::uint8_t*>(locked.pBits);
    for(UINT y = 0; y < 32; ++y)
    {
        for(UINT x = 0; x < 64; ++x)
        {
            const DWORD value = 0xFF000000u | (y << 8) | x;
            std::memcpy(base + y * locked.Pitch + x * 4, &value, sizeof(value));
        }
    }
    texture->UnlockRect(0);

    const RECT rect = { 16, 8, 32, 16 };
    CheckHr(texture->LockRect(0, &locked, &rect, D3DLOCK_READONLY), D3D_OK,
            "LockRect with a rectangle");
    Check(locked.pBits == base + 8 * 256 + 16 * 4,
          "a rectangle lock starts at the rectangle's origin");
    const DWORD corner = ReadTexel(texture, 0, 16, 8);
    Check(corner == (0xFF000000u | (8u << 8) | 16u), "locked writes are visible");
    texture->UnlockRect(0);
    const RECT beyondEdge = { 60, 0, 70, 4 };
    CheckHr(texture->LockRect(0, &locked, &beyondEdge, 0), D3DERR_INVALIDCALL,
            "a rectangle past the level is refused");
    const RECT empty = { 8, 4, 4, 8 };
    CheckHr(texture->LockRect(0, &locked, &empty, 0), D3DERR_INVALIDCALL,
            "an empty rectangle is refused");
    CheckHr(texture->LockRect(7, &locked, nullptr, 0), D3DERR_INVALIDCALL,
            "a lock past the chain is refused");

    CheckHr(texture->GetLevelDesc(1, &description), D3D_OK, "GetLevelDesc level 1");
    Check(description.Width == 32 && description.Height == 16, "level 1 is half size");
    CheckHr(texture->LockRect(1, &locked, nullptr, 0), D3D_OK, "LockRect level 1");
    Check(locked.Pitch == 128 && locked.pBits != base, "level 1 has its own storage");
    Check(reinterpret_cast<std::uintptr_t>(locked.pBits) % 16 == 0,
          "the 32 by 16 mip is aligned for streaming writes");
    texture->UnlockRect(1);

    // A level surface shares the level's storage and outlives its texture.
    IDirect3DSurface8* levelSurface = nullptr;
    CheckHr(texture->GetSurfaceLevel(1, &levelSurface), D3D_OK, "GetSurfaceLevel");
    Check(Refs(texture) == 1, "GetSurfaceLevel does not retain the container");
    if(levelSurface != nullptr)
    {
        levelSurface->GetDesc(&description);
        Check(description.Width == 32 && description.Height == 16, "level surface description");
        SurfaceTexel(levelSurface, 0, 0, true, 0x11223344u);
        Check(ReadTexel(texture, 1, 0, 0) == 0x11223344u,
              "the level surface writes the level's storage");
    }
    Check(texture->Release() == 0, "the container is gone at zero references");
    if(levelSurface != nullptr)
    {
        Check(SurfaceTexel(levelSurface, 0, 0, false, 0) == 0x11223344u,
              "the level surface outlives its texture");
        CheckHr(levelSurface->GetDevice(nullptr), D3DERR_INVALIDCALL,
                "an orphaned resource has no device");
        Check(levelSurface->Release() == 0, "the level surface is gone at zero references");
    }

    // Row pitch is texel rows padded to four bytes; block formats count
    // blocks per row.
    IDirect3DTexture8* narrow = nullptr;
    CheckHr(device->CreateTexture(3, 2, 1, 0, D3DFMT_L8, D3DPOOL_MANAGED, &narrow), D3D_OK,
            "CreateTexture L8");
    if(narrow != nullptr)
    {
        CheckHr(narrow->LockRect(0, &locked, nullptr, 0), D3D_OK, "LockRect L8");
        Check(locked.Pitch == 4, "a 3-wide 8-bit level locks with pitch 4");
        auto* narrowBase = static_cast<std::uint8_t*>(locked.pBits);
        Check(reinterpret_cast<std::uintptr_t>(narrowBase) % 16 == 0,
              "small levels also have aligned storage");
        narrow->UnlockRect(0);
        const RECT pixel = { 1, 1, 2, 2 };
        CheckHr(narrow->LockRect(0, &locked, &pixel, 0), D3D_OK, "LockRect L8 subrectangle");
        Check(locked.pBits == narrowBase + 5, "a subrectangle keeps its exact byte offset");
        narrow->UnlockRect(0);
        narrow->Release();
    }
    IDirect3DTexture8* blocks = nullptr;
    CheckHr(device->CreateTexture(16, 8, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &blocks), D3D_OK,
            "CreateTexture DXT1");
    if(blocks != nullptr)
    {
        CheckHr(blocks->LockRect(0, &locked, nullptr, 0), D3D_OK, "LockRect DXT1");
        Check(locked.Pitch == 32, "a 16-wide DXT1 level has four blocks per row");
        blocks->UnlockRect(0);
        blocks->Release();
    }
    IDirect3DTexture8* explicitLevels = nullptr;
    CheckHr(device->CreateTexture(64, 64, 3, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &explicitLevels),
            D3D_OK, "CreateTexture with explicit levels");
    if(explicitLevels != nullptr)
    {
        Check(explicitLevels->GetLevelCount() == 3, "an explicit level count is kept");
        explicitLevels->Release();
    }
    IDirect3DTexture8* target = nullptr;
    CheckHr(device->CreateTexture(16, 16, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                  D3DPOOL_DEFAULT, &target),
            D3D_OK, "CreateTexture render target");
    if(target != nullptr)
    {
        CheckHr(target->LockRect(0, &locked, nullptr, 0), D3DERR_INVALIDCALL,
                "a render-target texture refuses locks");
        IDirect3DSurface8* targetLevel = nullptr;
        CheckHr(target->GetSurfaceLevel(0, &targetLevel), D3D_OK, "GetSurfaceLevel");
        if(targetLevel != nullptr)
        {
            CheckHr(targetLevel->LockRect(&locked, nullptr, 0), D3DERR_INVALIDCALL,
                    "a render-target level surface refuses locks");
            targetLevel->Release();
        }
        target->Release();
    }
    CheckHr(device->CreateTexture(8, 8, 1, 0, D3DFMT_UNKNOWN, D3DPOOL_MANAGED, &texture),
            D3DERR_NOTAVAILABLE, "CreateTexture with an unknown format");
    Check(texture == nullptr, "a refused creation leaves no pointer");
    CheckHr(device->CreateTexture(0, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture),
            D3DERR_INVALIDCALL, "CreateTexture with a zero extent");
}

// ******************************************************************
// * Cube maps and volumes
// ******************************************************************

void TestCubeAndVolume(Device* device)
{
    DWORD read = 0;
    IDirect3DCubeTexture8* cube = nullptr;
    CheckHr(device->CreateCubeTexture(16, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube),
            D3D_OK, "CreateCubeTexture");
    if(cube != nullptr)
    {
        Check(cube->GetLevelCount() == 5, "a 16-edge cube has five levels");
        D3DLOCKED_RECT locked = {};
        CheckHr(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z, 1, &locked, nullptr, 0), D3D_OK,
                "LockRect face 2");
        Check(locked.Pitch == 32, "an 8-edge face locks with pitch 32");
        const DWORD first = 0x01020304u;
        std::memcpy(locked.pBits, &first, sizeof(first));
        cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z, 1);
        CheckHr(cube->LockRect(D3DCUBEMAP_FACE_NEGATIVE_Z, 1, &locked, nullptr, 0), D3D_OK,
                "LockRect face 5");
        const DWORD second = 0x05060708u;
        std::memcpy(locked.pBits, &second, sizeof(second));
        cube->UnlockRect(D3DCUBEMAP_FACE_NEGATIVE_Z, 1);
        CheckHr(cube->LockRect(D3DCUBEMAP_FACE_POSITIVE_Z, 1, &locked, nullptr, D3DLOCK_READONLY),
                D3D_OK, "LockRect face 2 again");
        std::memcpy(&read, locked.pBits, sizeof(read));
        cube->UnlockRect(D3DCUBEMAP_FACE_POSITIVE_Z, 1);
        Check(read == first, "each face has its own storage");
        IDirect3DSurface8* face = nullptr;
        CheckHr(cube->GetCubeMapSurface(D3DCUBEMAP_FACE_NEGATIVE_Z, 0, &face), D3D_OK,
                "GetCubeMapSurface");
        if(face != nullptr)
        {
            D3DSURFACE_DESC description = {};
            face->GetDesc(&description);
            Check(description.Width == 16 && description.Height == 16, "face description");
            face->Release();
        }
        cube->Release();
    }

    IDirect3DVolumeTexture8* volume = nullptr;
    CheckHr(device->CreateVolumeTexture(16, 16, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                        &volume),
            D3D_OK, "CreateVolumeTexture");
    if(volume != nullptr)
    {
        Check(volume->GetLevelCount() == 5, "a 16x16x4 volume has five levels");
        D3DLOCKED_BOX box = {};
        CheckHr(volume->LockBox(1, &box, nullptr, 0), D3D_OK, "LockBox level 1");
        Check(box.RowPitch == 32 && box.SlicePitch == 256,
              "an 8x8x2 level locks with row pitch 32 and slice pitch 256");
        std::uint8_t* base = static_cast<std::uint8_t*>(box.pBits);
        const DWORD value = 0x0A0B0C0Du;
        std::memcpy(base + 256 + 2 * 32 + 8, &value, sizeof(value));
        volume->UnlockBox(1);
        // D3DBOX field order: left, top, right, bottom, front, back.
        const D3DBOX part = { 0, 0, 8, 8, 1, 2 };
        CheckHr(volume->LockBox(1, &box, &part, 0), D3D_OK, "LockBox with a box");
        Check(box.pBits == base + 256, "a box lock starts at the box's front slice");
        std::memcpy(&read, static_cast<const std::uint8_t*>(box.pBits) + 2 * 32 + 8,
                    sizeof(read));
        volume->UnlockBox(1);
        Check(read == value, "volume writes land in the right slice");
        const D3DBOX beyondEdge = { 0, 0, 0, 9, 8, 2 };
        CheckHr(volume->LockBox(1, &box, &beyondEdge, 0), D3DERR_INVALIDCALL,
                "a box past the level is refused");
        IDirect3DVolume8* level = nullptr;
        CheckHr(volume->GetVolumeLevel(2, &level), D3D_OK, "GetVolumeLevel");
        if(level != nullptr)
        {
            D3DLOCKED_BOX levelBox = {};
            CheckHr(level->LockBox(&levelBox, nullptr, 0), D3D_OK, "volume level LockBox");
            Check(levelBox.RowPitch == 16 && levelBox.SlicePitch == 64,
                  "a 4x4x1 level has row pitch 16 and slice pitch 64");
            level->UnlockBox();
            level->Release();
        }
        volume->Release();
    }
}

// ******************************************************************
// * Buffers and standalone surfaces
// ******************************************************************

void TestBuffersAndSurfaces(Device* device)
{
    auto* registered = static_cast<IDirect3DVertexBuffer8*>(
        cxbx::d3d8::native::CreateRegisteredVertexBuffer(device, 8u << 20));
    Check(registered != nullptr, "registered vertex buffer");
    if(registered != nullptr)
    {
        D3DVERTEXBUFFER_DESC desc{};
        CheckHr(registered->GetDesc(&desc), D3D_OK, "registered buffer description");
        Check(desc.Size == (8u << 20), "registered buffer range");
        BYTE* data = nullptr;
        CheckHr(registered->Lock(0, 0, &data, 0), D3DERR_INVALIDCALL,
                "registered buffer has no private copy");
        Check(data == nullptr, "registered buffer exposes no stale bytes");
        registered->Release();
    }
    Check(cxbx::d3d8::native::CreateRegisteredVertexBuffer(device, 0) == nullptr,
          "empty registration rejected");
    IDirect3DVertexBuffer8* vertexBuffer = nullptr;
    CheckHr(device->CreateVertexBuffer(256, 0, D3DFVF_XYZRHW, D3DPOOL_MANAGED, &vertexBuffer),
            D3D_OK, "CreateVertexBuffer");
    if(vertexBuffer != nullptr)
    {
        BYTE* data = nullptr;
        CheckHr(vertexBuffer->Lock(16, 0, &data, 0), D3D_OK, "vertex buffer Lock");
        Check(data != nullptr, "vertex buffer lock pointer");
        if(data != nullptr)
        {
            std::memset(data, 0x5A, 240);
        }
        vertexBuffer->Unlock();
        CheckHr(vertexBuffer->Lock(0, 256, &data, D3DLOCK_READONLY), D3D_OK,
                "vertex buffer whole Lock");
        Check(data != nullptr && data[15] == 0 && data[16] == 0x5A && data[255] == 0x5A,
              "vertex buffer lock offset and zero fill");
        vertexBuffer->Unlock();
        CheckHr(vertexBuffer->Lock(257, 0, &data, 0), D3DERR_INVALIDCALL,
                "a vertex buffer lock past the end is refused");
        CheckHr(vertexBuffer->Lock(200, 100, &data, 0), D3DERR_INVALIDCALL,
                "an oversized vertex buffer lock is refused");
        D3DVERTEXBUFFER_DESC description = {};
        vertexBuffer->GetDesc(&description);
        Check(description.Size == 256 && description.Type == D3DRTYPE_VERTEXBUFFER &&
                  description.Format == D3DFVF_XYZRHW,
              "vertex buffer description");
        Check(vertexBuffer->GetType() == D3DRTYPE_VERTEXBUFFER, "vertex buffer type");
        vertexBuffer->Release();
    }
    IDirect3DIndexBuffer8* indexBuffer = nullptr;
    CheckHr(device->CreateIndexBuffer(64, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indexBuffer),
            D3D_OK, "CreateIndexBuffer");
    if(indexBuffer != nullptr)
    {
        D3DINDEXBUFFER_DESC description = {};
        indexBuffer->GetDesc(&description);
        Check(description.Size == 64 && description.Format == D3DFMT_INDEX16,
              "index buffer description");
        indexBuffer->Release();
    }
    CheckHr(device->CreateIndexBuffer(64, 0, D3DFMT_R8G8B8, D3DPOOL_MANAGED, &indexBuffer),
            D3DERR_INVALIDCALL, "CreateIndexBuffer with a non-index format");

    IDirect3DSurface8* surface = nullptr;
    CheckHr(device->CreateImageSurface(64, 64, D3DFMT_D24S8, &surface), D3DERR_INVALIDCALL,
            "image surfaces refuse depth-stencil formats");
    Check(surface == nullptr, "a refused image surface leaves no pointer");
    CheckHr(device->CreateImageSurface(64, 64, D3DFMT_A8R8G8B8, &surface), D3D_OK,
            "CreateImageSurface");
    if(surface != nullptr)
    {
        D3DSURFACE_DESC description = {};
        surface->GetDesc(&description);
        Check(description.Pool == D3DPOOL_SYSTEMMEM && description.Usage == 0 &&
                  description.Size == 16384,
              "image surface description");
        D3DLOCKED_RECT locked = {};
        CheckHr(surface->LockRect(&locked, nullptr, 0), D3D_OK, "image surface LockRect");
        Check(locked.Pitch == 256, "a 64-wide image surface locks with pitch 256");
        surface->UnlockRect();
        surface->Release();
    }
    CheckHr(device->CreateRenderTarget(16, 16, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE,
                                       &surface),
            D3D_OK, "CreateRenderTarget");
    if(surface != nullptr)
    {
        D3DLOCKED_RECT locked = {};
        CheckHr(surface->LockRect(&locked, nullptr, 0), D3DERR_INVALIDCALL,
                "a render target refuses direct locks");
        surface->Release();
    }
    CheckHr(device->CreateRenderTarget(16, 16, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_2_SAMPLES, FALSE,
                                       &surface),
            D3DERR_INVALIDCALL, "multisampled render targets are refused");
    CheckHr(device->CreateImageSurface(256, 256, D3DFMT_D16, &surface),
            D3DERR_INVALIDCALL, "D16 registration must use a depth surface");
    CheckHr(device->CreateDepthStencilSurface(256, 256, D3DFMT_D16, D3DMULTISAMPLE_NONE, &surface),
            D3D_OK, "CreateDepthStencilSurface");
    if(surface != nullptr)
    {
        D3DSURFACE_DESC info{};
        CheckHr(surface->GetDesc(&info), D3D_OK, "registered depth surface descriptor");
        Check(info.Format == D3DFMT_D16 && info.Width == 256 && info.Height == 256 &&
                  info.Usage == D3DUSAGE_DEPTHSTENCIL,
              "registered depth format and extent");
        D3DLOCKED_RECT locked = {};
        CheckHr(surface->LockRect(&locked, nullptr, 0), D3DERR_INVALIDCALL,
                "a depth surface refuses direct locks");
        surface->Release();
    }
    CheckHr(device->CreateDepthStencilSurface(16, 16, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE,
                                              &surface),
            D3DERR_INVALIDCALL, "depth surfaces require a depth format");
}

// ******************************************************************
// * CopyRects over CPU storage
// ******************************************************************

IDirect3DSurface8* NewPatternSurface(Device* device, UINT width, UINT height, DWORD tag)
{
    IDirect3DSurface8* surface = nullptr;
    if(FAILED(device->CreateImageSurface(width, height, D3DFMT_A8R8G8B8, &surface)))
    {
        Check(false, "CreateImageSurface for CopyRects");
        return nullptr;
    }
    D3DLOCKED_RECT locked = {};
    surface->LockRect(&locked, nullptr, 0);
    std::memset(locked.pBits, 0, static_cast<std::size_t>(locked.Pitch) * height);
    for(UINT y = 0; y < height; ++y)
    {
        for(UINT x = 0; x < width; ++x)
        {
            const DWORD value = tag | (y * width + x);
            std::memcpy(static_cast<std::uint8_t*>(locked.pBits) + y * locked.Pitch + x * 4,
                        &value, sizeof(value));
        }
    }
    surface->UnlockRect();
    return surface;
}

void TestDxt1QuadrantCopy(Device* device)
{
    // d3d_registered_texture copies a 32x32 image into the top right of a
    // 64x64 level. Each of the eight block rows occupies exactly 64 bytes.
    IDirect3DSurface8* source = nullptr;
    IDirect3DTexture8* texture = nullptr;
    IDirect3DSurface8* level = nullptr;
    CheckHr(device->CreateImageSurface(32, 32, D3DFMT_DXT1, &source), D3D_OK, "DXT1 image");
    CheckHr(device->CreateTexture(64, 64, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &texture),
            D3D_OK, "DXT1 texture");
    if(texture != nullptr)
    {
        CheckHr(texture->GetSurfaceLevel(0, &level), D3D_OK, "DXT1 level");
    }
    D3DLOCKED_RECT input = {};
    if(source != nullptr && level != nullptr &&
       CheckHr(source->LockRect(&input, nullptr, 0), D3D_OK, "lock DXT1 image"))
    {
        std::array<BYTE, 16 * 128> expected = {};
        if(Check(input.Pitch == 64, "DXT1 image pitch"))
        {
            for(int row = 0; row < 8; ++row)
            {
                std::memset(static_cast<BYTE*>(input.pBits) + row * 64, row + 1, 64);
                std::memset(expected.data() + row * 128 + 64, row + 1, 64);
            }
        }
        source->UnlockRect();
        const RECT rect = { 0, 0, 32, 32 };
        const POINT offset = { 32, 0 };
        CheckHr(device->CopyRects(source, &rect, 1, level, &offset), D3D_OK, "DXT1 quadrant copy");
        D3DLOCKED_RECT output = {};
        if(CheckHr(texture->LockRect(0, &output, nullptr, 0), D3D_OK, "lock DXT1 texture"))
        {
            Check(output.Pitch == 128 && std::memcmp(output.pBits, expected.data(), expected.size()) == 0,
                  "only the top-right DXT1 quadrant changed, in block-row order");
            texture->UnlockRect(0);
        }
    }
    Release(level);
    Release(texture);
    Release(source);
}

void TestCompressedCopyRects(Device* device, D3DFORMAT format, UINT blockBytes)
{
    // A 10x6 source has three blocks per row and two rows. The last
    // column and row are partial blocks at the image edge.
    IDirect3DSurface8* source = nullptr;
    IDirect3DSurface8* target = nullptr;
    CheckHr(device->CreateImageSurface(10, 6, format, &source), D3D_OK, "compressed source");
    CheckHr(device->CreateImageSurface(14, 10, format, &target), D3D_OK, "compressed target");
    if(source != nullptr && target != nullptr)
    {
        D3DLOCKED_RECT input = {};
        D3DLOCKED_RECT output = {};
        if(CheckHr(source->LockRect(&input, nullptr, 0), D3D_OK, "lock compressed source"))
        {
            auto* src = static_cast<BYTE*>(input.pBits);
            for(UINT block = 0; block < 6; ++block)
            {
                std::memset(src + block * blockBytes, block + 1, blockBytes);
            }
            source->UnlockRect();
        }
        const POINT offset = { 4, 4 };
        CheckHr(device->CopyRects(source, nullptr, 0, target, &offset), D3D_OK, "copy compressed mip edge");
        const RECT aligned = { 4, 0, 8, 4 };
        CheckHr(device->CopyRects(source, &aligned, 1, target, nullptr), D3D_OK, "copy one compressed block");

        const RECT partial = { 4, 4, 8, 6 };
        CheckHr(device->CopyRects(source, &partial, 1, target, nullptr), D3DERR_INVALIDCALL,
                "partial block cannot overwrite an interior row");
        const POINT unaligned = { 1, 0 };
        CheckHr(device->CopyRects(source, &aligned, 1, target, &unaligned), D3DERR_INVALIDCALL,
                "compressed destination must start on a block boundary");
        const RECT batch[] = { { 0, 0, 4, 4 }, { 1, 0, 5, 4 } };
        CheckHr(device->CopyRects(source, batch, 2, target, nullptr), D3DERR_INVALIDCALL,
                "unaligned compressed source rejects the whole batch");

        if(CheckHr(target->LockRect(&output, nullptr, 0), D3D_OK, "lock compressed target"))
        {
            const auto* dst = static_cast<const BYTE*>(output.pBits);
            constexpr std::array<BYTE, 12> expected = { 2, 0, 0, 0, 0, 1, 2, 3, 0, 4, 5, 6 };
            for(std::size_t i = 0; i < expected.size() * blockBytes; ++i)
            {
                if(!Check(dst[i] == expected[i / blockBytes], "compressed block contents and neighbors"))
                {
                    break;
                }
            }
            target->UnlockRect();
        }
    }
    Release(source);
    Release(target);
}

void TestCpuCopyRects(Device* device)
{
    IDirect3DSurface8* source = NewPatternSurface(device, 4, 2, 0xA0000000u);
    IDirect3DSurface8* whole = NewPatternSurface(device, 4, 2, 0xB0000000u);
    IDirect3DSurface8* partial = NewPatternSurface(device, 4, 3, 0xC0000000u);
    IDirect3DSurface8* wide = NewPatternSurface(device, 8, 2, 0xD0000000u);
    IDirect3DSurface8* eightBit = nullptr;
    CheckHr(device->CreateImageSurface(4, 2, D3DFMT_A8, &eightBit), D3D_OK, "CreateImageSurface A8");

    CheckHr(device->CopyRects(source, nullptr, 0, whole, nullptr), D3D_OK, "whole-surface CopyRects");
    Check(SurfaceTexel(whole, 3, 1, false, 0) == 0xA0000007u &&
              SurfaceTexel(whole, 0, 0, false, 0) == 0xA0000000u,
          "a whole-surface copy lands at the origin");

    const RECT rect = { 1, 0, 3, 2 };
    const POINT point = { 1, 1 };
    CheckHr(device->CopyRects(source, &rect, 1, partial, &point), D3D_OK, "rectangle CopyRects");
    Check(SurfaceTexel(partial, 1, 1, false, 0) == 0xA0000001u &&
              SurfaceTexel(partial, 2, 2, false, 0) == 0xA0000006u &&
              SurfaceTexel(partial, 0, 0, false, 0) == 0xC0000000u,
          "a rectangle copy keeps its offset");

    const RECT rects[] = { { 0, 0, 2, 1 }, { 2, 0, 4, 1 } };
    const POINT points[] = { { 0, 0 }, { 4, 1 } };
    CheckHr(device->CopyRects(source, rects, 2, wide, points), D3D_OK, "rectangle list CopyRects");
    Check(SurfaceTexel(wide, 0, 0, false, 0) == 0xA0000000u &&
              SurfaceTexel(wide, 1, 0, false, 0) == 0xA0000001u &&
              SurfaceTexel(wide, 4, 1, false, 0) == 0xA0000002u &&
              SurfaceTexel(wide, 5, 1, false, 0) == 0xA0000003u,
          "each rectangle goes to its own point");

    // A null rectangle list copies the whole surface to every point.
    const POINT two[] = { { 0, 0 }, { 4, 0 } };
    CheckHr(device->CopyRects(source, nullptr, 2, wide, two), D3D_OK,
            "whole-surface copy to two points");
    Check(SurfaceTexel(wide, 5, 1, false, 0) == 0xA0000005u, "the second point received the copy");

    // Validation happens before anything is copied.
    const DWORD before = SurfaceTexel(wide, 0, 0, false, 0);
    const RECT beyondEdge[] = { { 0, 0, 8, 2 } };
    CheckHr(device->CopyRects(source, beyondEdge, 1, wide, nullptr), D3DERR_INVALIDCALL,
            "a source rectangle past the surface is refused");
    CheckHr(device->CopyRects(source, nullptr, 0, whole, &point), D3DERR_INVALIDCALL,
            "a copy that runs past the destination is refused");
    const RECT crossing[] = { { 0, 0, 4, 2 } };
    const POINT farPoint = { 5, 1 };
    CheckHr(device->CopyRects(source, crossing, 1, wide, &farPoint), D3DERR_INVALIDCALL,
            "a rectangle that runs off the destination is refused");
    Check(SurfaceTexel(wide, 0, 0, false, 0) == before, "refused copies change nothing");
    CheckHr(device->CopyRects(source, nullptr, 0, eightBit, nullptr), D3DERR_INVALIDCALL,
            "surfaces of different texel sizes are refused");
    CheckHr(device->CopyRects(source, nullptr, 0, source, nullptr), D3DERR_INVALIDCALL,
            "a surface cannot be copied onto itself");
    CheckHr(device->CopyRects(nullptr, nullptr, 0, whole, nullptr), D3DERR_INVALIDCALL,
            "a null surface is refused");

    Release(source);
    Release(whole);
    Release(partial);
    Release(wide);
    Release(eightBit);
}

// ******************************************************************
// * Backend targets: hooks serve copies and clears
// ******************************************************************

void TestBackendTargets()
{
    FakeBackend backend;
    FakeBackend::current = &backend;
    Device* device = NewDevice(FakeBackend::Hooks());
    if(device == nullptr)
    {
        return;
    }
    int keyStorage = 0;
    void* key = &keyStorage;
    IDirect3DSurface8* targetInterface = nullptr;
    CheckHr(device->CreateRenderTarget(4, 2, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE,
                                       &targetInterface),
            D3D_OK, "CreateRenderTarget");
    AsSurface(targetInterface)->SetBackendTarget(key);
    backend.targets[key].assign(4 * 2 * 4, 0);
    for(unsigned int y = 0; y < 2; ++y)
    {
        for(unsigned int x = 0; x < 4; ++x)
        {
            backend.SetTexel(key, x, y, 0x01000000u | (y * 4 + x));
        }
    }

    IDirect3DSurface8* image = NewPatternSurface(device, 4, 2, 0x02000000u);
    IDirect3DSurface8* staging = NewPatternSurface(device, 4, 2, 0xFF000000u);
    CheckHr(device->CopyRects(targetInterface, nullptr, 0, staging, nullptr), D3D_OK,
            "CopyRects from a backend target");
    Check(SurfaceTexel(staging, 0, 0, false, 0) == 0x01000000u &&
              SurfaceTexel(staging, 3, 1, false, 0) == 0x01000007u,
          "a backend target's pixels reach the CPU copy");

    CheckHr(device->CopyRects(image, nullptr, 0, targetInterface, nullptr), D3D_OK,
            "CopyRects to a backend target");
    Check(backend.Texel(key, 0, 0) == 0x02000000u && backend.Texel(key, 3, 1) == 0x02000007u,
          "a whole-surface copy uploads to the backend target");

    const RECT rect = { 1, 1, 3, 2 };
    const POINT point = { 1, 0 };
    CheckHr(device->CopyRects(staging, &rect, 1, targetInterface, &point), D3D_OK,
            "partial CopyRects to a backend target");
    Check(backend.Texel(key, 1, 0) == 0x01000005u && backend.Texel(key, 2, 0) == 0x01000006u &&
              backend.Texel(key, 0, 0) == 0x02000000u && backend.Texel(key, 3, 1) == 0x02000007u,
          "a partial copy is a read-modify-write of the target");

    // While the backbuffer (CPU storage) is current, a clear does not
    // reach the hook; it does once the backend target is bound.
    CheckHr(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0x11223344u, 0.5f, 7), D3D_OK,
            "Clear while a CPU target is current");
    Check(backend.clearCalls == 0, "a CPU clear does not reach the backend");
    CheckHr(device->SetRenderTarget(targetInterface, nullptr), D3D_OK, "SetRenderTarget");
    CheckHr(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0x11223344u, 0.5f, 7), D3D_OK,
            "Clear on a bound backend target");
    Check(backend.clearCalls == 1 && backend.clearFlags == D3DCLEAR_TARGET &&
              backend.clearColor == 0x11223344u && backend.clearZ == 0.5f &&
              backend.clearStencil == 7,
          "a whole clear on the bound backend target goes to the clear hook");

    const D3DRECT rects[] = { { 1, 0, 3, 1 } };
    // A rectangle list on the bound backend target is the backend's own
    // clear too: the rectangles and every plane go to the clear hook.
    IDirect3DSurface8* depthSurface = nullptr;
    CheckHr(device->CreateDepthStencilSurface(4, 2, D3DFMT_D24S8, D3DMULTISAMPLE_NONE,
                                              &depthSurface),
            D3D_OK, "CreateDepthStencilSurface");
    CheckHr(device->SetRenderTarget(targetInterface, depthSurface), D3D_OK,
            "SetRenderTarget with a depth surface");
    CheckHr(device->Clear(1, rects, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x03000000u, 0.0f, 0),
            D3D_OK, "Clear with a rectangle list");
    Check(backend.clearRectCount == 1 &&
              backend.clearFlags == (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER) &&
              backend.clearZ == 0.0f,
          "a rectangle clear hands the backend its rectangles and every plane");
    Check(backend.Texel(key, 1, 0) == 0x03000000u && backend.Texel(key, 2, 0) == 0x03000000u &&
              backend.Texel(key, 0, 0) == 0x11223344u,
          "a rectangle clear fills only its rectangles");
    Check(!backend.Logged("rectangles were dropped"),
          "a rectangle clear drops no plane on a hooked backend target");
    Release(depthSurface);

    // A backend target the backend cannot reach keeps a CPU image that
    // mirrored every copy and clear, and the copy goes through it instead
    // of failing.
    backend.reachable = false;
    CheckHr(device->CopyRects(targetInterface, nullptr, 0, staging, nullptr), D3D_OK,
            "CopyRects from an unreachable target");
    Check(SurfaceTexel(staging, 1, 0, false, 0) == 0x03000000u &&
              SurfaceTexel(staging, 0, 0, false, 0) == 0x11223344u,
          "the unreachable target answers from its CPU mirror");
    Check(backend.Logged("could not read"), "the unreachable read is reported");
    CheckHr(device->CopyRects(image, nullptr, 0, targetInterface, nullptr), D3D_OK,
            "CopyRects to an unreachable target");
    Check(backend.Logged("could not write"), "the unreachable write is reported");
    backend.reachable = true;
    CheckHr(device->CopyRects(targetInterface, nullptr, 0, staging, nullptr), D3D_OK,
            "CopyRects from a reachable target again");
    Check(SurfaceTexel(staging, 1, 0, false, 0) == 0x03000000u,
          "an unreachable write left the backend target unchanged");

    Release(image);
    Release(staging);
    Release(targetInterface);
    Check(backend.targets.find(key) != backend.targets.end(), "the fake target survives");
    delete device;

    // Without hooks a backend target is served by CPU storage alone.
    Device* bare = NewDevice();
    if(bare != nullptr)
    {
        IDirect3DSurface8* unreachable = nullptr;
        bare->CreateRenderTarget(4, 2, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &unreachable);
        AsSurface(unreachable)->SetBackendTarget(key);
        IDirect3DSurface8* destination = NewPatternSurface(bare, 4, 2, 0xFF000000u);
        CheckHr(bare->CopyRects(unreachable, nullptr, 0, destination, nullptr), D3D_OK,
                "CopyRects from a hookless backend target");
        Check(SurfaceTexel(destination, 0, 0, false, 0) == 0,
              "a fresh target's CPU image is zero");
        CheckHr(bare->SetRenderTarget(unreachable, nullptr), D3D_OK, "SetRenderTarget");
        CheckHr(bare->Clear(0, nullptr, D3DCLEAR_TARGET, 0x11223344u, 0.0f, 0), D3D_OK,
                "Clear without a hook");
        CheckHr(bare->CopyRects(unreachable, nullptr, 0, destination, nullptr), D3D_OK,
                "CopyRects after a hookless clear");
        Check(SurfaceTexel(destination, 3, 1, false, 0) == 0x11223344u,
              "a hookless clear fills CPU storage");
        Release(destination);
        Release(unreachable);
        delete bare;
    }
}

// ******************************************************************
// * State get/set round trips
// ******************************************************************

void TestStateRoundTrip(Device* device)
{
    CheckHr(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE), D3D_OK, "SetRenderState");
    DWORD value = 0;
    CheckHr(device->GetRenderState(D3DRS_ZENABLE, &value), D3D_OK, "GetRenderState");
    Check(value == D3DZB_TRUE, "render state round trip");
    CheckHr(device->GetRenderState(static_cast<D3DRENDERSTATETYPE>(999), &value),
            D3DERR_INVALIDCALL, "an out-of-range render state is refused");

    CheckHr(device->SetTextureStageState(5, D3DTSS_COLOROP, D3DTOP_ADD), D3D_OK,
            "SetTextureStageState stage 5");
    CheckHr(device->GetTextureStageState(5, D3DTSS_COLOROP, &value), D3D_OK,
            "GetTextureStageState stage 5");
    Check(value == D3DTOP_ADD, "texture stage state round trip");
    CheckHr(device->SetTextureStageState(8, D3DTSS_COLOROP, D3DTOP_ADD), D3DERR_INVALIDCALL,
            "stage 8 is refused");

    D3DMATRIX matrix = {};
    matrix._11 = 2.0f;
    matrix._22 = 2.0f;
    matrix._33 = 2.0f;
    matrix._44 = 2.0f;
    CheckHr(device->SetTransform(D3DTS_WORLDMATRIX(200), &matrix), D3D_OK,
            "SetTransform world 200");
    D3DMATRIX read = {};
    CheckHr(device->GetTransform(D3DTS_WORLDMATRIX(200), &read), D3D_OK, "GetTransform world 200");
    Check(read._11 == 2.0f, "transform round trip");
    CheckHr(device->GetTransform(D3DTS_WORLDMATRIX(255), &read), D3D_OK, "GetTransform world 255");
    Check(read._11 == 1.0f && read._41 == 0.0f, "an unset transform is identity");
    D3DMATRIX translation = {};
    translation._11 = translation._22 = translation._33 = translation._44 = 1.0f;
    translation._41 = 5.0f;
    CheckHr(device->MultiplyTransform(D3DTS_WORLDMATRIX(200), &translation), D3D_OK,
            "MultiplyTransform");
    CheckHr(device->GetTransform(D3DTS_WORLDMATRIX(200), &read), D3D_OK, "GetTransform product");
    // diag(2) then a translation by 5: the translation is scaled by the
    // existing matrix, as `new * current` gives.
    Check(read._11 == 2.0f && read._41 == 10.0f,
          "MultiplyTransform premultiplies the new matrix");

    D3DVIEWPORT8 viewport = { 8, 4, 320, 240, 0.1f, 0.9f };
    D3DVIEWPORT8 viewportRead = {};
    CheckHr(device->SetViewport(&viewport), D3D_OK, "SetViewport");
    CheckHr(device->GetViewport(&viewportRead), D3D_OK, "GetViewport");
    Check(std::memcmp(&viewport, &viewportRead, sizeof(viewport)) == 0, "viewport round trip");

    D3DMATERIAL8 material = {};
    material.Diffuse.r = 0.25f;
    material.Power = 8.0f;
    D3DMATERIAL8 materialRead = {};
    CheckHr(device->SetMaterial(&material), D3D_OK, "SetMaterial");
    CheckHr(device->GetMaterial(&materialRead), D3D_OK, "GetMaterial");
    Check(materialRead.Diffuse.r == 0.25f && materialRead.Power == 8.0f, "material round trip");

    const float plane[4] = { 1.0f, 0.0f, 0.0f, -4.0f };
    float planeRead[4] = {};
    CheckHr(device->SetClipPlane(2, plane), D3D_OK, "SetClipPlane");
    CheckHr(device->GetClipPlane(2, planeRead), D3D_OK, "GetClipPlane");
    Check(std::memcmp(plane, planeRead, sizeof(plane)) == 0, "clip plane round trip");
    CheckHr(device->SetClipPlane(6, plane), D3DERR_INVALIDCALL, "clip plane 6 is refused");

    D3DCLIPSTATUS8 clipStatus = { 3, 7 };
    D3DCLIPSTATUS8 clipStatusRead = {};
    CheckHr(device->SetClipStatus(&clipStatus), D3D_OK, "SetClipStatus");
    CheckHr(device->GetClipStatus(&clipStatusRead), D3D_OK, "GetClipStatus");
    Check(clipStatusRead.ClipUnion == 3 && clipStatusRead.ClipIntersection == 7,
          "clip status round trip");

    D3DLIGHT8 light = {};
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = 0.5f;
    BOOL enabled = TRUE;
    CheckHr(device->GetLight(4, &light), D3DERR_INVALIDCALL, "an unset light cannot be read");
    CheckHr(device->SetLight(4, &light), D3D_OK, "SetLight");
    CheckHr(device->GetLight(4, &light), D3D_OK, "GetLight");
    Check(light.Type == D3DLIGHT_DIRECTIONAL && light.Diffuse.r == 0.5f, "light round trip");
    CheckHr(device->LightEnable(4, FALSE), D3D_OK, "LightEnable");
    CheckHr(device->GetLightEnable(4, &enabled), D3D_OK, "GetLightEnable");
    Check(enabled == FALSE, "light enable round trip");
    CheckHr(device->SetLight(256, &light), D3DERR_INVALIDCALL, "light 256 is refused");

    const float constants[8] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f };
    float constantsRead[8] = {};
    CheckHr(device->SetVertexShaderConstant(94, constants, 2), D3D_OK,
            "SetVertexShaderConstant at the end of the file");
    CheckHr(device->GetVertexShaderConstant(94, constantsRead, 2), D3D_OK,
            "GetVertexShaderConstant");
    Check(std::memcmp(constants, constantsRead, sizeof(constants)) == 0,
          "vertex shader constant round trip");
    CheckHr(device->SetVertexShaderConstant(95, constants, 2), D3DERR_INVALIDCALL,
            "vertex shader constants stop at register 96");
    CheckHr(device->SetPixelShaderConstant(7, constants, 1), D3D_OK, "SetPixelShaderConstant");
    CheckHr(device->SetPixelShaderConstant(7, constants, 2), D3DERR_INVALIDCALL,
            "pixel shader constants stop at register 8");
}

// ******************************************************************
// * Bindings hold no references, and dying resources are forgotten
// ******************************************************************

void TestBindingsAndForgetting(Device* device)
{
    IDirect3DTexture8* texture = nullptr;
    device->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture);
    IDirect3DVertexBuffer8* vertexBuffer = nullptr;
    device->CreateVertexBuffer(64, 0, 0, D3DPOOL_MANAGED, &vertexBuffer);
    IDirect3DIndexBuffer8* indexBuffer = nullptr;
    device->CreateIndexBuffer(64, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indexBuffer);
    IDirect3DSurface8* surface = nullptr;
    device->CreateImageSurface(8, 8, D3DFMT_A8R8G8B8, &surface);

    CheckHr(device->SetTexture(2, texture), D3D_OK, "SetTexture");
    Check(Refs(texture) == 1, "SetTexture keeps no reference");
    IDirect3DBaseTexture8* bound = nullptr;
    CheckHr(device->GetTexture(2, &bound), D3D_OK, "GetTexture");
    Check(bound == texture && Refs(texture) == 2, "GetTexture returns a held reference");
    if(bound != nullptr)
    {
        bound->Release();
    }
    CheckHr(device->GetTexture(0, &bound), D3D_OK, "GetTexture on an unset stage");
    Check(bound == nullptr, "an unset stage has no texture");
    CheckHr(device->SetTexture(0, reinterpret_cast<IDirect3DBaseTexture8*>(surface)),
            D3DERR_INVALIDCALL, "a surface is not a texture");

    CheckHr(device->SetStreamSource(1, vertexBuffer, 24), D3D_OK, "SetStreamSource");
    Check(Refs(vertexBuffer) == 1, "SetStreamSource keeps no reference");
    IDirect3DVertexBuffer8* stream = nullptr;
    UINT stride = 0;
    CheckHr(device->GetStreamSource(1, &stream, &stride), D3D_OK, "GetStreamSource");
    Check(stream == vertexBuffer && stride == 24 && Refs(vertexBuffer) == 2,
          "GetStreamSource returns the buffer and its stride");
    if(stream != nullptr)
    {
        stream->Release();
    }
    CheckHr(device->SetIndices(indexBuffer, 10), D3D_OK, "SetIndices");
    Check(Refs(indexBuffer) == 1, "SetIndices keeps no reference");
    IDirect3DIndexBuffer8* indices = nullptr;
    UINT base = 0;
    CheckHr(device->GetIndices(&indices, &base), D3D_OK, "GetIndices");
    Check(indices == indexBuffer && base == 10 && Refs(indexBuffer) == 2,
          "GetIndices returns the buffer and the base vertex index");
    if(indices != nullptr)
    {
        indices->Release();
    }

    DWORD token = 0;
    CheckHr(device->BeginStateBlock(), D3D_OK, "BeginStateBlock");
    CheckHr(device->SetTexture(3, texture), D3D_OK, "SetTexture while recording");
    CheckHr(device->SetIndices(indexBuffer, 17), D3D_OK, "SetIndices while recording");
    CheckHr(device->EndStateBlock(&token), D3D_OK, "EndStateBlock");
    Check(Refs(texture) == 1, "a recorded block keeps no reference");

    CheckHr(device->SetTexture(3, nullptr), D3D_OK, "Clear texture before replay");
    CheckHr(device->SetIndices(nullptr, 0), D3D_OK, "Clear indices before replay");
    CheckHr(device->ApplyStateBlock(token), D3D_OK, "Replay resource bindings");
    CheckHr(device->GetTexture(3, &bound), D3D_OK, "Read replayed texture");
    Check(bound == texture, "a recorded texture retains its full pointer");
    if(bound)
    {
        bound->Release();
    }
    CheckHr(device->GetIndices(&indices, &base), D3D_OK, "Read replayed indices");
    Check(indices == indexBuffer && base == 17, "replay restores both index binding fields");
    if(indices)
    {
        indices->Release();
    }

    // The guest releases everything: Release() must reach zero, as the
    // HLE's release hub requires.
    Check(texture->Release() == 0 && vertexBuffer->Release() == 0 &&
              indexBuffer->Release() == 0,
          "bound resources are released to zero");
    CheckHr(device->GetTexture(2, &bound), D3D_OK, "GetTexture after the texture died");
    Check(bound == nullptr, "a dead texture is no longer bound");
    CheckHr(device->GetStreamSource(1, &stream, &stride), D3D_OK,
            "GetStreamSource after the buffer died");
    Check(stream == nullptr && stride == 0, "a dead stream buffer is no longer bound");
    CheckHr(device->GetIndices(&indices, &base), D3D_OK, "GetIndices after the buffer died");
    Check(indices == nullptr && base == 0, "a dead index buffer is no longer bound");
    CheckHr(device->ApplyStateBlock(token), D3D_OK, "ApplyStateBlock with a dead texture");
    CheckHr(device->GetTexture(3, &bound), D3D_OK, "GetTexture after applying the block");
    Check(bound == nullptr, "a dead texture is not replayed from a block");
    CheckHr(device->GetIndices(&indices, &base), D3D_OK, "Read indices after replaying a dead buffer");
    Check(indices == nullptr && base == 0, "a forgotten index binding has no base offset");
    Release(surface);
}

// ******************************************************************
// * State-block tokens
// ******************************************************************

void TestStateBlocks(Device* device)
{
    IDirect3DTexture8* texture = nullptr;
    device->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture);

    // A recorded block replays only the calls made inside it.
    CheckHr(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE), D3D_OK, "SetRenderState");
    CheckHr(device->BeginStateBlock(), D3D_OK, "BeginStateBlock");
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_WIREFRAME), D3D_OK,
            "recording a render state");
    CheckHr(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), D3D_OK,
            "recording a second render state");
    CheckHr(device->SetRenderState(D3DRS_ALPHAREF, 5), D3D_OK, "recording ALPHAREF");
    CheckHr(device->SetRenderState(D3DRS_ALPHAREF, 9), D3D_OK, "recording ALPHAREF again");
    CheckHr(device->SetTexture(1, texture), D3D_OK, "recording a texture");
    D3DMATRIX view = {};
    view._22 = 3.0f;
    CheckHr(device->SetTransform(D3DTS_VIEW, &view), D3D_OK, "recording a transform");
    const float constants[16] = { 1.0f, 2.0f, 3.0f, 4.0f, 0, 0, 0, 0, 0, 0, 0, 0, 9.0f, 9.0f,
                                  9.0f, 9.0f };
    CheckHr(device->SetVertexShaderConstant(0, constants, 4), D3D_OK, "recording constants");
    DWORD token = 0;
    CheckHr(device->ApplyStateBlock(1), D3DERR_INVALIDCALL, "ApplyStateBlock while recording");
    CheckHr(device->BeginStateBlock(), D3DERR_INVALIDCALL, "BeginStateBlock twice");
    CheckHr(device->DeleteStateBlock(1), D3DERR_INVALIDCALL, "DeleteStateBlock while recording");
    CheckHr(device->EndStateBlock(&token), D3D_OK, "EndStateBlock");
    const DWORD recorded = token;
    Check(recorded != 0, "EndStateBlock mints a token");
    CheckHr(device->EndStateBlock(&token), D3DERR_INVALIDCALL, "EndStateBlock without a begin");

    DWORD value = 0;
    CheckHr(device->GetRenderState(D3DRS_ALPHAREF, &value), D3D_OK, "GetRenderState");
    Check(value == 9, "the last recording of a state wins live");

    CheckHr(device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE), D3D_OK, "change ZENABLE");
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID), D3D_OK, "change FILLMODE");
    CheckHr(device->SetTexture(1, nullptr), D3D_OK, "unbind the texture");
    CheckHr(device->ApplyStateBlock(recorded), D3D_OK, "ApplyStateBlock recorded");
    CheckHr(device->GetRenderState(D3DRS_FILLMODE, &value), D3D_OK, "GetRenderState FILLMODE");
    const bool fillMode = value == D3DFILL_WIREFRAME;
    CheckHr(device->GetRenderState(D3DRS_CULLMODE, &value), D3D_OK, "GetRenderState CULLMODE");
    const bool cullMode = value == D3DCULL_NONE;
    CheckHr(device->GetRenderState(D3DRS_ALPHAREF, &value), D3D_OK, "GetRenderState ALPHAREF");
    const bool alphaRef = value == 9;
    CheckHr(device->GetRenderState(D3DRS_ZENABLE, &value), D3D_OK, "GetRenderState ZENABLE");
    IDirect3DBaseTexture8* bound = nullptr;
    device->GetTexture(1, &bound);
    if(bound != nullptr)
    {
        bound->Release();
    }
    D3DMATRIX viewRead = {};
    device->GetTransform(D3DTS_VIEW, &viewRead);
    float constantsRead[16] = {};
    device->GetVertexShaderConstant(0, constantsRead, 4);
    Check(fillMode && cullMode && alphaRef, "a recorded block replays its render states");
    Check(value == D3DZB_FALSE, "a recorded block leaves state set outside it alone");
    Check(bound == texture, "a recorded block replays its texture");
    Check(viewRead._22 == 3.0f && viewRead._11 == 0.0f,
          "a recorded block replays its transform");
    Check(constantsRead[0] == 1.0f && constantsRead[15] == 9.0f,
          "a recorded block replays its constants");

    // A captured block restores the whole state.
    CheckHr(device->CreateStateBlock(D3DSBT_ALL, &token), D3D_OK, "CreateStateBlock");
    const DWORD captured = token;
    Check(captured != 0 && captured != recorded, "CreateStateBlock mints a distinct token");
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID), D3D_OK, "change FILLMODE");
    CheckHr(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW), D3D_OK, "change CULLMODE");
    CheckHr(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE), D3D_OK, "change ZENABLE");
    CheckHr(device->SetTexture(1, nullptr), D3D_OK, "unbind the texture");
    CheckHr(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), D3D_OK,
            "change a texture stage state");
    const float zero[16] = {};
    CheckHr(device->SetVertexShaderConstant(0, zero, 4), D3D_OK, "clear the constants");
    CheckHr(device->ApplyStateBlock(captured), D3D_OK, "ApplyStateBlock captured");
    device->GetRenderState(D3DRS_FILLMODE, &value);
    const bool fillRestored = value == D3DFILL_WIREFRAME;
    device->GetRenderState(D3DRS_CULLMODE, &value);
    const bool cullRestored = value == D3DCULL_NONE;
    device->GetRenderState(D3DRS_ZENABLE, &value);
    const bool zRestored = value == D3DZB_FALSE;
    device->GetTexture(1, &bound);
    if(bound != nullptr)
    {
        bound->Release();
    }
    device->GetTextureStageState(0, D3DTSS_COLOROP, &value);
    const bool stageRestored = value == D3DTOP_MODULATE;
    device->GetVertexShaderConstant(0, constantsRead, 4);
    const bool constantsRestored = constantsRead[0] == 1.0f && constantsRead[15] == 9.0f;
    Check(fillRestored && cullRestored && zRestored, "a captured block restores render states");
    Check(bound == texture, "a captured block restores its textures");
    Check(stageRestored, "a captured block restores texture stage states to the defaults");
    Check(constantsRestored, "a captured block restores shader constants");

    // CaptureStateBlock replaces the block's content with the current state.
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_POINT), D3D_OK, "change FILLMODE");
    CheckHr(device->CaptureStateBlock(captured), D3D_OK, "CaptureStateBlock");
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID), D3D_OK, "change FILLMODE");
    CheckHr(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW), D3D_OK, "change CULLMODE");
    CheckHr(device->ApplyStateBlock(captured), D3D_OK, "ApplyStateBlock recaptured");
    device->GetRenderState(D3DRS_FILLMODE, &value);
    const bool fillRecaptured = value == D3DFILL_POINT;
    device->GetRenderState(D3DRS_CULLMODE, &value);
    Check(fillRecaptured && value == D3DCULL_NONE,
          "CaptureStateBlock captures the whole current state");

    // Deleted and unknown tokens are no-ops.
    CheckHr(device->DeleteStateBlock(captured), D3D_OK, "DeleteStateBlock");
    CheckHr(device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID), D3D_OK, "change FILLMODE");
    CheckHr(device->ApplyStateBlock(captured), D3D_OK, "ApplyStateBlock on a deleted token");
    CheckHr(device->DeleteStateBlock(captured), D3D_OK, "DeleteStateBlock twice");
    CheckHr(device->ApplyStateBlock(0x7FFFFFFF), D3D_OK, "ApplyStateBlock on an unknown token");
    CheckHr(device->CaptureStateBlock(0x7FFFFFFF), D3D_OK,
            "CaptureStateBlock on an unknown token");
    CheckHr(device->DeleteStateBlock(0x7FFFFFFF), D3D_OK, "DeleteStateBlock on an unknown token");
    device->GetRenderState(D3DRS_FILLMODE, &value);
    Check(value == D3DFILL_SOLID, "a deleted block applies nothing");
    CheckHr(device->CreateStateBlock(D3DSBT_PIXELSTATE, &token), D3DERR_INVALIDCALL,
            "CreateStateBlock only captures whole states");
    Release(texture);
}

// ******************************************************************
// * Shaders
// ******************************************************************

void TestShaders(Device* device)
{
    DWORD vertexShader = 0;
    CheckHr(device->CreateVertexShader(nullptr, nullptr, &vertexShader, 0), D3D_OK,
            "CreateVertexShader");
    const DWORD first = vertexShader;
    DWORD second = 0;
    CheckHr(device->CreateVertexShader(nullptr, nullptr, &second, 0), D3D_OK,
            "CreateVertexShader again");
    Check(first != 0 && second != 0 && first != second, "shader handles are distinct and nonzero");
    CheckHr(device->SetVertexShader(first), D3D_OK, "SetVertexShader");
    CheckHr(device->GetVertexShader(&vertexShader), D3D_OK, "GetVertexShader");
    Check(vertexShader == first, "vertex shader round trip");
    const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
    CheckHr(device->SetVertexShader(fvf), D3D_OK, "SetVertexShader with an FVF");
    device->GetVertexShader(&vertexShader);
    Check(vertexShader == fvf, "an FVF passes through as the vertex shader");
    DWORD size = 99;
    CheckHr(device->GetVertexShaderFunction(second, nullptr, &size), D3D_OK,
            "GetVertexShaderFunction size query");
    Check(size == 0, "shader bodies live in the HLE's registries, not here");
    CheckHr(device->DeleteVertexShader(first), D3D_OK, "DeleteVertexShader");
    CheckHr(device->DeleteVertexShader(first), D3DERR_INVALIDCALL,
            "deleting an unknown vertex shader is refused");
    CheckHr(device->DeleteVertexShader(second), D3D_OK, "DeleteVertexShader");
    CheckHr(device->CreateVertexShader(nullptr, nullptr, nullptr, 0), D3DERR_INVALIDCALL,
            "CreateVertexShader needs a handle output");

    DWORD pixelShader = 0;
    CheckHr(device->CreatePixelShader(nullptr, &pixelShader), D3DERR_INVALIDCALL,
            "CreatePixelShader needs a function");
    const DWORD function[] = { 0xFFFF0100, 0x0000FFFF };
    CheckHr(device->CreatePixelShader(function, &pixelShader), D3D_OK, "CreatePixelShader");
    const DWORD pixel = pixelShader;
    Check(pixel != 0, "a pixel shader handle is nonzero");
    CheckHr(device->SetPixelShader(pixel), D3D_OK, "SetPixelShader");
    CheckHr(device->GetPixelShader(&pixelShader), D3D_OK, "GetPixelShader");
    Check(pixelShader == pixel, "pixel shader round trip");
    CheckHr(device->SetPixelShader(0x12345678u), D3DERR_INVALIDCALL,
            "an unknown pixel shader handle is refused");
    device->GetPixelShader(&pixelShader);
    Check(pixelShader == pixel, "a refused selection leaves the shader unchanged");
    CheckHr(device->DeletePixelShader(pixel), D3D_OK, "DeletePixelShader");
    device->GetPixelShader(&pixelShader);
    Check(pixelShader == 0, "deleting the selected pixel shader selects fixed function");
    CheckHr(device->DeletePixelShader(pixel), D3DERR_INVALIDCALL,
            "deleting an unknown pixel shader is refused");
}

// ******************************************************************
// * CPU clears and refused draws
// ******************************************************************

void TestCpuClearAndRefusedDraws(Device* device)
{
    IDirect3DSurface8* target = nullptr;
    device->CreateRenderTarget(4, 4, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &target);
    IDirect3DSurface8* depth = nullptr;
    device->CreateDepthStencilSurface(4, 4, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, &depth);
    CheckHr(device->SetRenderTarget(target, nullptr), D3D_OK, "SetRenderTarget without depth");
    CheckHr(device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.5f, 0), D3DERR_INVALIDCALL,
            "clearing depth without a depth surface is refused");
    CheckHr(device->SetRenderTarget(target, depth), D3D_OK, "SetRenderTarget with depth");
    CheckHr(device->SetRenderTarget(depth, nullptr), D3DERR_INVALIDCALL,
            "a depth surface is not a render target");
    CheckHr(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL,
                          0xFF102030u, 0.5f, 0x3Cu),
            D3D_OK, "whole CPU clear");
    IDirect3DSurface8* probe = nullptr;
    CheckHr(device->CreateImageSurface(4, 4, D3DFMT_A8R8G8B8, &probe), D3D_OK, "probe surface");
    CheckHr(device->CopyRects(target, nullptr, 0, probe, nullptr), D3D_OK,
            "CopyRects from a CPU render target");
    Check(SurfaceTexel(probe, 2, 3, false, 0) == 0xFF102030u, "the color plane is cleared");
    // The depth surface holds CPU storage: copy it into a lockable texture
    // of the same format (image surfaces refuse depth formats).
    IDirect3DTexture8* depthTexture = nullptr;
    CheckHr(device->CreateTexture(4, 4, 1, 0, D3DFMT_D24S8, D3DPOOL_MANAGED, &depthTexture),
            D3D_OK, "depth texture");
    if(depthTexture != nullptr)
    {
        IDirect3DSurface8* depthLevel = nullptr;
        CheckHr(depthTexture->GetSurfaceLevel(0, &depthLevel), D3D_OK, "depth texture level");
        CheckHr(device->CopyRects(depth, nullptr, 0, depthLevel, nullptr), D3D_OK,
                "CopyRects from the depth surface");
        Check(ReadTexel(depthTexture, 0, 1, 1) == 0x7FFFFF3Cu,
              "D24S8 clears to z in the high 24 bits and stencil in the low 8");
        if(depthLevel != nullptr)
        {
            depthLevel->Release();
        }
        depthTexture->Release();
    }
    const D3DRECT rects[] = { { 0, 0, 2, 2 } };
    CheckHr(device->Clear(1, rects, D3DCLEAR_TARGET, 0xFF0000FFu, 0.0f, 0), D3D_OK,
            "rectangle CPU clear");
    CheckHr(device->CopyRects(target, nullptr, 0, probe, nullptr), D3D_OK,
            "CopyRects after the rectangle clear");
    Check(SurfaceTexel(probe, 0, 0, false, 0) == 0xFF0000FFu &&
              SurfaceTexel(probe, 3, 3, false, 0) == 0xFF102030u,
          "a rectangle CPU clear fills only its rectangle");
    CheckHr(device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 2.0f, 0), D3DERR_INVALIDCALL,
            "a depth plane clear outside [0, 1] is refused");
    CheckHr(device->Clear(1, nullptr, D3DCLEAR_TARGET, 0, 0.0f, 0), D3DERR_INVALIDCALL,
            "a rectangle count without rectangles is refused");
    Release(probe);
    Release(target);
    Release(depth);

    const DWORD function[] = { 0xFFFF0100, 0x0000FFFF };
    CheckHr(device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1), D3DERR_INVALIDCALL, "DrawPrimitive");
    CheckHr(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 3, 0, 1), D3DERR_INVALIDCALL,
            "DrawIndexedPrimitive");
    CheckHr(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, function, 16), D3DERR_INVALIDCALL,
            "DrawPrimitiveUP");
    CheckHr(device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 3, 1, function, D3DFMT_INDEX16,
                                           function, 16),
            D3DERR_INVALIDCALL, "DrawIndexedPrimitiveUP");
}

void TestRefusalIsLogged()
{
    FakeBackend backend;
    FakeBackend::current = &backend;
    Device* device = NewDevice(FakeBackend::Hooks());
    if(device == nullptr)
    {
        return;
    }
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, nullptr, 0);
    Check(backend.Logged("DrawPrimitiveUP reached the native device"),
          "a refused draw leaves a diagnostic");
    device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 3, 1, nullptr, D3DFMT_INDEX16,
                                   nullptr, 16);
    Check(backend.Logged("DrawIndexedPrimitiveUP reached the native device"),
          "every refused draw names itself");
    delete device;
}

// ******************************************************************
// * Teardown with live resources
// ******************************************************************

void TestTeardown()
{
    Device* device = NewDevice();
    if(device == nullptr)
    {
        return;
    }
    IDirect3DTexture8* texture = nullptr;
    device->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture);
    IDirect3DVertexBuffer8* vertexBuffer = nullptr;
    device->CreateVertexBuffer(64, 0, 0, D3DPOOL_MANAGED, &vertexBuffer);
    delete device;
    Check(texture != nullptr && vertexBuffer != nullptr, "resources created before teardown");
    if(texture != nullptr)
    {
        WriteTexel(texture, 0, 3, 2, 0x0F0F0F0Fu);
        Check(ReadTexel(texture, 0, 3, 2) == 0x0F0F0F0Fu,
              "a resource stays usable after its device is gone");
        Check(texture->Release() == 0, "an orphaned resource still releases to zero");
    }
    if(vertexBuffer != nullptr)
    {
        Check(vertexBuffer->Release() == 0, "an orphaned buffer still releases to zero");
    }
}

} // namespace

// ******************************************************************
// * The HLE bridge
// ******************************************************************

void TestBridge()
{
    // The d3d8 HLE reaches the device through native_bridge.h only: it
    // passes formats and interfaces as plain values.
    long result = E_FAIL;
    Device* device = CreateInitializedDevice(FakeBackend::Hooks(), 320, 200,
                                             D3DFMT_A8R8G8B8, D3DFMT_D24S8,
                                             &result, 2);
    CheckHr(static_cast<HRESULT>(result), D3D_OK, "CreateInitializedDevice");
    if(device == nullptr)
    {
        return;
    }
    IDirect3DDevice8* interface8 = static_cast<IDirect3DDevice8*>(DeviceInterface(device));
    Check(interface8 == device->Interface(), "DeviceInterface returns the device interface");
    IDirect3DSurface8* backBuffer = nullptr;
    CheckHr(interface8->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backBuffer), D3D_OK,
            "GetBackBuffer on a bridged device");
    D3DSURFACE_DESC description = {};
    CheckHr(backBuffer->GetDesc(&description), D3D_OK, "backbuffer GetDesc");
    Check(description.Width == 320 && description.Height == 200 &&
              description.Format == D3DFMT_A8R8G8B8,
          "the bridged device keeps the requested backbuffer");
    IDirect3DSurface8* second = nullptr;
    CheckHr(interface8->GetBackBuffer(1, D3DBACKBUFFER_TYPE_MONO, &second), D3D_OK,
            "second surface in a two-buffer chain");
    Check(second && second != backBuffer && SUCCEEDED(second->GetDesc(&description)) &&
              description.Width == 320 && description.Height == 200,
          "second buffer has independent identity and the requested extent");
    Release(second);
    CheckHr(interface8->GetBackBuffer(2, D3DBACKBUFFER_TYPE_MONO, &second), D3DERR_INVALIDCALL,
            "no third backbuffer");
    SetSurfaceBackendTarget(backBuffer, nullptr);
    Check(AsSurface(backBuffer)->IsBackendTarget() &&
              AsSurface(backBuffer)->TargetKey() == nullptr,
          "SetSurfaceBackendTarget flags a native surface");
    Release(backBuffer);
    IDirect3DSurface8* depth = nullptr;
    CheckHr(interface8->GetDepthStencilSurface(&depth), D3D_OK,
            "the bridged device has the requested depth surface");
    Release(depth);
    DestroyDevice(device);
    Check(DeviceInterface(nullptr) == nullptr, "DeviceInterface of no device");
    DestroyDevice(nullptr);

    // Creation failures report through the result and return no device.
    long failed = D3D_OK;
    Check(CreateInitializedDevice(BackendHooks{}, 320, 200, D3DFMT_UNKNOWN,
                                  D3DFMT_UNKNOWN, &failed) == nullptr &&
              FAILED(static_cast<HRESULT>(failed)),
          "an unknown backbuffer format is refused");
    failed = D3D_OK;
    Check(CreateInitializedDevice(BackendHooks{}, 320, 200, D3DFMT_A8R8G8B8,
                                  D3DFMT_A8R8G8B8, &failed) == nullptr &&
              FAILED(static_cast<HRESULT>(failed)),
          "a color format as depth-stencil surface is refused");
    Check(CreateInitializedDevice(BackendHooks{}, 320, 200, D3DFMT_A8R8G8B8,
                                  D3DFMT_UNKNOWN, nullptr) == nullptr,
          "a missing result pointer is refused");
    failed = E_FAIL;
    Device* depthless = CreateInitializedDevice(BackendHooks{}, 64, 48,
                                                D3DFMT_X8R8G8B8, D3DFMT_UNKNOWN,
                                                &failed);
    Check(depthless != nullptr && failed == D3D_OK,
          "D3DFMT_UNKNOWN as depth format creates no depth surface");
    if(depthless != nullptr)
    {
        IDirect3DSurface8* none = nullptr;
        CheckHr(depthless->GetDepthStencilSurface(&none), D3DERR_NOTFOUND,
                "a depthless device has no depth surface");
        DestroyDevice(depthless);
    }

    // The adapter table and the caps the HLE reports in place of host ones.
    std::size_t count = 0;
    const DisplayMode* modes = AdapterModes(&count);
    Check(count >= 2 && modes[0].width == 640 && modes[0].height == 480 &&
              modes[0].format == D3DFMT_X8R8G8B8,
          "the Xbox mode table starts at 640x480");
    Check(Device::AdapterModes().size() == count, "the device table matches the bridge table");
    const DeviceCaps caps = ReportedCaps();
    Check(caps.deviceType == D3DDEVTYPE_HAL &&
              (caps.devCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0 &&
              caps.maxPointSize > 0.0f &&
              (caps.presentationIntervals & D3DPRESENT_INTERVAL_IMMEDIATE) != 0,
          "reported caps");
    D3DCAPS8 filled = {};
    Device::FillCaps(&filled);
    Check(filled.MaxPointSize == caps.maxPointSize && filled.DevCaps == caps.devCaps,
          "FillCaps reports the same values");
}

static void TestResourcePublication()
{
    struct Native
    {
        unsigned releases = 0;
        void Release() { ++releases; }
    } native;
    struct Wrapper
    {
        Native* EmuBaseTexture8;
        Native* EmuSurface8;
    };
    struct FailedWrapper : Wrapper
    {
        FailedWrapper() { throw std::bad_alloc(); }
    };
    cxbx::d3d8::ResourceRegistry<Wrapper> resources;
    Wrapper sentinel{};
    Wrapper* guest = &sentinel;
    Native* missing = nullptr;
    CheckHr(resources.PublishTexture(D3DERR_INVALIDCALL, missing, &guest), D3DERR_INVALIDCALL, "native failure");
    Check(!guest && !resources.Owns(&sentinel), "no guest on failure");
    CheckHr(resources.PublishTexture(D3D_OK, missing, &guest), E_FAIL, "missing native texture");
    FailedWrapper* failed = nullptr;
    CheckHr(resources.PublishTexture(D3D_OK, &native, &failed), E_OUTOFMEMORY, "wrapper allocation");
    Check(!failed && !resources.KnowsHost(&native) && native.releases == 1, "failed wrapper releases host");
    CheckHr(resources.PublishTexture(D3D_OK, &native, &guest), D3D_OK, "publish texture");
    Check(guest && guest->EmuBaseTexture8 == &native && resources.Owns(guest) && resources.KnowsHost(&native),
          "published both identities");
    resources.ForgetHost(&native);
    Check(resources.ForgetGuest(guest) && !resources.Owns(guest) && !resources.KnowsHost(&native), "forget texture");
    delete guest;

    guest = &sentinel;
    CheckHr(resources.PublishSurface(D3DERR_INVALIDCALL, missing, &guest), D3DERR_INVALIDCALL, "invalid image");
    Check(!guest, "invalid image clears output");
    CheckHr(resources.PublishSurface(D3D_OK, &native, &failed), E_OUTOFMEMORY, "image wrapper allocation");
    Check(!failed && !resources.KnowsHost(&native) && native.releases == 2, "failed image releases host");
    CheckHr(resources.PublishSurface(D3D_OK, &native, &guest), D3D_OK, "publish image");
    Check(guest && guest->EmuSurface8 == &native && !guest->EmuBaseTexture8 &&
              resources.Owns(guest) && resources.KnowsHost(&native),
          "image registered with surface interface");
    resources.ForgetHost(&native);
    resources.ForgetGuest(guest);
    delete guest;
}

static void TestNativeBuffers()
{
    cxbx::d3d8::NativeBuffers buffers;
    int hosts[512]{};
    int guest = 0;
    const BYTE data[4]{ 1, 2, 3, 4 };
    buffers.Adopt(&hosts[0], &guest, data, sizeof(data));
    auto* first = buffers.Find(&hosts[0]);
    BYTE* lock = first->Lock(1, 0);
    lock[0] = 42;
    for(unsigned i = 1; i < std::size(hosts); ++i)
    {
        buffers.Adopt(&hosts[i], &hosts[i], data, sizeof(data));
    }
    auto* live = buffers.Find(&hosts[0]);
    Check(live && live->Lock(1, 1) == lock && lock[0] == 42,
          "guest writes and lock addresses survive more than 256 live buffers");
    Check(live && !live->Lock(3, 2) && !live->Lock(1, UINT_MAX) && !live->Lock(5, 0),
          "lock ranges exclude padding and cannot wrap");
    buffers.Adopt(&hosts[0], &hosts[0], data, sizeof(data));
    buffers.Forget(&hosts[0], &guest);
    auto* replacement = buffers.Find(&hosts[0]);
    Check(replacement && replacement->bytes[1] == 2, "late release preserves a reused host address");
    buffers.Forget(&hosts[0], &hosts[0]);
    Check(!buffers.Find(&hosts[0]), "released native buffer drops its backing store");
}

static void TestGuestBindings()
{
    int key = 0;
    BYTE first[4]{}, second[8]{};
    cxbx::d3d8::RegisteredBuffers<int> buffers;
    buffers.Register(&key, first, sizeof(first));
    first[0] = 7;
    Check(buffers.Find(&key) && buffers.Find(&key)->guestData[0] == 7, "registration sees live guest writes");
    buffers.Register(&key, second, sizeof(second));
    const auto* replacement = buffers.Find(&key);
    Check(replacement && replacement->guestData == second && replacement->byteSize == 8,
          "re-registering replaces both span fields");
    buffers.Forget(&key);
    Check(!buffers.Find(&key), "forgetting a binding leaves no stale address");

    cxbx::d3d8::ResourceBindings<int, cxbx::d3d8::LinearTextureLayout> textures;
    textures.Set(&key, { first, 4, 1, 1, 4, false });
    textures.Find(&key)->writableMapping = true;
    Check(!textures.Set(&key, { second, 8, 2, 1, 4, false, true }), "replace texture layout");
    const auto* layout = textures.Find(&key);
    Check(layout && !layout->writableMapping && layout->shadowMap && layout->dwPitch == 8,
          "replacement clears old write mapping");
    textures.Forget(&key);
    Check(!textures.Find(&key), "release removes linear texture metadata");

    cxbx::d3d8::IndexedDraw draw;
    const WORD indices[] = { 7, 2, 1, 5, 0, 4, 6, 3 };
    WORD scratch[12]{};
    const WORD expected[] = { 7, 2, 1, 7, 1, 5, 0, 4, 6, 0, 6, 3 };
    Check(draw.Prepare(indices, true, 0, scratch) && draw.primitiveCount == 4 &&
              std::ranges::equal(draw.indices, expected),
          "two quad winding orders");
    Check(draw.Fits(12, 20) && !draw.Fits(12, 19) && !draw.Fits(UINT_MAX, 20), "base vertex bounds");
    Check(!draw.Prepare(indices, true, 0, std::span(scratch).first(11)), "short quad storage");
    Check(!draw.Prepare(std::span(indices).first(7), true, 0, scratch), "partial quad");
    const WORD last[] = { 65535, 1, 0 };
    Check(draw.Prepare(last, false, 1, {}) && draw.vertexCount == 65536 && draw.indices.data() == last,
          "all 16-bit indices addressable without expansion");
}

static void TestConcurrentOwnership(Device* device)
{
    IDirect3DTexture8* texture = nullptr;
    if(!CheckHr(device->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture),
                D3D_OK, "create shared texture"))
    {
        return;
    }
    std::barrier phase(5);
    std::array<std::thread, 4> workers;
    for(auto& worker : workers)
    {
        worker = std::thread([&]
                             {
            texture->AddRef();
            phase.arrive_and_wait();
            phase.arrive_and_wait();
            for(unsigned i = 0; i < 1000; ++i)
            {
                texture->AddRef();
                texture->Release();
            }
            texture->Release(); });
    }
    phase.arrive_and_wait();
    Check(Refs(texture) == 5, "workers hold four independent references");
    phase.arrive_and_wait();
    for(auto& worker : workers)
    {
        worker.join();
    }
    Check(texture->Release() == 0, "last owner destroys the shared texture");
}

int main()
{
    TestNativeBuffers();
    TestGuestBindings();
    TestResourcePublication();
    Device* device = NewDevice();
    if(device != nullptr)
    {
        TestConcurrentOwnership(device);
        TestTextureLocks(device);
        TestCubeAndVolume(device);
        TestBuffersAndSurfaces(device);
        TestCpuCopyRects(device);
        TestDxt1QuadrantCopy(device);
        TestCompressedCopyRects(device, D3DFMT_DXT1, 8);
        TestCompressedCopyRects(device, D3DFMT_DXT5, 16);
        TestStateRoundTrip(device);
        TestBindingsAndForgetting(device);
        TestStateBlocks(device);
        TestShaders(device);
        TestCpuClearAndRefusedDraws(device);
        delete device;
    }
    TestDefaultState();
    TestInitialization();
    TestBackendTargets();
    TestRefusalIsLogged();
    TestBridge();
    TestTeardown();
    if(g_failures != 0)
    {
        std::fprintf(stderr, "native device: %d check(s) failed\n", g_failures);
        return 1;
    }
    return 0;
}
