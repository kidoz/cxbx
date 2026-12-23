# Verify launcher changes

[How-to guides](README.md)

Start with a [configured build](build.md). Replace the illustrative build
directory with your own. The UI suite requires a Windows desktop session.

```powershell
$buildDir = 'C:/cxbx-work/build'
meson compile -C $buildDir
meson test -C $buildDir --print-errorlogs
```

`host-launcher-session` creates synthetic XBE/PE/BMP fixtures and checks document
error preservation, EXE import, patch and save/reopen PE equivalence, logo I/O,
information dumps, and the title, title ID, and header flags reported before
and after each patch and after close. Its synthetic Xbox disc checks boot
selection, directory metadata, on-demand reads, failed opens, Save As and
cache cleanup. Separate preview checks cover DXT1 and swizzled icons,
thumbnail changes, duplicate title IDs, malformed resources, and disk cache
reuse and recovery. `launcher-ui-smoke` and
`launcher-ui-document` exercise real windows, settings dialogs, Escape
cancellation, dirty-document prompts, the log shortcut, and a dropped file.
The document test cancels the trust prompt and verifies that the document
stays open and the guest has not started.
They use an isolated in-memory history and suppress configuration persistence.
The document run adds sample paths to test type filters, case-insensitive
search, title ID lookup, sorting, view changes and keyboard activation of a
library entry. Smoke tests skip the persistent artwork cache.
The `ui` suite requires a desktop session. Use `--no-suite ui` for host-only
checks.

To review the launcher's states as pictures, run the smoke flow by hand with
frame capture enabled:

```powershell
$buildDir = 'C:/cxbx-work/build'
$frames = 'C:/cxbx-work/launcher-frames'
New-Item -ItemType Directory -Force $frames | Out-Null
$env:CXBX_UI_SMOKE_CAPTURE_DIR = $frames
$run = Start-Process -FilePath "$buildDir/src/cxbx/cxbx.exe" -ArgumentList '--ui-smoke-test' -Wait -PassThru
Remove-Item Env:CXBX_UI_SMOKE_CAPTURE_DIR
$run.ExitCode   # 0 when all checks passed
```

The test writes one PPM frame per launcher state to that directory. Each
filename includes the frame number and state. The sequence starts with
`00-welcome` or `00-title`, followed by `busy`, `error`, `log`, `running`,
`compact`, `dark`, `drop-target`, `library-list`, `no-matches`, `about`,
`general`, `video`, `controller`, and `drop`. When a title is open, `modified`
and `unsaved-prompt` appear before `drop`. A frame that cannot be written
fails the run. Add
`CXBX_UI_SMOKE_DARK=1` to run the whole flow in the dark color scheme, so the
same frames can be checked against both schemes.

For a locally built self-exiting guest probe, `CXBX_UI_SMOKE_LAUNCH=1` together
with `--ui-smoke-test <probe.xbe> --log <log>` also checks the GUI launch and
exit flow through F5. It accepts the trust prompt, cancels the request to
stop the game, and waits for the probe to exit on its own.
`CXBX_UI_SMOKE_SCREENSHOT=<path.ppm>` captures the launcher frame directly. This mode is intended for verification and discards in-memory edits.
Physical controller mapping and multi-monitor DPI transitions still require
interactive hardware validation. NodalKit supports Windows as a secondary
target, but its i686 build remains experimental upstream.
