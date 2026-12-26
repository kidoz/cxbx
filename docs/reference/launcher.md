# Launcher reference

[Reference](README.md)

To run a game or application, see [Launch an Xbox title](../how-to/launch-title.md).

## Window

The window title is `CXBX`, or `CXBX — <title>` with a trailing `*` while the
XBE has unsaved changes. The window follows the Windows light or dark theme and
cannot shrink below 600 × 520 logical pixels.

- With no title open, choose **Open game…** for an XBE or Xbox ISO, or
  **Import EXE…** for a converted executable.
- With a title open, the banner shows the title, title ID, file path, available
  artwork, and memory and debug flags. Hover over the title ID to see the
  certificate version, disc number and region mask. Choose **Play** to start emulation.
  **Save** appears when the document has unsaved changes.
- Emulation running: a notice bar says so, and document and start commands stay
  disabled until the guest exits. The exit code is then reported.
- Dropping an `.xbe`, `.iso`, `.xiso` or `.exe` file in the window opens it. A drop is
  refused while work is in flight, a guest is running, or a dialog is open.
- Work in flight shows a spinner and a message in the status bar. A failure
  shows a dismissible error bar under the menu and a line in the log, and opens
  the log drawer.

## Xbox disc images

Open an original Xbox XDVDFS image directly as `.iso` or `.xiso`. CXBX checks
the game partition and loads its root `default.xbe`. A regular ISO 9660 image
or an archive containing an ISO cannot be opened this way.

The source stays read-only. CXBX stages the boot executable and caches game
files in a private temporary directory as the game opens them. Large files
can take time and disk space on first access. Closing or replacing the disc
removes the cache, including any guest writes to that directory. Title saves
on the data partitions keep their usual locations.

**Save** and **Save as…** prompt for a standalone XBE. Saving switches the
document to that file and uses its folder for game data. Reopen the ISO to
use disc data again.

## Library

The library shares ten recent slots between XBEs and ISOs, plus ten for EXE
imports. **Recent** shows games first, then EXEs, newest first within each group.
**A-Z** sorts both groups together by name. CXBX reads the title from the
XBE certificate. If unavailable, it uses the file name or the parent folder
for `default.xbe`. Installations with the same title ID remain separate.
**Grid** shows tiles and **List** includes paths. Hover for the title ID and path.

Use **Ctrl+F** to search titles, eight-digit hexadecimal title IDs, file names
and folders. **All**, **XBE**, **ISO** and **EXE**
filter the results by type. Press **Enter** in the search field to focus the
first result, then **Enter** again to open it. Opening a file replaces the
current document after any unsaved changes are resolved. Press **F5** to play.

### Artwork

CXBX reads the title icon from the XBE, including the root `default.xbe` in
an Xbox ISO. If absent, it tries the save icon. A PNG or JPEG named
`default.tbn` beside the XBE or in the disc root adds a banner if it is at
least twice as wide as it is tall. Other proportions can supply a missing
icon. Without usable art, the launcher keeps its cube and disc designs.
The **XBE** menu still imports and exports the separate boot logo.

Artwork is read offline. To clear saved previews, close CXBX and delete
`%LOCALAPPDATA%\CXBX\Artwork`. CXBX rebuilds the cache on demand.

## Menus and shortcuts

- File: open (**Ctrl+O**), recent games and EXEs, close
  (**Ctrl+W**), save (**Ctrl+S**), save as (**Ctrl+Shift+S**), import and
  export EXE, and exit. Unsaved documents prompt to save, discard, or cancel.
- XBE: import or export a 100 × 17 uncompressed 24-bit BMP logo, limit memory
  to 64 MB, switch between debug and retail, and dump XBE information to a
  file or to the debug output. The banner also has checkboxes for both flags.
- Settings: video adapter, resolution, fullscreen and VSync; controller
  mapping with cancellable five-second input capture; generated EXE location
  and launcher/kernel debug output, each with a log file row while its output
  is **File**. Cancel discards a settings working copy.
- Emulation: play (**F5**).
- View: search the library (**Ctrl+F**), show or hide the log (**Ctrl+L**),
  clear it, or export it.
- Help: the project home page and **About CXBX**.

A menu item, its button, and its shortcut are one command: they are enabled
and checked together, and a disabled command does nothing.

## Log

The log drawer starts collapsed, starts expanded when launcher or kernel output
goes to a file, and opens on an error. It offers search with a match count,
clear, and export. File-based guest output is streamed into a bounded view
retaining 4,000 lines. Console output remains available.

The launcher saves general preferences and recent files to
`%APPDATA%\cxbx\launcher.conf`. Until the first save it reads existing
`HKCU\Software\cxbx` values. Saving leaves the registry copy unchanged.
Set `CXBX_CONFIG_DIR` to use a separate directory without importing registry
values. The portable library uses `$XDG_CONFIG_HOME/cxbx` or
`$HOME/.config/cxbx` on Linux.

The Windows launcher reads video settings and legacy DirectInput controller
mappings from `devices.conf` in the same directory. With the default location,
it imports existing `XBVideo` and `XBController` registry values if the file
is missing. A changed configuration is saved on launcher shutdown. Each guest
still receives its own configuration snapshot. XInput and SDL gamepads use
the host input backend independently of the legacy mappings.

Paths must fit the emulator's 260-byte Windows ANSI path contract. The UI
rejects paths that would lose characters during conversion.

## Keyboard controls

Set `CXBX_KEYBOARD_PAD` to a controller number from `1` through `4` before
launch. The keyboard replaces the physical pad on that port only. For
two-player games with one XInput controller on port 1, use
`CXBX_KEYBOARD_PAD=2` for the second player. Switching focus away from the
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

Before the first GUI launch, choose **Run trusted title** or **Cancel**.
Cancel is the default and keeps the document open. The launcher remembers
acceptance with your preferences. Batch mode runs without this prompt.

Run only trusted titles without administrator privileges. Each launch passes
a private configuration snapshot to the child and uses a Windows job that
ends when the launcher closes. Temporary executables have separate directories.
Title saves and caches retain their usual per-title locations. These measures
do not restrict the permissions of native guest code.

Set `CXBX_GUEST_RESTRICTED=1` before starting the launcher to limit its guest
job to one process. This gives it a separate global atom table, restricts
access to USER handles from outside the job, and limits clipboard access,
desktop creation and switching, display and system settings changes, and
Windows shutdown.
The default is `0`. Invalid values or failure to apply the limits prevent
launch. A title that needs a helper process may fail in this mode.
See the [trust model](../explanation/trust-model.md#isolation-options).

## Automation

`--run` constructs no NodalKit application, waits for the guest, and returns its
exit code. Normal shutdown, including returning to firmware or the dashboard,
returns 0. Fatal emulator cleanup (including a guest bug check) returns 3.
Unhandled faults may return a Windows exception code. A missing game argument returns 2. An open, conversion or launch error
returns 1. Without `--log`, batch output goes to `cxbx-run.log` beside the
launcher. A positional XBE or Xbox ISO starts the UI and launches using temporary EXE
generation, preserving the existing command-line behavior.

The launcher copies only the emulator runtime (`Cxbx.dll`) beside the
generated EXE; guest rendering needs no Direct3D runtime. The **Fullscreen**
setting is stored but not applied: the Vulkan backend presents in a window.

For renderer ownership, see [Launcher architecture](../explanation/launcher.md).
