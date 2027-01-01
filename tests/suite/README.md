# Xbox-Original Emulator Conformance & Trace Suite

A set of small, **self-checking** test ROMs (nxdk XBEs) plus a cross-emulator
runner that make building and validating an original-Xbox (2001) emulator
tractable. Each probe exercises one subsystem, *knows the correct answer*, and
emits a structured, deterministic trace. Point the runner at any emulator to see
exactly which subsystem and behaviour diverges.

```
tests/suite/
  common/      xtrace.{h,c}  xtest.{h,c}  probe.mk   # trace harness + build glue
  probes/      smoke cpu_flags memory fileio kernel_cov kernel_trap
  golden/<emulator>/*.golden                          # per-target regression baselines
  build_probe.py                                       # build one probe (MSYS2 + scoop clang; paths from tools/config.toml)
tools/xtest/   xtest.py                                # the runner (build / run / diff / JUnit)
tools/config.toml                                      # local machine config (gitignored; copy config.toml.example)
```

## Quick start

```powershell
cd tools/xtest
python xtest.py list                       # discovered probes
python xtest.py run --emulator cxbx        # build + run all, report + JUnit
python xtest.py run --emulator cxbx --probe cpu_flags   # one probe
python xtest.py run --emulator cxbx --update-golden      # snapshot current results as baseline
```

Run against your own emulator with the custom adapter:

```powershell
python xtest.py run --emulator custom --cmd "myemu --run {xbe} --dvd {rundir}"
```

## Why self-checking?

Ground truth is **encoded in the probe** as assertions (e.g. "ADD 0x7F+0x01 must
set OF and clear CF"). So PASS/FAIL is meaningful without needing captures from
real hardware. This is stronger than diffing raw output against a golden that may
itself be wrong. Golden files are a *secondary* regression layer (per emulator).

## Trace protocol

Every probe writes a line-oriented, deterministic trace. Control lines start with
`#`; data lines are `EV`/`NOTE`; checks are `CHK`.

```
#suite xbox-conformance v1
#probe cpu_flags
NOTE ...informational...
EV   add8.7F+01 res=0x80 eflags=0x00000892      # observed data (for debugging)
CHK  add8.7F+01 expect=0x00000080 got=0x00000080 PASS
CHK  add8.7F+01.OF expect=1 got=1 PASS
...
#result cpu_flags verdict=PASS checks=85 fail=0
#end
```

The runner keys on `CHK ... PASS|FAIL` and the `#result` line. A probe also
returns `main() == fail-count`, so the process exit code corroborates the trace.

### Trace channels

Each line is written to **two** machine-readable channels simultaneously, so a
trace is captured no matter how complete the target emulator is:

1. **`D:\<probe>.trace`** — a clean file on the title's `D:` drive. Every Xbox
   emulator maps `D:` to the running title's directory, so this lands on the
   host. **Primary channel.**
2. **`DbgPrint` (kernel ordinal 8)** — each line mirrored with an `XT| ` prefix.
   Captured in the emulator's debug output even before its file I/O works.
   **Fallback channel** for early-stage emulators.

An optional on-screen channel (`xt_enable_screen()`) exists for visual
confirmation on real hardware / GPU-emulating targets; it is off by default so
probes stay portable to emulators without working video.

## Integrating your emulator

The suite is emulator-agnostic. To run it against your emulator you need only:

1. **A way to launch an XBE headlessly** and terminate when the guest exits
   (probes return from `main`, they do not loop).
2. **One output channel** the runner can read back, either:
   - map the guest `D:` drive to a host directory and let the runner read
     `<rundir>/<probe>.trace` (recommended — it is what real titles expect), or
   - capture kernel `DbgPrint` (ordinal 8) text to a log and point the runner at
     it (the `XT| `-prefixed lines are the trace).

Then add an adapter. The built-in `custom` adapter needs no code:

```powershell
python xtest.py run --emulator custom --cmd "myemu --run {xbe} --out {rundir}"
```

`{xbe}` `{rundir}` `{log}` are substituted per run. The runner locates
`<probe>.trace` anywhere under `{rundir}`. Results are baselined under
`golden/<emulator>/` so each target tracks its own progress independently.

## Capability tags (target filtering)

Some probes need an emulator feature that not every target has (e.g. an NV2A GPU
model that traps `0xFD000000`). A probe declares required tags in an optional
`probes/<name>/probe.toml`:

```toml
tags = ["nv2a"]
```

A target advertises what it supports via `capabilities` in `tools/config.toml`
(`[emulator.cxbx] capabilities = ["nv2a"]`) or `--capability nv2a` on the command
line. When running the full set, a probe whose tags aren't all covered is
**skipped** (reported, not failed) — so an `nv2a` probe won't hang an emulator
that lacks a GPU model. Bypass with `--all`, or force one with `--probe <name>`
(explicitly named probes always run). Untagged probes run everywhere.

## USB input

The `usb0` probe checks OHCI registers. The `usb_hid` probe uses the nxdk
driver to enumerate a virtual gamepad, read its HID descriptor, set and
read the idle rate, and check the same injected buttons on control and
interrupt transfers. Enable `usbhid` in the local capability list to include
it in filtered runs. The full gate includes it automatically.

The probe enables `CXBX_USB_HID=1` for one virtual HID device and the shared
RAM views required for DMA address conversion, plus `CXBX_USB_IRQ=1` for
frame delivery. The separate `CXBX_USB_CONNECT` option still selects XID
devices when HID mode is off. There is no physical USB passthrough.

## Audio expectations

Guest checks cannot see pitch, mix-bin volumes or pan: those exist only in
what the emulator sends to the speakers. A probe can state what must be
*heard* with `[[audio_tone]]` tables in its `probe.toml`, and must then carry
the `audio` capability tag (a machine with no default render endpoint would
otherwise fail it for the environment):

```toml
tags = ["xdk", "audio"]

[[audio_tone]]                 # one table per sound, in the order played
name = "reference"
hz = 1000.0                    # hz_tol (fraction, default 0.02) is the tolerance
db = [-17.0, -13.0]            # optional: allowed RMS level of the tone, dBFS

[[audio_tone]]
name = "quiet"
hz = 1000.0
rel_to = "reference"           # optional: level relative to a named table...
rel_db = -20.0                 # ...in dB (rel_tol, default 1.5)
balance_db = [-120.0, -20.0]   # optional: right minus left in dB (balance_tol, default 1.5)
```

The runner uses a separate helper process for WASAPI loopback. A failed
helper fails that probe's audio checks and the suite continues. The helper
allows up to 10 seconds for the endpoint to open before the guest starts.
The standard mode records the default render endpoint around the
emulator run, splits the recording on silence and matches the sounds to the
tables in order: an extra or missing sound fails, as does a sound that is not
its tone (reported like image goldens, and in the JUnit output). Only `xtest run --keep-audio`
retains the selected recording as `probes/<name>/bin/audio.wav`. Play each sound for at least 150 ms
and leave at least 150 ms of silence between sounds. Loopback carries every
sound on the endpoint, so audio from another application during the run shows
up as an extra sound. To isolate the launched guest on supported Windows
builds, use [`xtest run --audio-source process`](../../tools/xtest/README.md#configuration--toolsconfigtoml).
The runner checks the same tone tables for either source.

`tools/audio_level.py` measures the endpoint by hand:

```powershell
uv run python tools/audio_level.py --seconds 10 --wav out.wav --out levels.json
```

A level is what the emulator sends: a 2D voice starts with 6 dB of headroom, so
a half-amplitude sine on a default voice is about -15 dBFS on each speaker.
The emulator plays each voice on its own host buffer, which has one volume and
one pan, and `cxbx::audio::HostVoiceVolume` (unit-tested as
`host-dsound-voice-model`) derives them from the Xbox pair formula. Two things
a volume and a pan cannot say are therefore not reproduced, and probes do not
expect them: the channels of a stereo voice routed into a mix-in buffer are not
summed into the buffer's one input (each stays on its own speaker, so such a
voice is heard up to 6 dB below the Xbox), and a voice on both its own mix
bins and its buffer's input mix bin is not summed over the two paths. The 3D
attenuation members are not modelled either, nor is the hardware per-mix-bin
headroom (`IDirectSound8::SetMixBinHeadroom`): the Xbox takes another 6 dB on
every mix bin but `DSMIXBIN_SUBMIX` unless a title removes it, as XACT does,
so a DirectSound title sounds 6 dB louder here than there, all voices alike.

On a host that cannot play sound -- no audio endpoint, or one whose engine is
gone, which takes the device and its buffers and then refuses to play them --
the emulator gives the title a device that plays nothing and keeps time
(`cxbx::audio::SoftwareAudioBuffer`, unit-tested as `host-null-audio`), and says
so once in its log (`EmuDSound: the host cannot play sound`). A title's audio
logic runs on it unchanged, so the guest checks of every audio probe mean
what they say there; only the `[[audio_tone]]` tables cannot be checked. Run
an `audio` probe explicitly on such a host and read its guest checks from
`probes/<name>/bin/run.log`: the run reports the missing endpoint as a
capture failure.

## Adding a probe

1. `mkdir probes/<name>`; add `main.c` and a `Makefile`:
   ```make
   XBE_TITLE = xtest_<name>
   include ../../common/probe.mk
   ```
2. In `main.c`:
   ```c
   #include "xtest.h"
   int main(void) {
       xt_begin("v1", "<name>");           // trace name MUST match the dir name
       ...
       xt_check_u32("thing", expected, observed);
       return xt_end();                    // exit code == fail count
   }
   ```
3. `python xtest.py run --probe <name> --update-golden`.

Harness API: `xt_begin/xt_end`, `xt_ev/xt_note`,
`xt_check_u32/u64/bool/str`, `xt_check` (generic), `xt_check_flags` (EFLAGS),
`xt_enable_screen`. See `common/xtrace.h`.

### XDK-toolchain probes (`build.py` instead of a `Makefile`)

nxdk probes contain no XDK library code, so they can never exercise the HLE
layer (`EmuD3D8`/`EmuDSound`/`EmuXapi`) — OOVPA signatures have nothing to
match. A probe directory with a **`build.py`** is instead built with the real
Xbox XDK toolchain. Select the SDK required by the probe with `--xdk`,
`CXBX_XDK_ROOT` (or `CXBX_XDK`), or the `xdkaudit.xdk_root` tool configuration.
The shared Python builder preserves the probe's libraries, test ID and assets:

```powershell
uv run python tests/suite/probes/xdk_smoke/build.py --xdk <xdk-root>
```

`--output-dir` selects an alternate artifact directory. Use `--xdk-tools`
to select a separate installation for the compiler, linker and asset tools.
Headers, libraries and sample media still come from `--xdk`. For example,
these probes exercise 4627 entry points and can use 5849 host tools.

```powershell
uv run python tests/suite/probes/d3d_makespace/build.py --xdk <4627-root> --xdk-tools <5849-root>
uv run python tests/suite/probes/d3d_rendertarget/build.py --xdk <4627-root> --xdk-tools <5849-root>
uv run python tests/suite/probes/ds_distance/build.py --xdk <4627-root> --xdk-tools <5849-root>
```

For a full gate, set `CXBX_XDK_ROOT` to the 5849 SDK and `CXBX_XDK_4627`
to the 4627 SDK. The recipes above then select the 4627 libraries and
headers with the default host tools. Explicit `--xdk` and `--xdk-tools`
arguments take precedence.

`d3d_makespace` defaults to the 4627 C++ export. The optional
`--no-cpp-makespace` flag exercises the C variant on compatible SDKs.

The build pipeline is:

```
xbox\bin\vc71\CL.Exe   (/D_XBOX /ML, /I xbox\include)
xbox\bin\vc71\Link.Exe (/MACHINE:I386 /FIXED:NO /SUBSYSTEM:XBOX, xbox\lib)
xbox\bin\imagebld.exe  (/IN:probe.exe /OUT:bin\default.xbe)
```

so the image links genuine `xapilib`/`d3d8`/`dsound` code — exactly what real
titles ship. Such probes are tagged `xdk` (skipped on targets that can't boot
XAPI images) and declare the run-time env recipe in `probe.toml`'s `[env]`
table (on Cxbx: `CXBX_KERNEL_SKIP_INIT=1` + `CXBX_FS_SWAP=1`). End the probe
with `HalReturnToFirmware(2)` — returning from `main()` parks in the XAPI
dashboard-relaunch path under emulation. See `probes/xdk_smoke/` for the
template; `common/xdk_xtrace.h` is the shared trace harness for XDK probes.

The SDK also ships distinct `d3d8d.lib` (Debug) and `d3d8i.lib` (Profile)
images. Their instrumented function bodies need their own HLE signatures; the
retail `d3d8.lib` OOVPAs are not assumed to match. `d3d_debug` and `d3d_perf`
check this resolution boundary before calling CreateDevice, so unsupported
variants produce a short named FAIL rather than entering raw NV2A code.

Pixel-readback discipline for D3D probes: the HLE `Surface_LockRect` leaves
the host surface locked (Xbox D3D has no UnlockRect in the HLE table), so do
ALL rendering first and a single readback at the end — never draw or present
after locking the backbuffer.

## Probes (v1)

| Probe        | Subsystem            | What it checks                                              |
|--------------|----------------------|------------------------------------------------------------|
| `smoke`      | harness              | trace channels + clean exit                                |
| `cpu_flags`  | CPU / x86            | value + EFLAGS (CF/PF/AF/ZF/SF/OF) for add/sub/and/or/xor   |
| `memory`     | RAM / allocator      | contiguous RAM, system allocation sizes and statistics, page protection and decommit, kernel stack guards and readback |
| `fileio`     | FATX / file system   | create/write/reopen/size/read/seek/delete on `D:`          |
| `fileio_vfs` | FATX / VFS metadata | File size, directory creation and removal, drive links to partitions and subdirectories, rename and cleanup |
| `kernel_cov` | kernel HLE           | monotonic clocks, idle IDE queue, debugger image notifications, `Rtl` strings and memory, interrupt layout |
| `usb_hid` | USB OHCI | HID enumeration, idle rate, report descriptor and gamepad input over control and interrupt transfers |
| `kernel_trap` | kernel HLE | performance counter frequency and forward progress |
| `kernel_wait_multiple` | Kernel dispatcher | WaitAny and WaitAll on dispatcher objects and NT handles, winning index, mixed event and semaphore consumption, closed aliases, and atomic signal-and-wait with zero, relative and absolute deadlines |
| `mmio_poll` | NV2A MMIO | Repeated 32-bit RAMIN comparisons at one instruction with two value changes |
| `kernel_hal` | kernel HLE (HAL) | Interrupt vectors and IRQL, stack balance on secure tray eject, SMC tray, AV pack and scratch byte, EEPROM reads and missing-device status |
| `kernel_sections` | Kernel HLE (Xe) | Section references, shared page counts, unload and reload data, MOVSS and MOVS through the physical alias |
| `kernel_object_concurrency` | Kernel object concurrency | Self-suspend and resume through a transferred handle, nested suspension of single, alertable, WaitAny and WaitAll waiters through 64 operands, atomic signal-and-wait without repeating the signal, concurrent event reopening, duplication, transfer and final counts |
| `kernel_object_lifetime` | Kernel object lifetime | Thread and event references after close, typed reopen, live and closed mutant waits and releases, named directory collisions, duplication, transfer and final release |
| `kernel_process_statistics` | Kernel process statistics | Guest handle counts through creation, duplication, transfer and closure, plus live thread counts before resume and after exit |
| `kernel_thread_reference` | kernel HLE (threading) | Duplicate a thread handle, reference and release its object, then verify the pseudo-handle still resolves to the current thread. |
| `kernel_thread` | kernel HLE (threading) | `KeGetCurrentThread`, event lifecycle (`KeInitializeEvent`/`Set`/`Reset`), non-blocking `KeWaitForSingleObject`, `KeDelayExecutionThread`, and recursive critical-section ownership |
| `kernel_pci` | kernel HLE (PCI) | `HalReadWritePCISpace` reads the boot-time PCI configuration space: identity, BARs, interrupt lines and steering of the chipset's functions, absent functions as all ones, byte/word lanes, odd lengths, register wrap, read-only identity, refused NULL and zero-length buffers |
| `kernel_settings` | kernel HLE (settings) | `ExQueryNonVolatileSetting` and `ExSaveNonVolatileSetting` as the retail kernel answers them: every user and factory record with its registry type and size, the default console (North America, NTSC-M, English), buffer-too-small and unknown-index statuses, zero fill, the whole user, factory and encrypted sections with their checksums, saves that read back |
| `kernel_hardware_info` | kernel HLE (hardware info) | `XboxHardwareInfo` as the retail kernel fills it at boot: the flag bits from the kernel's file image, the loader byte of the flash header and an NV2A register, the GPU and MCPX revision bytes, the MCPX revision agreeing with `HalReadWritePCISpace` |
| `gfx`        | graphics / video mem | framebuffer get/write/readback + FNV-1a fingerprint         |
| `nv2a_pmc`   | NV2A PMC / RAMIN     | `PMC_BOOT_0` chip ID, 64 MiB framebuffer configuration, straps, `PMC_ENABLE`, RAMIN write/readback (0xFD MMIO) |
| `nv2a_intr`  | NV2A interrupts      | `INTR_EN` latch, `PMC_INTR_0` aggregation, write-1-to-clear |
| `nv2a_pfifo` | NV2A PFIFO / PGRAPH  | DMA object + pushbuffer → pusher → PGRAPH method dispatch   |
| `nv2a_pvideo` | NV2A PVIDEO | checks configuration readback, overlay stop and buffer reuse |
| `nv2a_semaphore` | NV2A PGRAPH | checks semaphore writes, visibility report completion, 24-bit report page allocation and DMA bounds |
| `nv2a_multitexture` | NV2A shaders / textures | vertex-program oT0/oT1 outputs, two independent samplers, and a pixel-exact t0*t1 register combiner |
| `xdk_smoke`  | XDK runtime (HLE)    | XDK-5849-built XBE boots via xapilib, file I/O, clean exit  |
| `hle_resolve`| OOVPA/HLE database   | per-function: the HLE pass patched this real d3d8/dsound.lib function (expect=0 entries = documented signature debt) |
| `d3d_clear_present` | D3D8 HLE (host GPU) | CreateDevice → Clear → Swap → pixel-exact backbuffer readback |
| `d3d_makespace` | XDK D3D8 push cursor | MakeSpace HLE resolution plus non-null, writable eight-DWORD return storage |
| `d3d_draw`   | D3D8 HLE draw paths  | DrawVerticesUP triangles + immediate-mode Begin/End quad, pixel-exact |
| `d3d_texture`| D3D8 HLE texture path | CreateTexture2 → LockRect upload → SetTexture → textured draws (both paths), pixel-exact |
| `d3d_vsh_multitexture` | D3D8 HLE shaders/textures | CPU-fallback vertex shader projected coordinates for stages 0 and 3, translated pixel-shader multiply, pixel-exact |
| `d3d_state`  | D3D8 HLE state       | Set/GetTransform bit-exact round-trips, SetRenderState_* family survival, GetDisplayMode sanity |
| `d3d_shader_lifecycle` | XDK 4627 D3D8 shaders | Create/set/delete pixel shader, repeated delete, and zero-handle safety |
| `d3d_rendertarget` | XDK 4627 D3D8 surfaces | SetRenderTarget HLE interception, NULL-depth handling, and render/depth restoration |
| `d3d_stencil_state` | XDK 4627 D3D8 state | StencilFail, variable-count constants, and immediate-mode HLE interception |
| `d3d_tex_swizzle` | D3D8 HLE fidelity | checks Morton-order uploads, pitched subrectangles, P8 writes through physical aliases, tiled level readback and linear backbuffer descriptors |
| `d3d_palette` | D3D8 HLE texture locks | Checks resource wait stack balance, writes through a linear lock across a swap, P8 index preservation and palette changes on a bound texture. |
| `d3d_debug` | XDK debug D3D8 | `d3d8d` HLE resolution, debug-marker state/reset, and `D3D__SingleStepPusher` idle barrier |
| `d3d_perf` | XDK instrumented D3D8 | `d3d8i` HLE resolution, API counters/reset, PIX event nesting, and push-buffer accounting |
| `d3d_pushbuffer` | XDK D3D8 command stream | push-buffer record/offset/replay, kick/idle, fences, display field, and pixel readback |
| `ds_buffer`  | DSOUND HLE (host audio) | create → PCM upload → Play → play cursor advances in real time → Stop |
| `ds_notify` | DSOUND HLE (position notifications) | Cursor and stop events on a static buffer, including natural completion, explicit stop, repeated loop crossings, region changes, bank resizing and removal of notifications |
| `ds_status`  | DSOUND HLE (buffer state) | GetStatus state machine (stopped → PLAYING+LOOPING → stopped → PLAYING-only), `Play(DSBPLAY_FROMSTART)` restarts from the beginning wherever the cursor was, Lock/Unlock write-readback, final release and buffer recreation |
| `ds_stream`  | DSOUND HLE (stream packets) | XDK 5849 playback, callbacks, flush, release and packet status polling without DirectSound calls |
| `ds_mixin_buffer` | DSOUND HLE (submix buffers) | buffers created with `DSBCAPS_MIXIN`/`FXIN`: creation, format-less descriptors, reference lifetime |
| `ds_voice_properties` | DSOUND HLE (voice settings) | Checks default, reassigned and unused mix bins, per-bin and voice volume, 2D and 3D headroom, and pitch. Verifies the effects of `SetFrequency`, `SetHeadroom` and `SetFormat` through `GetVoiceProperties`. |
| `dsound_effect_image` | DSOUND HLE (DSP effects image) | Decodes an XDK effects image through both download entry points and checks its descriptor count, scratch size, code/state/scratch maps, deterministic decoded values, null-descriptor handling and release. The descriptor has no callback field. |
| `ds_3d_calculator` | DSOUND HLE (3D calculator) | checks source direction, distance curves, Doppler, change masks and buffer/stream voice properties |
| `ds_distance` | XDK 4627 DirectSound | Compares distance attenuation on voice activation and explicit commit, then checks immediate listener movement and voice volume. Use `--audio-source process` to isolate the probe. |
| `ds_tone`    | DSOUND HLE (audio output) | what reaches the speakers: `SetPitch` (octave up/down), mix-bin volume, left/right `SetMixBins`, `SetVolume`, silence with no mix bin, and the same on a stream -- checked from a loopback recording (`[[audio_tone]]`); a 2D voice's 6 dB of headroom in the level |
| `ds_routing` | DSOUND HLE (output-buffer routing) | a voice routed into a `DSBCAPS_MIXIN` buffer with `SetOutputBuffer` is heard through it: its mix bins, `SetVolume` and `SetPitch` apply to the source, `SetMixBins` after routing adds to the input mix bin, `SetOutputBuffer(NULL)` keeps those, a buffer and a stream -- `GetVoiceProperties` and a loopback recording (`[[audio_tone]]`) |
| `xact_cue`   | XACT HLE (host audio) | XDK 5849 generated PCM banks; cue lookup, prepare/play/stop, natural autorelease, stop-notification polling, invalid-index rejection, and ownership teardown |
| `xact_pitch` | XDK 5659 XACT HLE (audio output) | Measures the absolute 48 kHz pitch contract through process loopback: 2176.9 Hz neutral, 4353.7 Hz up one octave and 1088.4 Hz down one octave from a 22.05 kHz PCM cue; also covers cue lookup and wave-bank teardown |
| `xmv_decode` | XMV pass-through (media) | XDK 5849 file decode; exact video/audio descriptors, stream synchronization/ownership, timestamped YUY2 frame, reset, and decode-after-reset |
| `xmv_loop`   | XMV full-loop playback | Repeats the first decoded frame at frame 310 and continues with the next frame without EOF |
| `xinput_state` | XAPI input HLE      | First-query insertion, removal/reinsertion, atomic combined transitions, manual/automatic polling, feedback and handle lifetime |
| `xapi_lifecycle` | XAPI launch, sections and memory | Launch-data preservation, section reference counts and extended physical allocation alignment, rounding and writes |
| `kernel_boot_exports` | kernel HLE (boot data) | Cache partition count, disk model/serial `STRING` layouts and contents, image-name structure, and public-key control |
| `d3d_backbuffer` | D3D8 HLE (flip chain) | Distinct stable back buffers with the latest and previous colors preserved after three presents |
| `ds_nestopia`| DSOUND HLE (title pattern) | NestopiaX's soundNES.cpp lifecycle API-for-API: dual buffers, SetMixBins, Lock/Unlock ring updates, GetStatus |

The `nv2a_*` probes reach the GPU through the `0xFD000000` MMIO aperture (and, for
`nv2a_pfifo`, guest physical memory at `0x80000000`), which CXBX trap-and-emulates
into its NV2A model. They are tagged `nv2a` (see capability filtering) so they are
skipped on targets that don't advertise a GPU model.

## Kernel coverage

The [thunk audit](../../tools/kernelaudit/check_kernel_thunks.py) checks ordinal
wiring. All 366 exported ordinals have named entries. The debugger image
notifications record image base and process ID without loading symbol files.
An entry alone establishes neither complete semantics nor title compatibility.
The historical `kernel_trap` probe now checks the actual performance counter
and frequency. Ordinal zero is reserved.

## Graphics / NV2A — scope note

This Cxbx tree now has a **register-level NV2A model** (`emulation_runtime.cpp`): it
trap-and-emulates the `0xFD000000` MMIO aperture — PMC, PFIFO with a DMA pusher,
PGRAPH method dispatch, and 1 MiB of RAMIN with RAMHT lookup. The `nv2a_pmc` /
`nv2a_intr` / `nv2a_pfifo` probes validate exactly that layer and pass on this
build.

The opt-in `CXBX_NV2A_RASTER=1` path also provides a focused software rasterizer
for raw-pushbuffer conformance and title debugging. It covers basic geometry,
vertex programs, fixed transforms, depth/blend, up to four texture descriptors
and coordinates, and register combiners; it is not yet a complete NV2A GPU.
Retail Direct3D8 still uses the host-D3D path. The CPU/memory/file/kernel probes
remain fully headless and target-independent.

## Current findings (target: cxbx)

Running the suite against this repo's Cxbx build (**8 PASS, 2 FAIL of 10**) — the
three `nv2a_*` probes pass against the new NV2A model — surfaces two real
divergences:

- **`memory / mm.alloc_page_aligned` FAIL** — `MmAllocateContiguousMemory`
  returns a non-page-aligned pointer (observed offset `0x1E0`). A real Xbox
  always returns page-aligned (4 KiB) contiguous memory.
- **`gfx / gfx.fb_nonnull` FAIL** — `XVideoGetFB()` returns NULL: the NV2A model
  is register-level only (no rasterizer / scanned-out framebuffer), so nxdk's
  framebuffer isn't stood up. On a GPU-rasterizing target this probe returns a
  valid framebuffer and runs the readback + hash checks.

Both are exactly the kind of subsystem divergence the suite exists to surface.
`smoke`, `cpu_flags`, `fileio`, `kernel_cov`, `kernel_trap`, and the three
`nv2a_*` probes all PASS.
