# Launcher architecture

[Explanation](README.md)

The Windows x86 launcher uses NodalKit 0.7.3, pinned by the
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

## Interface structure

The launcher window is a column: a menu bar, a feedback area for notices, a
page that fills the window, an optional log drawer, and a status bar. The page
shows a welcome view when no title is open and the title card otherwise, so the
next action is on screen without opening a menu. The title card carries the
XBE's own logo and flags, which keeps the launcher's chrome native and leaves
branding to the title.

Every command is one action in a single group. The menu, the buttons, and the
shortcuts bind to that action, so a command's enabled and checked state is set
in one place. The log is a drawer rather than a permanent pane: it opens on an
error and when output goes to a file, and otherwise leaves the page the whole
window. Recoverable failures are reported inline, because they can be read in
context and dismissed; only decisions stay modal.

The toolkit paints no window background and keeps no severity colors, so the
launcher derives its backdrop and notice fills from the theme. Colors come from
theme tokens, apart from one error tint, which keeps light and dark themes
readable.

## Rendering ownership

NodalKit owns only the launcher window. Its C++23 target does not receive the
legacy DirectX SDK include paths. The emulator and launcher service remain
C++20, and the runtime DLL has no NodalKit dependency. The launcher uses D3D11
by default; `NK_RENDERER_BACKEND=software` selects the toolkit's software path,
and `NK_RENDERER_BACKEND=d3d12` selects its experimental Direct3D 12 backend.
None of these choices changes guest rendering or resolves guest driver crashes.
Video settings enumerate adapters and display modes through Win32
(`EnumDisplayDevicesW` and `EnumDisplaySettingsW`); the launcher loads no
Direct3D module. Guest rendering is owned by the
[Vulkan host backend](vulkan-backend.md), which also selects its own Vulkan
device, so the adapter choice only decides which display's modes are listed.

See [launcher verification](../how-to/test-launcher.md) for tests and
[launcher reference](../reference/launcher.md) for settings and automation.
