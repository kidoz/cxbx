// The Vulkan render backend seam for the D3D8 HLE.
//
// The contract is intentionally owner-neutral: no Vulkan, Direct3D, or Win32
// types appear here. The HLE routes rendering, clears and presentation
// through this seam; the Vulkan bootstrap module (vulkan/) is the only place
// that may touch Vulkan APIs and the native window handle.

#ifndef CXBX_HLE_D3D8_HOST_BACKEND_H
#define CXBX_HLE_D3D8_HOST_BACKEND_H

#include "present_pacing.h"
#include "texture_stage_state.h"

#include <cstdint>
#include <string.h>

namespace cxbx
{
namespace d3d8
{

// Backend bring-up: creates the persistent Vulkan presenter (instance,
// Vulkan 1.3 device, Win32 surface, swapchain, and per-frame upload staging)
// on the render window and logs the outcome under the "VULKAN|" prefix.
// nativeWindow is a borrowed native window handle, mirroring the
// emulation-window capability contract (consumers do not destroy or retain
// it).
void HostBackendInitialize(const void* nativeWindow);

// True once the Vulkan swapchain owns the window surface. A hard presenter
// failure latches it off.
bool HostBackendPresents();

// Presents one full BGRA frame (top-left origin, pitch in bytes) through
// the Vulkan swapchain. Returns false when the presenter cannot take the
// frame; a hard presenter failure latches off, and HostBackendPresents()
// starts returning false.
bool HostBackendPresentFrame(const void* pixels, unsigned int width,
                             unsigned int height, unsigned int pitch, PresentPacing* pacing = nullptr);

// Presents a caller-supplied frame even while the renderer is valid. Used by
// raw-NV2A titles whose frames come from the guest scanout rather than HLE
// D3D8 draws; without it the swapchain shows the empty render target.
bool HostBackendPresentExternalFrame(const void* pixels, unsigned int width,
                                     unsigned int height, unsigned int pitch);

// True when the backend renders: full-surface clears and draws go into the
// backend's own color target (presented through the swapchain), and
// backbuffer reads are served from that target. When it is false (the
// Vulkan device could not be created) every seam call is a no-op.
unsigned int HostBackendInsertFence();
bool HostBackendFencePending(unsigned int fence);
bool HostBackendWaitFence(unsigned int fence);
bool HostBackendWaitIdle();
bool HostBackendBusy();
bool HostBackendRenders();

// Composite a converted BGRA movie frame over the main backbuffer, scaled to
// its full extent. Preserves the guest draw target, viewport and render state.
bool HostBackendComposeOverlay(const void* pixels, unsigned int width,
                               unsigned int height, unsigned int pitch);

// Reports the emulated device's backbuffer dimensions once the host device
// exists; sizes (or lazily creates) the render target.
void HostBackendSetTargetSize(unsigned int width, unsigned int height);

// PC D3DCLEAR flag subset (bit 0 = target, bit 1 = z, bit 2 = stencil) with
// an X_D3DCOLOR clear value and the Clear call's z/stencil values. A
// non-zero rectCount clears only those rectangles (x1, y1, x2, y2 per
// rectangle in target pixels) instead of the whole target.
void HostBackendClear(unsigned int flags, unsigned int color, float z,
                      unsigned int stencil, const int* rects,
                      unsigned int rectCount);

// Raw PGRAPH uses the software rasterizer's zero-initialized fog register.
// Omitting the attribute instead would request the HLE no-fog factor of one.
struct RawRasterVertex
{
    float X, Y, Z, Rhw;
    std::uint32_t Color;
    float Tex[4][4];
    float Fog = 0.0f;
    std::uint32_t Secondary;
};

// Draws CPU vertices: position float4 (x, y, z, rhw) at offset 0, optional
// D3DCOLOR diffuse at diffuseOffset (0xFFFFFFFF = none), optional float2
// texcoord at texCoordOffset (0xFFFFFFFF = none), and an optional per-vertex
// o[FOG] float at fogOffset. Optional secondary D3DCOLOR and sprite diameter
// (float pixels) use the same absent offset, 0xFFFFFFFF.
// primitiveType uses the host D3DPRIMITIVETYPE enumeration and
// primitiveCount follows DrawPrimitiveUP semantics. Unsupported layouts are
// dropped with a one-time warning.
// Optional draw clip in target pixels, with exclusive right and bottom edges.
void HostBackendDrawUP(unsigned int primitiveType, unsigned int primitiveCount,
                       const void* data, unsigned int stride,
                       unsigned int diffuseOffset,
                       unsigned int texCoordOffset,
                       unsigned int texCoordSets,
                       unsigned int fogOffset,
                       unsigned int specularOffset = 0xFFFFFFFFu, unsigned int spriteSizeOffset = 0xFFFFFFFFu,
                       const int* clip = nullptr);

// Draws indexed CPU vertices: same vertex layout rules as
// HostBackendDrawUP with vertexCount vertices in the block, indexCount
// uint16 indices relative to the block start, and vertexOffset (the
// SetIndices base vertex) added to every index. primitiveCount follows
// DrawIndexedPrimitive semantics. Unsupported layouts are dropped with a
// one-time warning.
void HostBackendDrawIndexed(unsigned int primitiveType,
                            unsigned int primitiveCount,
                            const void* vertexData, unsigned int vertexCount,
                            unsigned int stride, unsigned int diffuseOffset,
                            unsigned int texCoordOffset,
                            const void* indexData, unsigned int indexCount,
                            int vertexOffset, unsigned int texCoordSets,
                            unsigned int fogOffset,
                            unsigned int specularOffset = 0xFFFFFFFFu, const int* clip = nullptr);

// Render target dimensions; false when the render path is not active.
bool HostBackendTargetSize(unsigned int* width, unsigned int* height);

// Binds (or unbinds, hostTexture == nullptr) the stage texture for the
// render path. The caller resolves the device texture to pixels
// (LockRect) and passes the level-0 bytes with hostFormat = the host
// D3DFORMAT value; the renderer uploads, caches by hostTexture identity,
// and maps the format. A P8 source also supplies its 256 ARGB entries
// and optionally width + height offsets for swizzled storage. The index
// at (x,y) is at offsets[x] + offsets[width + y] or y * pitch + x.
void HostBackendSetTexture(unsigned int stage, void* hostTexture,
                           const void* pixels, unsigned int pitch,
                           unsigned int width, unsigned int height,
                           unsigned int hostFormat,
                           const unsigned long* palette = nullptr,
                           const unsigned long* offsets = nullptr,
                           bool linearLayout = false, unsigned int paletteKey = 0,
                           std::span<const TextureMip> mips = {});

// d3d8 texture-stage state, one component at a time (types documented in
// the renderer contract; mirrors the HLE deferred texture-state loop).
void HostBackendApplyTextureStates(std::span<const TextureStageUpdate> updates);
void HostBackendSetTextureOp(unsigned int stage, unsigned int type,
                             unsigned int value);
void HostBackendSetSamplerState(unsigned int stage, unsigned int type,
                                unsigned int value);

// Activates (def60 = raw X_D3DPIXELSHADERDEF) or deactivates (nullptr) the
// register-combiner interpreter. A nullptr also results from an unresolvable
// handle, falling those draws back to the fixed cascade.
void HostBackendSetPixelShader(const std::uint32_t* def60);

// Updates combiner constant register (0..7).
void HostBackendSetPixelShaderConstant(unsigned int registerIndex,
                                       const float* value);

// Updates a BUMPENVMAP(_LUM) stage's (1..3) bump-environment state consumed
// by the register-combiner interpreter's bump-perturbed sampling: type 0..3
// = BUMPENVMAT00/01/10/11, 4 = BUMPENVLSCALE, 5 = BUMPENVLOFFSET; value is
// the float bit pattern (the SetTextureState_BumpEnv wrapper translates the
// Xbox stage-state enum to these).
void HostBackendSetBumpEnvState(unsigned int stage, unsigned int type,
                                unsigned int value);

// Updates the pixel-fog state re-asserted from the deferred render-state
// array on every draw: enable = D3DRS_FOGENABLE, mode = the raw Xbox
// D3DFOGMODE (NONE=0, EXP=1, EXP2=2, LINEAR=3), and the FOGSTART/FOGEND/
// FOGDENSITY float bit patterns. Consumed by the interpreter's
// post-combiner fog blend together with HostBackendSetFogColor.
void HostBackendSetFogState(unsigned int enable, unsigned int mode,
                            unsigned int startBits, unsigned int endBits,
                            unsigned int densityBits);

// Updates D3DRS_FOGCOLOR (rgb; the alpha byte is not part of the blend).
void HostBackendSetFogColor(unsigned int color);

// Forward the live viewport for pretransformed draws (surface pixels).
void HostBackendSetViewport(float x, float y, float width, float height);

// d3d8 depth-test state, one component at a time (type: 0 = ZEnable,
// 1 = ZWriteEnable, 2 = ZFUNC with the host D3DCMPFUNC value; type 3 is the
// backend depth-clamp enable for raw NV2A far-plane saturation).
void HostBackendSetDepthState(unsigned int type, unsigned int value);

// Host D3D8 render-state numbers and values (blend, alpha test, color mask,
// culling), after Xbox-to-host enumeration conversion.
void HostBackendSetRasterState(unsigned int state, unsigned int value);

// D3DCULL_NONE, CW, CCW and a backend-only value for both faces.
constexpr unsigned int HostCullMode(bool enabled, unsigned int face, unsigned int front)
{
    if(!enabled)
        return 1;
    if(face == 0x0408u)
        return 4;
    const bool clockwise = front == 0x0900u;
    return (clockwise == (face == 0x0404u)) ? 2 : 3;
}

// Both HLE calls and raw Kelvin draws use the D3D8 stencil operation order.
constexpr unsigned int HostStencilOp(unsigned int value)
{
    switch(value)
    {
        case 0x0000: return 2; // ZERO
        case 0x1E01: return 3; // REPLACE
        case 0x1E02: return 4; // INCRSAT
        case 0x1E03: return 5; // DECRSAT
        case 0x150A: return 6; // INVERT
        case 0x8507: return 7; // INCR
        case 0x8508: return 8; // DECR
        default: return 1;     // KEEP
    }
}

// A backend-side mirror of the pure device state the HLE reads back. The
// Set* forwards, the dedicated record entry points below, and the
// state-block replay populate it; the Get accessors report the mirrored
// value and false when the state was never recorded (the caller then falls
// back to the native device's state store). Keys are the D3D8 render-state
// enumeration and the transform-state indices the callers already use.
void HostBackendRecordRenderState(unsigned int state, unsigned int value);
bool HostBackendGetRenderState(unsigned int state, unsigned long* value);
void HostBackendRecordTransform(unsigned int state, const float* matrix);
bool HostBackendGetTransform(unsigned int state, float* matrix);
void HostBackendRecordViewport(const float* viewport);
bool HostBackendGetViewport(float* viewport);
// Texture-stage state keyed by the stage (0..3) and the host D3DTEXTURESTAGE-
// STATETYPE enum the applies and readers share. Populated by the deferred
// apply loop and the immediate TexCoordIndex variant.
void HostBackendRecordTextureStageState(unsigned int stage, unsigned int type,
                                        unsigned int value);
bool HostBackendGetTextureStageState(unsigned int stage, unsigned int type,
                                     unsigned long* value);

// P6 state blocks: backend-side mirrors of the device's state-block tokens.
// Begin/end record the backend-relevant state forwards made between them
// (d3d8 recording semantics; the forwards still apply live), capture stores
// the live backend state, apply replays a recorded block or restores a
// snapshot, delete drops the token. Recorded texture ops rebind the cached
// upload at apply time; no pixel copies are taken. All are no-ops when the
// render path is inactive.
void HostBackendStateBlockBegin();
void HostBackendStateBlockEnd(unsigned int token);
void HostBackendStateBlockCapture(unsigned int token);
void HostBackendStateBlockApply(unsigned int token);
void HostBackendStateBlockDelete(unsigned int token);

// P5 render targets: switches the draw target (key == nullptr binds the main
// backbuffer target; otherwise the key identifies or lazily creates a
// render-to-texture target of the given size), and binds a registered
// render target as a stage texture (render-to-texture sampling; false when
// the key has no target).
bool HostBackendSetRenderTarget(void* key, unsigned int width,
                                unsigned int height, void* depthKey,
                                void* textureKey, bool secondBackBuffer = false);
// Snapshot the current main color image for linear texture sampling.
bool HostBackendSetBackbufferTexture(unsigned int stage, bool opaque);
bool HostBackendSetStageRenderTargetTexture(unsigned int stage, void* key);

// Bind the target registered under the guest depth key for shadow comparison.
bool HostBackendSetDepthStageTexture(unsigned int stage, void* depthKey,
                                    ShadowSampling sampling);
void HostBackendSetShadowFunc(unsigned int func);

// P6 resource lifetime: the host texture/surface was released, so its
// pointer can be recycled by a new resource at any time. The backend drops
// cached uploads and registry entries keyed by that pointer. No-ops when
// the render path is inactive; unknown keys are ignored.
void HostBackendReleaseTexture(void* hostTexture);
void HostBackendReleaseRenderTarget(void* key);

// Copies the render target into dst (row pitch in bytes) for backbuffer
// reads. Returns false when the render path is not active.
bool HostBackendReadFrame(void* dst, unsigned int pitch);

// Dimensions of the target HostBackendReadFrame reads (a bound render
// target, else the main target); false when the render path is not active.
bool HostBackendCurrentTargetSize(unsigned int* width, unsigned int* height);

// Copies the main (present-source) target into dst regardless of the bound
// render target, for backbuffer ground-truth dumps. Returns false when the
// render path is not active.
bool HostBackendReadMainTarget(void* dst, unsigned int pitch);

// Reads a keyed registry target's pixels (BGRA8 rows) into dst. Returns
// false when the key has no registered target or the extent exceeds it.
bool HostBackendReadTargetPixels(void* key, void* dst, unsigned int pitch,
                                 unsigned int width, unsigned int height);

// Uploads BGRA8 rows into a keyed registry target (the main target for a
// null key). Returns false when the render path is not active, the key has
// no registered target, or the extent exceeds it.
bool HostBackendWriteTargetPixels(void* key, const void* source, unsigned int pitch,
                                  unsigned int width, unsigned int height);

// Binds a cube map on the stage (six square faces, face-major, D3D8 face
// order). False when the render path is inactive or the bind was refused.
bool HostBackendSetCubeTexture(unsigned int stage, void* key,
                               const void* pixels, unsigned int pitch,
                               unsigned int size, unsigned int hostFormat);

// Binds a volume texture on the stage (slices slice-major at rowPitch).
// False when the render path is inactive or the bind was refused.
bool HostBackendSetVolumeTexture(unsigned int stage, void* key,
                                 const void* pixels, unsigned int rowPitch,
                                 unsigned int width, unsigned int height,
                                 unsigned int depth, unsigned int hostFormat);

// Releases everything the backend owns (the Vulkan presenter's device,
// swapchain, and instance).
void HostBackendShutdown();

} // namespace d3d8
} // namespace cxbx

#endif // CXBX_HLE_D3D8_HOST_BACKEND_H
