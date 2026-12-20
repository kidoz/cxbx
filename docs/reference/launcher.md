# Launcher reference

[Reference](README.md)

For launch steps, see [Launch an Xbox title](../how-to/launch-title.md).

## Window

The window title is `CXBX`, or `CXBX — <title>` with a trailing `*` while the
XBE has unsaved changes. The window follows the Windows light or dark theme and
cannot shrink below 600 × 520 logical pixels.

- No title open: **Open XBE…** and up to four recent XBE files. A recent entry
  whose file is `default.xbe` is labelled by its parent folder.
- Title open: the title card shows the XBE logo, title, title ID, the 64 MB
  limit and debug flags, the file path, and **Open XBE…**, **Save** (only while
  modified), and **Start**.
- Emulation running: a notice bar says so, and document and start commands stay
  disabled until the guest exits. The exit code is then reported.
- Dropping a `.xbe` or `.exe` file anywhere in the window opens it. A drop is
  refused while work is in flight, a guest is running, or a dialog is open.
- Work in flight shows a spinner and a message in the status bar. A failure
  shows a dismissible error bar under the menu and a line in the log, and opens
  the log drawer.

## Menus and shortcuts

- File: open (**Ctrl+O**), the ten most recent XBE and EXE files, close
  (**Ctrl+W**), save (**Ctrl+S**), save as (**Ctrl+Shift+S**), import and
  export EXE, and exit. Unsaved documents prompt to save, discard, or cancel.
- XBE: import or export a 100 × 17 uncompressed 24-bit BMP logo, limit memory
  to 64 MB, switch between debug and retail, and dump XBE information to a
  file or to the debug output. The two flags are also checkboxes on the title
  card.
- Settings: video adapter, resolution, fullscreen and VSync; controller
  mapping with cancellable five-second input capture; generated EXE location
  and launcher/kernel debug output, each with a log file row while its output
  is **File**. Cancel discards a settings working copy.
- Emulation: start (**F5**).
- View: show or hide the log (**Ctrl+L**), clear it, or export it.
- Help: the project home page and **About CXBX**.

A menu item, its button, and its shortcut are one command: they are enabled
and checked together, and a disabled command does nothing.

## Log

The log drawer starts collapsed, starts expanded when launcher or kernel output
goes to a file, and opens on an error. It offers search with a match count,
clear, and export. File-based guest output is streamed into a bounded view
retaining 4,000 lines. Console output remains available.

Existing `HKCU\Software\cxbx` preferences and recent-file lists are retained.
Video/controller settings continue through the shared-runtime configuration
facades. Paths must fit the existing emulator's 260-byte Windows ANSI path
contract; the UI rejects paths that would lose characters during conversion.

## Keyboard controls

Set `CXBX_KEYBOARD_PAD=1` before launch to use the guest window's keyboard
as controller 1. This replaces the first physical pad for that launch.
Other ports keep their usual XInput mapping. Switching focus away from the
guest releases all keys. Leave the variable unset for physical controllers.

```powershell
$env:CXBX_KEYBOARD_PAD = '1'
.\cxbx.exe --run 'C:\Games\Example\default.xbe'
```

| Keyboard | Xbox controller |
| --- | --- |
| W A S D | Left stick |
| I J K L | Right stick |
| Hold Shift | Reduce both sticks to half travel |
| Z / X | Press left / right stick |
| Arrow keys | Directional pad |
| Space / C / F / R | A / B / X / Y |
| Q / E | White / Black |
| U / O | Left / right trigger |
| Enter / Backspace | Start / Back |

Escape closes the guest window.

## Guest isolation

Run only trusted titles without administrator privileges. Each launch passes
a private configuration snapshot to the child and uses a Windows job that
ends when the launcher closes. Temporary executables have separate directories.
Title saves and caches retain their usual per-title locations. These measures
do not restrict the permissions of native guest code.

## Automation

`--run` constructs no NodalKit application, waits for the guest, and returns its
exit code. A missing XBE argument returns 2; an open/conversion/launch error
returns 1. Without `--log`, batch output goes to `cxbx-run.log` beside the
launcher. A positional XBE starts the UI and launches using temporary EXE
generation, preserving the existing command-line behavior.

The launcher copies only the emulator runtime (`Cxbx.dll`) beside the
generated EXE; guest rendering needs no Direct3D runtime. The **Fullscreen**
setting is stored but not applied: the Vulkan backend presents in a window.

For renderer ownership, see [Launcher architecture](../explanation/launcher.md).
