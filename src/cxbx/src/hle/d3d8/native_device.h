// The D3D8 HLE's device object without a host Direct3D runtime.
//
// The HLE keeps its device state and resources through the
// IDirect3DDevice8 interface: about 300 call sites that create resources,
// copy between surfaces, record state, and carry state-block and shader
// handles. This class is that call target now that the host d3d8 runtime is
// gone: the device pointer keeps its type and every call site keeps working.
//
// What it owns:
//  - resource creation over native CPU storage (native_resource.h);
//  - the D3D8-shaped state store (render states, texture-stage states,
//    transforms, viewport, textures, streams, indices, shaders and their
//    constants), seeded with the defaults the HLE's mirror-first readers
//    used to fall back to on the host runtime (see DefaultState());
//  - CPU CopyRects, with render-target sources and destinations served by
//    the backend hooks;
//  - state-block tokens: a recorded block replays the calls made between
//    Begin and End, a captured block restores a whole state.
//
// Bound textures, stream buffers and index buffers are stored as raw
// pointers, never reference-counted: the HLE's release hub only forgets a
// resource when its Release() reports zero, as it did with the host runtime.
// A resource that dies while bound is cleared from the live state and from
// every state block instead of being left dangling.
//
// Rendering never happens here. The HLE routes draws, clears and
// presentation through the backend seam; the device refuses Draw* with a
// diagnostic so a mis-routed draw is visible rather than silently lost.
#ifndef CXBX_HLE_D3D8_NATIVE_DEVICE_H
#define CXBX_HLE_D3D8_NATIVE_DEVICE_H

#include "native_bridge.h"
#include "native_resource.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace cxbx
{
namespace d3d8
{
namespace native
{

constexpr UINT kTextureStageCount = 8;
constexpr UINT kTextureStageStateCount = 32;
constexpr UINT kRenderStateCount = 256;
constexpr UINT kTransformCount = 512; // through D3DTS_WORLDMATRIX(255)
constexpr UINT kStreamCount = 16;
constexpr UINT kVertexShaderConstantCount = 96;
constexpr UINT kPixelShaderConstantCount = 8;
constexpr UINT kClipPlaneCount = 6;
constexpr UINT kLightCount = 256;

// The D3D8 device state the HLE reads back.
struct DeviceState
{
    std::array<DWORD, kRenderStateCount> renderStates{};
    std::array<DWORD, kTextureStageCount * kTextureStageStateCount> textureStageStates{};
    std::array<D3DMATRIX, kTransformCount> transforms{};
    D3DVIEWPORT8 viewport{};
    std::array<::IDirect3DBaseTexture8*, kTextureStageCount> textures{};
    struct Stream
    {
        ::IDirect3DVertexBuffer8* buffer = nullptr;
        UINT stride = 0;
    };
    std::array<Stream, kStreamCount> streams{};
    ::IDirect3DIndexBuffer8* indices = nullptr;
    UINT baseVertexIndex = 0;
    DWORD vertexShader = 0;
    DWORD pixelShader = 0;
    std::array<float, kVertexShaderConstantCount * 4> vertexShaderConstants{};
    std::array<float, kPixelShaderConstantCount * 4> pixelShaderConstants{};
    D3DMATERIAL8 material{};
    std::array<float, kClipPlaneCount * 4> clipPlanes{}; // four floats per plane
    D3DCLIPSTATUS8 clipStatus{ 0, 0xFFFFFFFFu };
    std::array<D3DLIGHT8, kLightCount> lights{};
    std::array<BOOL, kLightCount> lightsEnabled{};
    std::array<bool, kLightCount> lightsSet{}; // SetLight was called for the index
};

// The store's defaults: the values a fresh host d3d8 device reported through
// Get* after the HLE device proxy applied its one adjustment (lighting off,
// the Xbox default). The viewport is sized by Device::Initialize.
const DeviceState& DefaultState();

// What a state-block entry carries. `index` selects the item inside the kind
// (render-state number, stage * 32 + type, transform index, register, light).
enum class StateKind : std::uint8_t
{
    RenderState,
    TextureStageState,
    Transform,
    Viewport,
    Material,
    ClipPlane,
    ClipStatus,
    Light,
    LightEnable,
    Texture,
    Stream,
    Indices,
    VertexShader,
    PixelShader,
    VertexShaderConstant, // count = registers
    PixelShaderConstant,  // count = registers
};

// A state block: an ordered list of entries and the bytes they carry. A
// recorded block (BeginStateBlock..EndStateBlock) replays its entries; a
// captured block (CreateStateBlock, CaptureStateBlock) first resets the live
// state to the defaults, so values that were default at capture time come
// back too. Defined in native_device.cpp.
struct StateBlock;

// Same reason as in native_resource.h: the vendored interface declares its
// methods __declspec(nothrow).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmicrosoft-exception-spec"

class Device final : public ::IDirect3DDevice8
{
  public:
    // The device never destroys itself through Release(): the HLE releases
    // it at shutdown while resources may still reach it, so the count is
    // floored at one and the owner deletes the device.
    explicit Device(const BackendHooks& hooks);
    ~Device();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // Creates the implicit chain: the backbuffer and, unless the format is
    // D3DFMT_UNKNOWN, the depth-stencil surface, and sizes the default
    // viewport. Both surfaces refuse direct locks, as host swapchain
    // surfaces did.
    HRESULT Initialize(UINT backBufferWidth, UINT backBufferHeight,
                       D3DFORMAT backBufferFormat, D3DFORMAT depthStencilFormat,
                       UINT backBufferCount = 1);

    ::IDirect3DDevice8* Interface()
    {
        return this;
    }

    // The one backbuffer object; its address is what "is the backbuffer"
    // compares against.
    Surface* BackBuffer() const
    {
        return m_backBuffer;
    }

    Surface* RenderTarget() const
    {
        return m_renderTarget;
    }

    Surface* DepthStencil() const
    {
        return m_depthStencil;
    }

    // Resource registration (Resource's constructor and destructor call
    // these).
    void RegisterResource(Resource* resource);
    void UnregisterResource(Resource* resource);

    // The Xbox display modes, in place of a host adapter enumeration.
    static const std::vector<D3DDISPLAYMODE>& AdapterModes();

    // Device capabilities reported to the HLE in place of host caps.
    static void FillCaps(D3DCAPS8* caps);

    // IDirect3DDevice8
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
    UINT STDMETHODCALLTYPE GetAvailableTextureMem() override;
    HRESULT STDMETHODCALLTYPE ResourceManagerDiscardBytes(DWORD bytes) override;
    HRESULT STDMETHODCALLTYPE GetDirect3D(::IDirect3D8** d3d8) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS8* caps) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* mode) override;
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* parameters) override;
    HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT xHotSpot, UINT yHotSpot,
                                                  ::IDirect3DSurface8* cursorBitmap) override;
    void STDMETHODCALLTYPE SetCursorPosition(UINT xScreenSpace, UINT yScreenSpace,
                                             DWORD flags) override;
    BOOL STDMETHODCALLTYPE ShowCursor(BOOL show) override;
    HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* presentationParameters,
                                                        ::IDirect3DSwapChain8** swapChain) override;
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* presentationParameters) override;
    HRESULT STDMETHODCALLTYPE Present(const RECT* sourceRect, const RECT* destRect,
                                      HWND hDestWindowOverride,
                                      const RGNDATA* dirtyRegion) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT backBuffer, D3DBACKBUFFER_TYPE type,
                                            ::IDirect3DSurface8** surface) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* rasterStatus) override;
    void STDMETHODCALLTYPE SetGammaRamp(DWORD flags, const D3DGAMMARAMP* ramp) override;
    void STDMETHODCALLTYPE GetGammaRamp(D3DGAMMARAMP* ramp) override;
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage,
                                            D3DFORMAT format, D3DPOOL pool,
                                            ::IDirect3DTexture8** texture) override;
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT width, UINT height, UINT depth,
                                                  UINT levels, DWORD usage, D3DFORMAT format,
                                                  D3DPOOL pool,
                                                  ::IDirect3DVolumeTexture8** volumeTexture) override;
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT edgeLength, UINT levels, DWORD usage,
                                                D3DFORMAT format, D3DPOOL pool,
                                                ::IDirect3DCubeTexture8** cubeTexture) override;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf,
                                                 D3DPOOL pool,
                                                 ::IDirect3DVertexBuffer8** vertexBuffer) override;
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool,
                                                ::IDirect3DIndexBuffer8** indexBuffer) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT width, UINT height, D3DFORMAT format,
                                                 D3DMULTISAMPLE_TYPE multiSample,
                                                 BOOL lockable,
                                                 ::IDirect3DSurface8** surface) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT width, UINT height,
                                                        D3DFORMAT format,
                                                        D3DMULTISAMPLE_TYPE multiSample,
                                                        ::IDirect3DSurface8** surface) override;
    HRESULT STDMETHODCALLTYPE CreateImageSurface(UINT width, UINT height, D3DFORMAT format,
                                                 ::IDirect3DSurface8** surface) override;
    HRESULT STDMETHODCALLTYPE CopyRects(::IDirect3DSurface8* sourceSurface,
                                        const RECT* sourceRects, UINT rectCount,
                                        ::IDirect3DSurface8* destinationSurface,
                                        const POINT* destinationPoints) override;
    HRESULT STDMETHODCALLTYPE UpdateTexture(::IDirect3DBaseTexture8* sourceTexture,
                                            ::IDirect3DBaseTexture8* destinationTexture) override;
    HRESULT STDMETHODCALLTYPE GetFrontBuffer(::IDirect3DSurface8* destSurface) override;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(::IDirect3DSurface8* renderTarget,
                                              ::IDirect3DSurface8* newZStencil) override;
    HRESULT STDMETHODCALLTYPE GetRenderTarget(::IDirect3DSurface8** renderTarget) override;
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(::IDirect3DSurface8** zStencilSurface) override;
    HRESULT STDMETHODCALLTYPE BeginScene() override;
    HRESULT STDMETHODCALLTYPE EndScene() override;
    HRESULT STDMETHODCALLTYPE Clear(DWORD count, const D3DRECT* rects, DWORD flags,
                                    D3DCOLOR color, float z, DWORD stencil) override;
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state,
                                                const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT8* viewport) override;
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT8* viewport) override;
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL8* material) override;
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL8* material) override;
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT8* light) override;
    HRESULT STDMETHODCALLTYPE GetLight(DWORD index, D3DLIGHT8* light) override;
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, BOOL enable) override;
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, BOOL* enable) override;
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, const float* plane) override;
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, float* plane) override;
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, DWORD* value) override;
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
    HRESULT STDMETHODCALLTYPE EndStateBlock(DWORD* token) override;
    HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD token) override;
    HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD token) override;
    HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD token) override;
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD* token) override;
    HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS8* clipStatus) override;
    HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS8* clipStatus) override;
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, ::IDirect3DBaseTexture8** texture) override;
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, ::IDirect3DBaseTexture8* texture) override;
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type,
                                                   DWORD* value) override;
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type,
                                                   DWORD value) override;
    HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* passes) override;
    HRESULT STDMETHODCALLTYPE GetInfo(DWORD infoId, void* infoStruct, DWORD infoStructSize) override;
    HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT paletteNumber,
                                                const PALETTEENTRY* entries) override;
    HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT paletteNumber,
                                                PALETTEENTRY* entries) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT paletteNumber) override;
    HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT* paletteNumber) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE primitiveType, UINT startVertex,
                                            UINT primitiveCount) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE primitiveType,
                                                   UINT minIndex, UINT numVertices,
                                                   UINT startIndex,
                                                   UINT primitiveCount) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE primitiveType,
                                              UINT primitiveCount,
                                              const void* vertexStreamZeroData,
                                              UINT vertexStreamZeroStride) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE primitiveType,
                                                     UINT minVertexIndex,
                                                     UINT numVertexIndices,
                                                     UINT primitiveCount,
                                                     const void* indexData,
                                                     D3DFORMAT indexDataFormat,
                                                     const void* vertexStreamZeroData,
                                                     UINT vertexStreamZeroStride) override;
    HRESULT STDMETHODCALLTYPE ProcessVertices(UINT srcStartIndex, UINT destIndex,
                                              UINT vertexCount,
                                              ::IDirect3DVertexBuffer8* destBuffer,
                                              DWORD flags) override;
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD* declaration,
                                                 const DWORD* function, DWORD* handle,
                                                 DWORD usage) override;
    HRESULT STDMETHODCALLTYPE SetVertexShader(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE GetVertexShader(DWORD* handle) override;
    HRESULT STDMETHODCALLTYPE DeleteVertexShader(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstant(DWORD registerIndex,
                                                      const void* constantData,
                                                      DWORD constantCount) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstant(DWORD registerIndex, void* constantData,
                                                      DWORD constantCount) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderDeclaration(DWORD handle, void* data,
                                                         DWORD* sizeOfData) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderFunction(DWORD handle, void* data,
                                                      DWORD* sizeOfData) override;
    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT streamNumber,
                                              ::IDirect3DVertexBuffer8* streamData,
                                              UINT stride) override;
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT streamNumber,
                                              ::IDirect3DVertexBuffer8** streamData,
                                              UINT* stride) override;
    HRESULT STDMETHODCALLTYPE SetIndices(::IDirect3DIndexBuffer8* indexData,
                                         UINT baseVertexIndex) override;
    HRESULT STDMETHODCALLTYPE GetIndices(::IDirect3DIndexBuffer8** indexData,
                                         UINT* baseVertexIndex) override;
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* function, DWORD* handle) override;
    HRESULT STDMETHODCALLTYPE SetPixelShader(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE GetPixelShader(DWORD* handle) override;
    HRESULT STDMETHODCALLTYPE DeletePixelShader(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstant(DWORD registerIndex,
                                                     const void* constantData,
                                                     DWORD constantCount) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstant(DWORD registerIndex, void* constantData,
                                                     DWORD constantCount) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderFunction(DWORD handle, void* data,
                                                     DWORD* sizeOfData) override;
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT handle, const float* numSegments,
                                            const D3DRECTPATCH_INFO* rectPatchInfo) override;
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT handle, const float* numSegments,
                                           const D3DTRIPATCH_INFO* triPatchInfo) override;
    HRESULT STDMETHODCALLTYPE DeletePatch(UINT handle) override;

  private:
    // State-block bookkeeping and recording (the state lock is held).
    StateBlock* FindStateBlock(DWORD token);
    void Record(StateKind kind, DWORD index, const void* value, DWORD count);
    void CaptureInto(StateBlock& block);
    void ResetToDefaults();
    void Replay(const StateBlock& block);
    void ForgetResource(void* resourceInterface);

    void LogOnce(const char* message);
    DWORD MintToken();
    DWORD MintShaderHandle();

    BackendHooks m_hooks;
    std::atomic<ULONG> m_references{ 1 };
    bool m_inScene = false;
    bool m_cursorVisible = FALSE;

    // Resource lifetime bookkeeping.
    mutable std::mutex m_resourceMutex;
    std::vector<Resource*> m_resources;

    // State store and the tokens that snapshot it.
    std::mutex m_stateMutex;
    DeviceState m_state;
    D3DVIEWPORT8 m_defaultViewport{};
    std::unique_ptr<StateBlock> m_recording;
    DWORD m_nextToken = 1;
    std::vector<std::pair<DWORD, std::unique_ptr<StateBlock>>> m_stateBlocks;

    // Live handles of the shaders this device created. The shader bodies
    // live in the HLE's own registries; a handle is only an identity here.
    std::vector<DWORD> m_vertexShaders;
    std::vector<DWORD> m_pixelShaders;
    DWORD m_nextShaderHandle = 1;

    // The implicit chain. The backbuffer outlives nothing: the HLE holds it
    // for the device's whole life.
    Surface* m_backBuffer = nullptr;
    Surface* m_secondBackBuffer = nullptr;
    Surface* m_renderTarget = nullptr;
    Surface* m_depthStencil = nullptr;
    UINT m_backBufferWidth = 0;
    UINT m_backBufferHeight = 0;
    D3DFORMAT m_backBufferFormat = D3DFMT_UNKNOWN;
};

#pragma clang diagnostic pop

// Creates a device; null when allocation fails.
Device* CreateDevice(const BackendHooks& hooks);

} // namespace native
} // namespace d3d8
} // namespace cxbx

#endif // CXBX_HLE_D3D8_NATIVE_DEVICE_H
