# Vulkan host backend

[Explanation](README.md)

CXBX's Direct3D HLE turns a title's Xbox Direct3D 8 calls into Vulkan. No
Direct3D 8 or 9 runtime takes part: the emulator DLL (`Cxbx.dll`) imports
neither `d3d8.dll` nor `d3d9.dll` (its one remaining legacy graphics import
is DirectDraw 7), and the launcher stages only the emulator runtime beside the
generated guest executable. The launcher's own window is drawn by the NodalKit
toolkit, which does not affect guest rendering; see
[Launcher architecture](launcher.md). Titles that program the NV2A hardware
directly (see [LTCG D3D8](ltcg-d3d8.md)) present through the same backend.

## One device pointer, two owners

The HLE keeps a single `IDirect3DDevice8*`. It used to be a system Direct3D 8
device reached through a translation layer. It is now a device the emulator
owns (`native_device.cpp`, over the resources in `native_resource.cpp`) that
implements the Direct3D 8 interfaces on CPU memory:

- resources hold their bytes in host memory with Direct3D 8 lock semantics
  (rectangle origin, row pitch, levels, cube faces, slices) and the reference
  counts the resource release path relies on;
- state setters record into a state store, which state reads and state-block
  tokens use;
- draws are refused by the device, because the HLE routes every draw
  elsewhere.

Drawing belongs to the backend seam (`host_backend.cpp`). The HLE forwards
state, texture bindings and draws to it, and it owns the GPU side: the
renderer's images and pipelines (`vulkan/vulkan_renderer.cpp`) and the
presenter's window surface and swapchain (`vulkan/vulkan_backend.cpp`). It
keeps a mirror of the state it receives, so state reads, state blocks and
texture restores resolve without touching the device.

The split explains a common shape in the HLE wrappers: one guest call often
does two things, one for each owner. The device-level call keeps the guest's
view consistent, so a later lock, read-back or replay sees what the title
wrote. The `HostBackend*` call makes the same change visible in the rendered
frame.

## Render targets live on the GPU

The backbuffer and render targets are backend images. A surface whose pixels
live there is flagged as a backend target, and the device serves its copies,
clears and locks through the backend, reading pixels back or uploading them on
demand. Every write is also mirrored into the surface's CPU copy, so a lock
that follows still returns the bytes the title wrote. When the backend cannot
serve a copy, the CPU copy is used and one diagnostic names the site.

Textures flow the other way. The HLE resolves a bound texture to its level-0
bytes and hands the identity of the host texture to the backend, which uploads
and caches it. A texture whose level-0 surface is a registered render target
is sampled from the rendered image itself, not from a copy.

## Present

`Present` and `Swap` hand the frame to the presenter. With a valid renderer
the backend's render target is the present source. YUY2 movie overlays are
converted to BGRA on the CPU and composited by the backend at swap.
Presentation is windowed: the fullscreen video setting is accepted and
reported as ignored.

## When there is no usable Vulkan device

Bring-up happens once, on the emulator window, and reports under `VULKAN|`.
Two levels are tracked:

- the presenter is ready: a device and a swapchain exist, so frames can be
  presented;
- the renderer is valid: draws can execute into a render target.

If the presenter does not come up, the emulator says so once and keeps running
the title without rendering or presenting. If only the renderer fails, the
session runs in present-only mode: Direct3D titles present nothing, while raw
NV2A scanout frames are still uploaded and shown. Draws that reach a path
which needs the renderer are skipped with one warning naming the first site.
There is no software fallback renderer.

## Diagnostics

Backend messages are prefixed `VULKAN|`. `CXBX_VULKAN_VALIDATE=1` requests the
Khronos validation layer for one run; `VULKAN| Khronos validation active`
confirms it, and each layer message is printed as `VULKAN| validation`. The
layer must be installed for the emulator's architecture (x86). The renderer is
also built as an x64 host test, run under the same layer by
`python tests/host/run_vulkan_validation.py`.

`CXBX_D3D_PERF_MARKERS=1` asks the driver for `VK_EXT_debug_utils` labels, one
per frame and one per draw, so a RenderDoc or apitrace capture names its
commands. A driver without the entry points reports that labels are disabled.

## Known limits

The backend accepts but does not model the following:

- mip chains: only level 0 is uploaded;
- stencil: depth is a 32-bit attachment without a stencil test, so Xbox D24S8
  stencil effects do not render;
- the per-state exports for fill mode, texture factor, Z bias, stencil
  control, multisampling, normal normalization and vertex blending;
- fixed-function vertex processing: pre-transformed (`XYZRHW`) streams render
  from every draw call and unlit `XYZ` user-pointer draws are transformed on
  the CPU, while other fixed-function vertex-buffer draws, and any draw that
  needs `D3DRS_LIGHTING`, are dropped with a warning;
- volume textures in other layouts than swizzled 32-bit: DXT volumes register as flat textures and 16-bit ones sample white;

See [Launcher architecture](launcher.md) for how the launcher's own window
relates to guest rendering.
