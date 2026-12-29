# Launcher architecture

[Explanation](README.md)

The Windows x86 launcher uses NodalKit 0.9.0, pinned by the
[Meson wrap](../../subprojects/nodalkit.wrap). The wrap patch excludes
upstream examples, tools, and tests from the production dependency build.
NodalKit is MIT licensed; CXBX remains GPL-2.0-or-later.

The GUI and batch entry paths share the same launcher session. The session
owns the open document and handles conversion. Its Windows guest process
object stages the runtime DLL, creates the child suspended in a Windows job,
and reserves Xbox RAM and MMIO address ranges before resuming the child.

Each child inherits a handle to its own configuration snapshot. Changes to
launcher preferences apply on the next launch. Temporary executables and
DLLs use separate directories, while title data keeps its existing location.
When the launcher exits, Windows closes its job handle and stops the guest.
Guest code runs with the user's permissions, so use only trusted titles.
See the [trust model](trust-model.md) for what the launcher can control.

The launcher and runtime resolve the same [title profile](../../include/cxbx/include/core/title_profiles.h).
The launcher uses it to install RAM views before resuming the child.
The runtime applies the corresponding GPU, memory and display defaults.
The kernel owns display interrupt delivery and memory reservation. The raw
NV2A presentation component owns render-target selection, readback and flip
pacing. The launcher window has its own renderer.

## Disc images

The launcher and runtime share the XDVDFS reader with the standalone XISO
tool. The launcher validates the directory tree and file extents, locks the
image for reading, and stages the boot XBE in a document-owned directory.
The original image path travels in the per-launch configuration snapshot.

The guest maps `D:\` to that directory. A file open populates the requested
file from the image before the kernel opens its native Windows handle. Directory
listings and attribute queries use sparse placeholders for file sizes where
the filesystem supports them. Native handles preserve the existing seek and
asynchronous I/O behavior. Closing the document releases the image and removes
the temporary directory after the guest stops.

## Interface structure

The launcher keeps the library on screen when a title opens. The banner above
it changes from file actions to the title's artwork, metadata, flags and Play
button. The toolbar, banner and library scroll together so the menu, notices,
log drawer and status bar remain accessible in small windows.

The library uses the session's two recent-file lists. The UI copies the paths
and their command IDs when the history changes. Searching and sorting work on
that copy, so the UI can filter results while a worker owns the session. A
tile keeps its original command ID regardless of its position in the results.
The grid reflows on resize.

A separate worker reads the certificate and artwork from copied paths. It
scans only the root directory of an ISO and reads the required byte ranges
without mounting the disc. History changes discard stale results. The cache
uses 256 slots and verifies the full path, size and modification time of the
source and any external thumbnail. This keeps installations distinct even
when their title IDs and version fields match.

The reader checks the full nine-character XBE section names `$$XTIMAGE`
and `$$XSIMAGE` for title and save icons. It decodes square XPR0 DXT1 and
swizzled A8R8G8B8 images up to 256 pixels per side. Optional thumbnails are
limited to 4 MiB encoded, 1024 pixels per side and 524288 pixels in total.
An unsupported image leaves the game available to open.

Every command is one action in a single group. The menu, the buttons, and the
shortcuts bind to that action, so a command's enabled and checked state is set
in one place. The log is a drawer rather than a permanent pane: it opens on an
error and when output goes to a file, and otherwise leaves the page the whole
window. Recoverable failures are reported inline, because they can be read in
context and dismissed; only decisions stay modal.

The light and dark themes use the [CXBX cube](../branding/cxbx-icon.svg)
palette. Navy and lime mark the primary action. Library tiles use mint for
XBE files, blue for ISOs and lime for EXEs. Each tile also names the format.
High contrast keeps the toolkit's system palette. Notice fills use the
current window background as their base.

## Rendering ownership

NodalKit owns only the launcher window. Its C++23 target does not receive the
legacy DirectX SDK include paths. The emulator and launcher service remain
C++20, and the runtime DLL has no NodalKit dependency. The launcher uses D3D11
by default; `NK_RENDERER_BACKEND=software` selects the toolkit's software path,
and `NK_RENDERER_BACKEND=d3d12` selects its experimental Direct3D 12 backend.
NodalKit's optional Vulkan renderer is disabled for the launcher, so the
launcher does not import `vulkan-1.dll` at startup.
None of these choices changes guest rendering or resolves guest driver crashes.
Video settings enumerate adapters and display modes through Win32
(`EnumDisplayDevicesW` and `EnumDisplaySettingsW`); the launcher loads no
Direct3D module. Guest rendering is owned by the
[Vulkan host backend](vulkan-backend.md), which also selects its own Vulkan
device, so the adapter choice only decides which display's modes are listed.

See [launcher verification](../how-to/test-launcher.md) for tests and
[launcher reference](../reference/launcher.md) for settings and automation.
