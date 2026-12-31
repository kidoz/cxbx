// HLE-facing entry points of the native device that need no Direct3D8
// types.
//
// The d3d8 HLE includes the Direct3D8 headers inside its XTL namespace, so
// its translation unit cannot include native_device.h: the device there
// implements the global interfaces. These entry points take the device as an
// opaque pointer and pass interfaces and formats as plain values; native_device.cpp
// implements them.
#ifndef CXBX_HLE_D3D8_NATIVE_BRIDGE_H
#define CXBX_HLE_D3D8_NATIVE_BRIDGE_H

#include <cstddef>

namespace cxbx
{
namespace d3d8
{
namespace native
{

class Device; // native_device.h

// Backend services the device needs for content that lives on the GPU.
// Every member may be null; the device then behaves as pure CPU storage.
struct BackendHooks
{
    // Copies a keyed render target's rows (BGRA8 texels, `pitch` bytes
    // apart) into dst. False when the key has no target.
    bool (*readTarget)(void* targetKey, void* dst, unsigned int pitch,
                       unsigned int width, unsigned int height);
    // Uploads rows into a keyed render target. False when the key has no
    // target.
    bool (*writeTarget)(void* targetKey, const void* source, unsigned int pitch,
                        unsigned int width, unsigned int height);
    // Clears the backend's current target (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER
    // | D3DCLEAR_STENCIL): the whole target, or only the rectangles
    // (x1, y1, x2, y2 each, target pixels) when rectCount is not zero.
    void (*clear)(unsigned int flags, unsigned int color, float z, unsigned int stencil,
                  const int* rects, unsigned int rectCount);
    // One-time diagnostics for refused operations.
    void (*log)(const char* message);
};

// D3DDISPLAYMODE, and the D3DCAPS8 fields the HLE reads, field by field.
// Formats, device types and capability flags use the Direct3D8 enumerations.
struct DisplayMode
{
    unsigned int width;
    unsigned int height;
    unsigned int refreshRate;
    unsigned int format;
};

struct DeviceCaps
{
    unsigned int deviceType;
    unsigned int presentationIntervals;
    unsigned int devCaps;
    float maxPointSize;
};

// Creates the device and its implicit chain: the backbuffer of the given
// size and format and, unless the depth format is D3DFMT_UNKNOWN (zero), the
// depth-stencil surface. Returns null when that fails, with *result holding
// the HRESULT to report; otherwise *result is D3D_OK.
Device* CreateInitializedDevice(const BackendHooks& hooks, unsigned int backBufferWidth,
                                unsigned int backBufferHeight,
                                unsigned int backBufferFormat,
                                unsigned int depthStencilFormat, long* result,
                                unsigned int backBufferCount = 1);

// Destroys a device CreateInitializedDevice returned. Resources that outlive
// it are detached, not freed.
void DestroyDevice(Device* device);

// The device's IDirect3DDevice8 interface.
void* DeviceInterface(Device* device);

// Registered vertex data stays in guest memory. The interface supplies
// identity, lifetime and description only. The HLE serves guest locks.
void* CreateRegisteredVertexBuffer(Device* device, unsigned int length);

// Makes a native surface the backend's render target addressed by
// `targetKey`, so the device serves the surface's copies and clears through
// the backend (Surface::SetBackendTarget). Other pointers are ignored.
void SetSurfaceBackendTarget(void* surfaceInterface, void* targetKey);

// The Xbox display modes, 640x480 first: the current adapter mode a title
// is reported, followed by the modes EnumAdapterModes lists.
const DisplayMode* AdapterModes(std::size_t* count);

// Device capabilities reported in place of host caps.
DeviceCaps ReportedCaps();

} // namespace native
} // namespace d3d8
} // namespace cxbx

#endif
