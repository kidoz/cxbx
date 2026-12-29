<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/branding/cxbx-logo.svg">
    <img src="docs/branding/cxbx-logo-light.svg" alt="CXBX" width="420">
  </picture>
</h1>

[![License: GPL-2.0-or-later](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](LICENSE)
[![Build system: Meson](https://img.shields.io/badge/build-Meson-00ADD8.svg)](https://mesonbuild.com/)
[![C](https://img.shields.io/badge/C-C17-555555.svg)](meson.build)
[![C++](https://img.shields.io/badge/C%2B%2B-20-00599C.svg)](meson.build)
[![Target](https://img.shields.io/badge/target-Win32%20x86-lightgrey.svg)](cross/i686-windows-clang.ini)

CXBX is a classic original Xbox emulator. This tree contains the emulator,
the Win32 launcher/runtime code, bundled open-xdk support libraries, and a
modern Meson-based build/porting workspace.

This is the classic caustik CXBX codebase, not Cxbx-Reloaded. It is currently
being brought forward as a 32-bit Windows/x86 HLE emulator with reproducible
build files, structured debug traces, and an emulator conformance suite.

Current active developer and maintainer: Aleksandr Pavlov <ckidoz@gmail.com>.

## Screenshots

<img src="docs/screenshots/dolphin-demo.png" alt="CXBX emulating Dolphin demos" width="320">
<img src="docs/screenshots/nestopiax-v1.3.png" alt="CXBX emulating NestopiaX 1.3" width="320">
<img src="docs/screenshots/nestopiax-v1.3-battle-tank.png" alt="CXBX emulating Battle City in NestopiaX 1.3" width="320">
<img src="docs/screenshots/turok-evalution.png" alt="CXBX emulating Turok: Evolution" width="320">

## Current Status

This repository is for development and emulator bring-up. It is not a polished
end-user release.

- Build system: Meson-only.
- Launcher: [NodalKit UI](docs/reference/launcher.md), with a shared GUI/command-line launch workflow.
- Primary target: 32-bit Windows (`i686-pc-windows-msvc`) with clang/lld tooling.
- Emulation model: HLE loader/API bridge; guest x86 code runs directly on the host CPU.
- Graphics: Direct3D HLE plus a partial register-level NV2A model for MMIO/RAMIN/PFIFO/PGRAPH-method paths. This is not full NV2A rasterization.
  Guest rendering and presentation use a native [Vulkan backend](docs/explanation/vulkan-backend.md); the emulator loads no Direct3D 8 or 9 runtime.
- Debugging: structured `Emu`, `KTRACE|`, `NV2A|`, and conformance trace paths.
- Conformance: the in-tree probe suite currently tracks CPU, memory, file I/O, kernel, graphics, and NV2A behavior.

Known active work includes source portability, x86 inline assembly/toolchain
compatibility, kernel export coverage, contiguous-memory behavior, and graphics
bring-up.

## How CXBX Works

CXBX is an HLE emulator:

1. It loads an Xbox executable (`.xbe`).
2. It maps the guest image and prepares a kernel thunk table.
3. It identifies XDK library functions with OOVPA signatures.
4. It patches located guest functions to jump to host implementations.
5. Guest x86 code runs natively on the host CPU.

This makes most failures API-boundary failures rather than CPU interpreter
failures. Typical debugging targets are missing XDK signatures, wrong HLE
implementations, unimplemented kernel ordinals, FS-segment state, and GPU MMIO
state.

## Running titles safely

Run only trusted XBEs and use a standard Windows account. Guest x86 code runs
with the user's permissions. The Windows job controls process lifetime and
does not sandbox guest code or restrict access to host files. See the
[trust model](docs/explanation/trust-model.md) before launching a title.

## Getting Started

### Prerequisites

- **clang/LLVM** (clang, lld, llvm-lib) — the primary toolchain.
  On Windows, install via `scoop install llvm` or download from llvm.org.
- **Meson ≥ 1.11** and **Ninja** — `pip install meson ninja` or
  `scoop install meson ninja`.
- **CMake** to configure the pinned static SDL3 library through Meson.
- A C++23-capable compiler and Windows SDK for the NodalKit launcher. Emulator
  and launcher workflow code retain the C++20 baseline.
- **Python 3.15+** with **uv** for the conformance-suite and OOVPA tooling:
  `pip install uv`.
- **just** (command runner) — optional but recommended:
  `scoop install just`.
- **The Xbox XDK** (only needed for building conformance probes against the
  original SDK libraries). Use a legally obtained SDK installation configured
  locally.

### One-time setup

The emulator is 32-bit x86 and must be configured with the provided cross
file. `build-min` is the canonical build directory used by the `justfile`,
the conformance runner, and the docs:

```powershell
just init          # uv sync --dev  (Python tooling)
meson setup build-min --cross-file cross/i686-windows-clang.ini --buildtype debugoptimized
```

The first Windows setup needs Git and network access to fetch the
[pinned Meson subprojects](docs/reference/dependencies.md).
The optimized debug build retains symbols while keeping CPU-based emulation
paths usable. To update an existing unoptimized build directory, run
`meson configure build-min -Dbuildtype=debugoptimized` once.

### Build

```powershell
just build                  # meson compile -C build-min
```

Build options (set with `-D<option>=<value>` at setup time or via
`meson configure`):

- `build_xiso` (default `true`) — the `xiso` disc-image host tool. It has no
  emulator dependencies, so it can also be built in a plain native directory:
  `meson setup build-xiso` (no cross file) then `meson compile -C build-xiso`.
- `build_xusb` (default `false`) — the legacy open-xdk xusb OHCI stack.

### Run an Xbox title

Choose **Open game…** in the launcher or pass an XBE or original Xbox ISO
to `--run`. [Xbox disc images](docs/reference/launcher.md#xbox-disc-images)
open directly, with game files cached on demand.

```powershell
meson devenv -C build-min cxbx --run "path/to/default.xbe" --log "C:/logs/session-output.txt"
meson devenv -C build-min cxbx --run "path/to/game.iso" --log "C:/logs/disc-output.txt"
```

Use an existing log directory and an absolute `--log` path. The guest resolves
relative paths from its working directory.

Rendering needs a Vulkan 1.3 driver. Without one the emulator still runs the
title, reports `VULKAN| presenter bring-up failed`, and presents nothing.

## Development Workflow

```powershell
just --list   # all recipes
just format   # clang-format (src/ include/ tests/) + ruff format (tools/xtest)
just lint     # clang-tidy (src/ tests/) + ruff check + mypy (tools/xtest)
just build    # meson compile -C build-min
```

Format and lint already scope `src/*`, so the `xiso` tool and any new code
under `src/` are covered automatically. Python tooling is managed with `uv`
(`uv sync --dev`, run once by `just init`).

### Portable host tests on Linux

Linux builds cover guest thread state, dispatcher waits, synchronization handles,
virtual memory, kernel stacks, memory-range checks, audio and video conversion,
software playback buffers, voice settings, notification timing, stream
lifetimes, device requests, exception reporting, guest storage, launcher
preferences, controller input, USB reports, loopback sockets, AC97 DMA,
PCI, NV2A state, shader translation and presentation. Use a host with
4 KiB pages, C and C++20 compilers, Meson 1.11 or newer, and Ninja.
The full emulator runs on Windows x86. Linux and 64-bit Windows can also
run small Xbox probes with the experimental translated runner.
See the [cross-platform porting plan](docs/explanation/portability.md).

```sh
meson setup build-linux
meson test -C build-linux --print-errorlogs
```

Linux builds prefer SDL3 3.2 or newer from pkg-config. If unavailable, Meson
tries to build [SDL 3.4.22](subprojects/sdl3.wrap) from source using CMake.
Pass `--force-fallback-for=sdl3` to use the wrap even with SDL3 installed.
Use `-Dsdl_input=enabled` to require SDL3 and run the virtual gamepad tests,
or `-Dsdl_input=disabled` to skip SDL3 and its download.
The native Windows emulator continues to use XInput.

### Translated XBE runner

Use a separate x86-64 build with Unicorn 2.1.4 or newer. This runner executes
32-bit Xbox code on Windows and Linux without the native launcher or `Cxbx.dll`.
It targets probes and does not yet support general game startup.

**Windows x64** requires Clang, Meson 1.11 or newer, Ninja and Python 3.
Put `clang` and `ld.lld` on PATH to assemble the fixtures. The Windows x64
Unicorn wheel includes the C headers and library. From PowerShell in the
repository root, use a 64-bit Python environment and run

```powershell
$env:CC = 'clang'
$env:CXX = 'clang++'
uv pip install --target build-guest-sdk --only-binary=:all: --no-deps unicorn==2.1.4
meson setup build-win64-guest -Dportable_guest=enabled -Dunicorn_root=build-guest-sdk/unicorn
meson compile -C build-win64-guest
meson test -C build-win64-guest --print-errorlogs
.\build-win64-guest\src\cxbx\cxbx-portable.exe .\build-win64-guest\tests\portable\storage.xbe --data build-win64-guest\title-data --capture build-win64-guest\frame.bmp --repeat
```

The Windows runner defaults to headless operation. To enable SDL3, add
`-Dsdl_input=enabled -Dcmake_prefix_path=D:/sdk/SDL3-x64` to setup, using
the installation prefix of a 64-bit static SDL3 SDK with CMake package files.

**Linux x86-64** uses Unicorn from pkg-config by default. GNU binutils and
Python 3 build and run the same
[self-checking XBEs](tests/portable). They cover storage, NV2A drawing, scanout, thread
startup, TLS, exceptions, clocks, memory mappings, device transfers,
interrupt handlers, timers, asynchronous file completion, page protection
and warm reboot persistence.

```sh
meson setup build-guest -Dportable_guest=enabled
meson test -C build-guest --suite guest --print-errorlogs
build-guest/src/cxbx/cxbx-portable build-guest/tests/portable/storage.xbe \
    --data build-guest/title-data --capture build-guest/frame.bmp --repeat
```

Each run should print `PASS portable storage and scanout`. The `--repeat`
flag runs the guest twice in one process. With SDL3 available, `--window`
displays the guest framebuffer and `--audio` plays AC97 PCM output. Set
`SDL_RENDER_DRIVER=vulkan` to request Vulkan presentation. Headless frame
and raw stereo capture work without SDL3. To exercise the controller and
audio paths with known input on Linux, run

```sh
CXBX_USB_CONNECT=1 CXBX_INPUT_STATE=0x34,42 \
    build-guest/src/cxbx/cxbx-portable build-guest/tests/portable/devices.xbe \
    --data build-guest/title-data --pcm build-guest/samples.raw --repeat
```

The graphics fixture submits a clear and an inline triangle through PFIFO
and verifies the entire captured frame. The portable runner draws on the CPU.
SDL3 can present the result through Vulkan or another available driver.
The runner also handles selected XDK Direct3D calls. See the
[portability notes](docs/explanation/portability.md#guest-services) for supported versions.

To compare prebuilt conformance XBEs with the Windows text and image baselines,
run the following from the repository root with Python 3.11 or newer.

```sh
python3 tools/xtest/portable.py build-guest/src/cxbx/cxbx-portable \
    smoke xdk_smoke fileio_segments kernel_object_lifetime kernel_wait_multiple nv2a_pfifo \
    nv2a_raster nv2a_texture gfx_present d3d_state d3d_debug d3d_perf
```

Omit the probe names to check every built XBE. Pass `--jobs 4` before the
runner path to run four isolated probes at a time. The command returns a
nonzero status for unsupported probes, missing baselines or differences.
It uses `--overlay` to redirect guest drive D writes into a temporary
directory and verifies that the trace matches the debug output.

Use trusted probes and a dedicated data directory. The
[runner limits](docs/explanation/portability.md#translated-guest-execution)
exclude general game startup.

## Conformance Suite

The suite under `tests/suite/` builds small self-checking Xbox executables and
runs them against an emulator. Each probe emits deterministic trace output and
PASS/FAIL checks.

```powershell
uv run python tools/xtest/xtest.py list
uv run python tools/xtest/xtest.py run --emulator cxbx
uv run python tools/xtest/xtest.py run --emulator cxbx --probe cpu_flags
uv run python tools/xtest/xtest.py run --emulator cxbx --probe cpu_flags --update-golden
```

The suite is emulator-agnostic; custom targets can be launched with:

```powershell
uv run python tools/xtest/xtest.py run --emulator custom --cmd "myemu --run {xbe} --dvd {rundir}"
```

Use the tracked `tools/config.toml.example` as the reference for local runner
settings such as the toolchain and emulator paths. Goldens live in
`tests/suite/golden/cxbx/`.

Current probe areas include:

- CPU flags and native x86 behavior
- memory allocation and read/write checks
- FATX-style file I/O through `D:`
- kernel HLE coverage and unimplemented-export trapping
- framebuffer availability checks
- NV2A PMC, interrupt, RAMIN, PFIFO, and PGRAPH method paths

## Debugging

Prefer file-based logging for reproducible runs:

```powershell
$env:CXBX_LOG_FILE = "session-output.txt"
```

Important trace channels:

- `Emu (0x<tid>): ...` for general emulator/runtime logs.
- `EmuFS (0x<tid>): ...` for FS-segment swaps.
- `KTRACE| ...` for kernel-thunk diagnostics.
- `NV2A| ...` for GPU MMIO/PFIFO/PGRAPH/RAMIN traces.
- `VULKAN| ...` for the Vulkan backend's bring-up, presentation, and failures.
- `XT| ...` for structured conformance-probe output.

The debug workflow is built around identifying whether a failure is an OOVPA
signature miss, a wrong wrapper patch, an unimplemented kernel export, an FS
swap imbalance, or an NV2A register/model divergence.

For the full debug trace (HLE patch addresses, every located function), build
a `_DEBUG_TRACE` variant:

```powershell
meson setup build-review --cross-file cross/i686-windows-clang.ini
meson configure build-review "-Dcpp_args=['-D_DEBUG_TRACE']" "-Dc_args=['-D_DEBUG_TRACE']"
meson compile -C build-review
meson devenv -C build-review cxbx --run "path/to/default.xbe" --log "session-output.txt"
```

The log then contains lines like:

```
Emu (0x7C48): 0x00194960 -> EmuIDirect3DDevice8_SetRenderTarget
```

## Authoring OOVPA HLE Signatures

When an Xbox title calls an XDK function that cxbx doesn't yet patch, you add
an OOVPA (Ordered Offset Value Pair Array) signature that locates the function
in the guest image, and route it to a host `Emu*` wrapper. The workflow:

1. **Find the function in the relevant XDK library** and generate + verify a
   signature:

   ```powershell
   python tools/oovpa/gen_oovpa.py \
     --lib "path/to/sdk-library" \
     --func "_D3DDevice_SetRenderTarget@8=IDirect3DDevice8_SetRenderTarget_1_0_4627" \
     --verify-one "path/to/default.xbe" \
     --verify "path/to/xbe-corpus/*/default.xbe" \
     --pairs 8
   ```

   The signature must match **exactly once** in images that contain the
   function and **never more than once** anywhere. The tool reports `OK` /
   `FAIL` per image.

2. **Add the OOVPA definition + registration entry** to the appropriate
   version-specific `.inl` file (e.g. `src/cxbx/src/hle/dispatch/D3D8.1.0.4627.inl`),
   routed to an existing or new `Emu*` wrapper in `d3d8_emulation.cpp` /
   `include/.../d3d8_emulation.h`.

3. **Verify the patch address** — build a `_DEBUG_TRACE` variant and confirm
   the patch lands at the address reported by an independent symbol or
   disassembly tool. If both tools agree on the address, the signature is
   correct.

4. **Add or update a conformance probe** so the behavior is regression-locked
   (see `tests/suite/probes/d3d_state/` for the pattern).

## The `xiso` Tool (Xbox disc images)

`xiso` is a first-party C++20 host tool for listing, extracting, creating,
inspecting, and verifying Xbox GDF/XDFS disc images. It builds by default in
any build directory (see [Build](#build)):

```powershell
meson devenv -C build-min xiso -l "game.iso"                 # list
meson devenv -C build-min xiso -x -d destination "game.iso"  # extract
meson devenv -C build-min xiso -c source_dir output.iso      # create
meson devenv -C build-min xiso -i "game.iso"                 # header info
meson devenv -C build-min xiso -V "game.iso"                 # verify
```

## Repository Layout

```text
docs/                        Project documentation, reference notes, screenshots, branding
Resource/                    Win32 resources, icons, bitmaps, menus, dialogs
cross/                       Meson cross files
include/cxbx/include/        CXBX public/internal headers
include/open-xdk/include/    Bundled open-xdk headers
src/cxbx/                    Emulator launcher, core, and HLE runtime
src/open-xdk/src/            Bundled open-xdk support libraries
src/xiso/                    xiso disc-image host tool
subprojects/                 Meson wraps and build definitions for external dependencies
tests/                       Test assets and XBE probes
tools/oovpa/                 OOVPA signature generator
tools/xtest/                 Conformance-suite runner
```

## Documentation

The [documentation index](docs/README.md) organizes the docs by reader need:

- [Tutorials](docs/tutorials/README.md) - learn through a guided exercise.
- [How-to guides](docs/how-to/README.md) - build, launch, test, and debug.
- [Reference](docs/reference/README.md) - settings, formats, supported behavior,
  and recorded compatibility.
- [Explanation](docs/explanation/README.md) - architecture and design rationale.
- [Historical records](docs/reference/history/README.md) - original releases,
  task lists, and implementation experiments.
- [tests/suite/README.md](tests/suite/README.md) - conformance suite guide.
- [tools/xtest/README.md](tools/xtest/README.md) - probe runner usage.

## Contributing

Good contributions are narrow, testable, and preserve the current Meson build.
For each emulation fix, include a focused regression test and verify at least
one previously working scene in a different game. Record the failure before
the fix, the expected result afterwards, and what stayed unchanged in the
control. The [cross-game regression guide](docs/how-to/compare-title-runs.md#check-an-emulation-fix-in-one-session)
shows how to run these checks together. Keep game files and private logs local.

Before submitting changes:

```powershell
just format
just lint
meson compile -C build-min
```

If a build or test cannot be run on your host, call that out with the reason and
the target/toolchain you used.

## Legal

CXBX is licensed under the GNU General Public License version 2 or later. See
[LICENSE](LICENSE).

This project does not include Xbox BIOS images, retail game data, or console
firmware. It does include legacy compatibility material such as DirectX headers
and import libraries; review the tree before redistributing binaries or bundles.
Use only software and game dumps that you are legally allowed to use. CXBX is
not affiliated with Microsoft.
