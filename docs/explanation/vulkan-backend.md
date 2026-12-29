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

Guest code can write directly into a locked mip level using aligned SIMD
stores. The native device gives each level a 16-byte aligned base address.
Rectangle locks still add the exact byte offset to that base, and the row
pitch follows the texture format.

For 2D textures, the renderer uploads the mip levels supplied by the game.
Each level has its own pitch and dimensions. The texture cache compares
the texels or compressed blocks at every level and ignores row padding.
A change to a smaller level alone therefore refreshes the image. Cube maps,
volume textures and render targets still use the base level for sampling.

Each stage selects its own minification, magnification and mip filters,
LOD bias and level limits. When mip filtering is disabled, nearest mip
selection with an upper LOD of 0.25 keeps sampling on level zero while
allowing Vulkan to choose the minification filter for shrinking textures.

Some games rebuild a temporary linear texture header on each frame and
clear its host pointer. When both the registration base and data offset are
zero, the HLE can reuse the existing texture for that same guest header and
layout. This keeps repeated binds from allocating new full-screen images.
Changing the format, pitch or dimensions requires a fresh registration.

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
samples the rendered image directly. For fixed-function draws with a single
coordinate set, the renderer treats coordinates above one as texel units
when both axes clamp. The shader divides by the target dimensions. This
heuristic can misread normalized coordinates that extend past the edge.
The `d3d_render_to_texture` probe checks normalized sampling, wrapping and
clamped texel coordinates.

The D3D8 path registers linear Xbox A4R4G4B4 textures (0x1D) and maps the
packed channels in the Vulkan image view. It keeps X1R5G5B5 in its
16-bit layout and forces the unused high bit to sample as opaque. A
linear D16 surface uses depth-stencil creation and retains guest backing.
The ordinary image lock path cannot initialize a depth attachment.

The raw NV2A sampler separates linear and swizzled alpha formats from
opaque X1R5G5B5. It forces opaque alpha on swizzled X8R8G8B8. Raw
programmable points using texture stage 3 alone (program 0x8000) pass
their shader diameter to the sprite rasterizer. Live draws and GPU replay
use the same size conversion, with one pixel for an unwritten output.

For a resident 2D texture, the renderer can hold one changed level in
owned memory until the next draw. This applies to tightly packed,
uncompressed pixels up to 256 KiB. For linear P8 textures with up to
65,536 texels the renderer compares indices and the entire stage palette.
It snapshots both on a pending update and expands them directly into
staging memory only when the upload is needed. Rebinding the original
bytes before drawing avoids both transfers. A different
pending update forces the previous one into staging. Releasing the
texture discards its pending update.

For swizzled P8 textures submitted by the NV2A path, the cache keys
each image by both the index plane and the guest palette register.
Two draws can then share indices and alternate palettes without
re-expanding the image on each bind. The variants share the existing
bounded pool. Each hit still compares indices, palette contents and
swizzle offsets. State blocks restore the specific variant, and releasing
the texture removes all its variants.

Ordinary 2D uploads use a staging buffer of at least 16 MiB. When the
buffer fills, the renderer submits the batch and waits for completion
before reusing its memory. It tries once to grow to 32 MiB and retains
the previous mapping if the larger allocation fails.

Registered 2D A8 textures keep one byte per texel for guest locks. On upload
the renderer expands that byte to alpha and supplies white for RGB. The
`d3d_registered_texture` probe checks half opacity and full transparency
against a known background.

The renderer pairs each color target with a depth and stencil image. It uses
32-bit floating-point depth and 8-bit stencil when supported, with a 24-bit
depth and 8-bit stencil fallback. Shadow samplers use a separate depth-only
view. Clearing depth preserves stencil unless the guest requests both.

For projected shadow maps the fragment shader divides the reference by Q
and clamps it to the guest depth range. It scales the normalized Vulkan
sample to that same range, 0 to 65,535 for D16 or 0 to 16,777,215 for D24.
Linear depth targets supply S and T in texels, so the shader divides the
projected coordinates by the texture dimensions. Each texture stage keeps
its own depth range and coordinate mode across state block restores.

Projected shadows illustrate why stencil matters. A game can mark the first
triangle covering a pixel and reject later triangles with the same reference.
Without that test, overlapping triangles repeatedly darken the floor.
Raw NV2A draws forward the stencil operations, comparison, reference and
masks even when the color write mask is zero. The next draw can turn off
the test without clearing the stored stencil values.

## Common register combiners

The Vulkan pipeline key includes a [specialization constant](https://docs.vulkan.org/samples/latest/samples/performance/specialization_constants/README.html)
for the fragment program. The driver can remove the register interpreter
when a draw uses a recognized program. One variant handles primary color,
texture copies and modulation with an optional secondary color sum.
Two others multiply the texture by diffuse and secondary colors, optionally
add a second texture, then blend with fog. The first stage clamps its signed
result before the second adds detail.

Another variant doubles the product of a texture and diffuse lighting.
It can also use stage 2 for detail and the secondary color's alpha to
weight stage 3. It handles both constant alpha and texture alpha scaled
by vertex alpha and a constant. The `cpu_fallback` test compares all six
instruction sequences with the interpreter by toggling the clamp flag
on an unused final sum.

The renderer checks both RGB and alpha instructions, destinations and final
combiner inputs. A sampled cube, volume, depth comparison or bump operation
falls back to the interpreter. Texture coordinates, fog parameters, alpha
tests and constant colors remain draw state, so changing them does not
require new pipelines. The `combiner_logic` test adds an empty stage to
exercise the interpreter against the same expected RGBA values.

## Raw fixed-function geometry

The final combiner can read fog alpha even when distance fog is off.
For fixed-function draws, a factor of one preserves the fragment color in
the usual blend with fog RGB. Linear radial fog uses the length of the
position transformed by model-view matrix 0. Planar fog still approximates
distance with the homogeneous W coordinate.

For three-float normals and directional lights, the vertex path applies the
inverse model-view transform and optional normalization. When the material
takes both ambient and diffuse color from the vertex, the path accumulates
those light contributions and preserves vertex alpha. Local and spot lights,
specular highlights and other material sources remain outside this path.

For indexed fixed-function draws with at least twelve indices, the CPU
checks the mapped span of each supported vertex array once for the draw.
The span covers the lowest through highest referenced index. Unsupported
formats, fragmented spans and inline vertices retain component reads.
The renderer borrows the memory only until vertex processing finishes.

Raw draws use the guest's cull enable, selected face and front winding.
This lets separate stencil passes reject opposite faces of a shadow
volume. GPU captures retain the resulting cull mode in the raster state.

## Fixed-function texture stages

Retail XDK 5233 and 5849 games can write texture and fog settings directly
to memory. The emulator finds those arrays from two independent state
setters and checks their spacing before using them. Immediate-mode draws
also apply pending stage changes before submission.

Each active stage reads the previous result, calculates RGB and alpha
independently, then clamps the combined result. Multiply-add and linear
interpolation use the third argument. A stage can select the texture factor,
diffuse or specular color, a texture sample, or the previous result.
The `d3d_registered_texture` probe checks these calculations with known
pixels. `d3d_texture` checks a change between immediate draws.

The fixed-function combiner accepts specular color as a stage input and
supports DOT3. When specular lighting is enabled, it adds the highlight
after texturing and before fog. Exponential fog factors stay in the
range from zero to one.

Pixel-shader texture modes, including bump environment sampling, apply to
combiner draws only. The combiner configuration slot outlives a cleared
pixel shader, so a fixed-function draw that followed a bump shader used to
scale a stage's texel by the leftover luminance terms. Such draws now
sample every stage plain; the `host-vulkan-bump` GPU test covers the
transition.

Set `CXBX_VK_DRAW_TRACE=1` to inspect the first eight draws in each command
batch, including indexed draws. `VKDRAW|` records the index count, base
vertex, render target and color and alpha operations for stages 0 and 1.
For the first draw and draws of up to 32 vertices, `VKVTX|` shows up to
three vertices using the active layout. Compare `st0` with the sampled
image dimensions to distinguish texel coordinates from normalized ones.

The CPU vertex shader path reads only streams consumed by the declaration.
For consecutive vertices it starts at the requested first vertex and ends
at the last declared attribute or skip. A registered range of at most
64 KiB is copied with an access check for each draw. This avoids walking
the rest of the guest allocation and keeps later guest edits visible.
Indexed draws use the span between the smallest and largest indices.
Larger ranges retain direct access after validation. Grouped shader execution
packs only the input registers selected by the program, plus register zero
for the initial position. Editing a program in place refreshes the selection.
The `d3d_vsh_translated` probe checks the first vertex offset and two
different colors drawn from the same registered addresses.

## Present

`Present` and `Swap` hand the frame to the presenter. With a valid renderer
the backend's render target is the present source. YUY2 movie overlays are
converted to BGRA on the CPU and composited by the backend at swap.
The renderer can submit the last draw batch and the transfer to the
swapchain together. The presenter fits the image to the physical client
area, preserves the aspect ratio and clears unused borders to black.
Resizing the window leaves the guest render target and readback dimensions
unchanged. Presentation is windowed. The fullscreen setting is ignored.

For a paced `Swap`, the renderer submits the final batch before waiting
for the 60 Hz deadline. A semaphore for the acquired image lets the
presenter queue display while the GPU finishes the copy. The guest can
continue until the next renderer call that takes the batch lock or the
next swapchain acquisition. That call waits for the outstanding fence
before reusing the command buffer, descriptors, staging memory or acquire
semaphore. The renderer keeps at most one submitted batch outstanding.
Intermediate batches, readbacks, draw tracing and frame profiling still
wait immediately. The profiler measures completed submissions, so its
wait time includes synchronization that ordinary play can overlap.

The renderer reuses a descriptor set for consecutive draws with the same
image views, layouts, samplers and uniform buffer range. Each draw binds
its own dynamic offset. Changes consume a fresh slot in the batch. After
the fence signals, allocated slots can be rewritten for the next batch.
The first use always rewrites a slot, even if a destroyed image view's
numeric handle has been recycled.

The presenter defaults to FIFO. Set `CXBX_VK_MAILBOX=1` to request mailbox
on surfaces that advertise it. The presenter requests three images for
mailbox, subject to the surface limits, and uses FIFO if the mode query
fails or mailbox is unavailable. The device-ready log records the requested
and effective modes on each swapchain creation. Mailbox allows a new frame
to replace a pending frame before display. It can reduce time spent waiting
for a swapchain image and increase host work between refreshes. The renderer
still waits for its completion fence before reusing resources.

The swapchain acquire semaphore blocks the transfer stage that first uses
the acquired image. A completed color readback stays in mapped staging
memory. A second request for the same image and extent can copy those
bytes with a different destination pitch. Opening a batch, writing the
target or releasing its image invalidates the copy. Draw tracing bypasses
reuse because the depth trace shares this buffer.

Native NV2A rendering normally copies a dirty color target back to guest
memory when switching surfaces or flipping. When an anti-aliasing resolve
will replace the whole scanout buffer, the runtime can skip copying the
old destination. It still flushes the source and preserves the normal copy
for overlapping ranges, partial overwrites and unresolved addresses.

Raw NV2A draws set the Vulkan scissor from the guest surface clip on
every draw. The viewport continues to describe the backing image. The
scissor uses exclusive right and bottom edges and does not carry over to
the next draw. Separate window clip regions remain outside this path.

For indexed triangle strips, the runtime transforms unique vertices and
keeps every index in its original order, including degenerate connectors.
Eligible fixed-function strips can write their transformed vertices directly
to the upload array. Linear textures still use the coordinate conversion path.
Consecutive untextured inline XYZ strips can also share a draw. Repeated
endpoints isolate the strips, and an extra vertex preserves winding after
an odd length. A different method, subchannel or push run ends the batch.
Per-draw diagnostics and capture keep the original boundaries.
Set `CXBX_NV2A_NO_STRIP_BATCH=1` to isolate the effect of inline batching.

For AA1, the main GPU image holds logical 640 by 480 color pixels.
Each guest source row has a 5,120-byte pitch, with 2,560 bytes of color.
After successful readback and resolve, the first matching fullscreen
display triangle can reuse that image. The runtime checks the source
and destination, raster and combiner state, vertex positions and texture
coordinates. It compares all logical color rows with the scanout before
omitting the duplicate draw. A pixel difference, a different pass or
active GPU capture keeps the normal draw path.

Raw scanout rotates through two upload slots. Each owns a mapped staging
buffer, command buffer, acquire semaphore and completion fence. A third
upload waits for the first slot before overwriting it. Profiling waits
after each upload to collect timestamps. The render path still retires
its previous batch before reusing its shared target and draw resources.
Both paths use a separate presentation semaphore per swapchain image,
reused only after
reacquiring the image. Swapchain teardown still waits for the device.
See [Vulkan semaphore reuse](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html).

The [frame profiler](../reference/title-run.md#frame-performance) records
host waits and submission counts. It uses GPU timestamps when the selected
queue supports them. These measurements are opt-in.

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

For a device loss or missing geometry, start with `CXBX_VK_DIAGNOSTICS=1`.
The [NVIDIA Vulkan support and debugging guide](vulkan-nvidia.md) explains
how to match GPU checkpoints to a single draw with `CXBX_VK_TRACE_DRAW`.

Backend messages are prefixed `VULKAN|`. `CXBX_VULKAN_VALIDATE=1` requests the
Khronos validation layer for one run; `VULKAN| Khronos validation active`
confirms it, and each layer message is printed as `VULKAN| validation`. The
layer must be installed for the emulator's architecture (x86). To test the
renderer against an x64 layer, run the following command in PowerShell.
The runner uses Meson and Clang to build the renderer and its pinned volk
subproject in a separate native build directory.

```powershell
python tests/host/run_vulkan_validation.py --layer-directory "$env:VULKAN_SDK/Bin"
```

For native i686 validation, set `$renderer` to the built
`host_vulkan_renderer_test.exe` and `$layer` to the folder containing the
32-bit Khronos manifest and DLL. This selects the layer for the child
processes without changing system registration.

```powershell
python tests/host/run_vulkan_validation.py --layer-directory $layer --executable $renderer
```

Each scenario requires the active-layer log message and a successful exit.
Run the [render benchmark](../how-to/compare-title-runs.md#measure-rasterization-and-texture-uploads)
separately for timing comparisons.

`CXBX_D3D_PERF_MARKERS=1` requests `VK_EXT_debug_utils` labels for command
batches and draws independently of validation. The startup log reports
whether the required label and object naming commands are available.

## Known limits

The backend accepts but does not model the following:

- the fixed-function temporary result register and bump-map operations
- the per-state exports for fill mode, Z bias, multisampling,
  normal normalization and vertex blending;
- fixed-function vertex processing: pre-transformed (`XYZRHW`) streams render
  from every draw call and unlit `XYZ` user-pointer draws are transformed on
  the CPU, while other fixed-function vertex-buffer draws, and any draw that
  needs `D3DRS_LIGHTING`, are dropped with a warning;
- volume textures in other layouts than swizzled 32-bit: DXT volumes register as flat textures and 16-bit ones sample white;

See [Launcher architecture](launcher.md) for how the launcher's own window
relates to guest rendering.
