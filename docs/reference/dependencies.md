# Dependency inventory and updates

[Reference](README.md)

The build uses [Meson](../../meson.build). The [CXBX targets](../../src/cxbx/meson.build)
define which dependencies reach the launcher, runtime DLL and host tests.

| Component | Source and version | Consumer and update boundary |
|---|---|---|
| RtAudio | [Git wrap](../../subprojects/rtaudio.wrap), [d43b60e5](https://github.com/thestk/rtaudio/commit/d43b60e5eb61a518294a2453b19c8f55629c108a), MIT-like | The runtime uses a static WASAPI build for DirectSound HLE and MCPX output. Ship the [license notice](https://github.com/thestk/rtaudio/blob/d43b60e5eb61a518294a2453b19c8f55629c108a/LICENSE) with the runtime. |
| Unicorn | System package or SDK, 2.1.4 or newer | The [translated runner](../../README.md#translated-xbe-runner) uses the C API for x86 execution on Linux and Windows x64. The Windows Python wheel includes the SDK. |
| SDL3 | [Source wrap](../../subprojects/sdl3.wrap), 3.4.22, [zlib](https://github.com/libsdl-org/SDL/blob/release-3.4.22/LICENSE.txt) | Linux gamepads and the optional guest window prefer system SDL3 3.2 or newer. [Windows gamepads](../explanation/portability.md#input-and-display) can opt into a static SDL3 SDK with CMake package files. Match the target architecture (x86 for the native runtime, x64 for the translated runner). The [CMake patch](../../subprojects/packagefiles/sdl3-library-only.diff) skips SDL's tests and install rules and supports headless builds. |
| NodalKit | [Git wrap](../../subprojects/nodalkit.wrap), 0.9.0, MIT | Launcher presentation only. Keep the immutable revision and [library-only patch](../../subprojects/packagefiles/nodalkit-library-only.diff) together. |
| Vulkan headers | [Khronos 1.4.350](../../subprojects/vulkan-headers.wrap), Apache-2.0 and MIT | Private to volk and the Vulkan renderer. Update together with volk. |
| volk | [1.4.350](../../subprojects/volk.wrap), MIT | Loads `vulkan-1.dll` at runtime. The i686 emulator and x64 validation runner share the [renderer target](../../src/cxbx/src/hle/d3d8/vulkan/meson.build). |
| Vulkan Memory Allocator | [3.4.0](../../subprojects/vma.wrap), MIT | Optional header-only subproject with the same Vulkan headers. No current target needs it. |
| OpenXDK | [Bundled sources](../../src/open-xdk) | Kernel declarations and support libraries follow the repository revision. Keep xusb optional and the standalone glibc tree excluded. |
| Legacy DirectX SDK | [Local 8.1 wrap](../../subprojects/dxsdk.wrap) | Legacy Direct3D 8, DirectInput, DirectSound and DirectDraw declarations. Preserve the original notices and review redistribution terms before replacing material. |
| Windows SDK, MSVC libraries and GPU driver | Host installation | Verify the i686 compiler and linker against the installed headers. Vulkan rendering requires a compatible runtime and driver. |
| LLVM | [CI wrap](../../subprojects/llvm-ci.wrap), 23.1.7 | Windows quality builds and native x64 AddressSanitizer. Developers can use an installed compatible LLVM. |
| Python tooling | [Project manifest](../../pyproject.toml) and [lockfile](../../uv.lock) | Python 3.15+, Ruff and mypy. The [quality workflow](../../.github/workflows/quality.yml) pins Meson, uv and actions. Ninja comes from the build environment. |
| Probe toolchains | [Suite guide](../../tests/suite/README.md) and [optional MSYS2 Make wrap](../../subprojects/msys2-make.wrap), 4.4.1-3 | nxdk and XDK probes use separately configured SDKs. MSYS2 Make requires the existing MSYS2 runtime. |
| GitHub Actions | [Quality](../../.github/workflows/quality.yml) and [conformance](../../.github/workflows/conformance.yml) workflows | Use full upstream commit IDs with version comments. Conformance uses a self-hosted Windows runner. |

Meson resolves the pinned sources under `subprojects/`.
Keep local build definitions in [packagefiles](../../subprojects/packagefiles).
The [DirectX 8.1 archive](../../subprojects/packagefiles/dxsdk-8.1.tar.xz)
preserves all 153 files from the repository snapshot at `0227f33f`, including
the correction to `dxfile.h`. Meson extracts it locally without network access.

To fetch VMA separately, run `meson subprojects download vma vulkan-headers`.
A future consumer can use `subproject('vma').get_variable('vma_dep')` and
define `VMA_IMPLEMENTATION` in exactly one translation unit.

## Updating a component

1. Identify the owner and affected targets. Verify the upstream release,
   license, notices and advisories for the exact revision. Record the old
   and new revisions and any transitive changes in the review.
2. Use a Meson wrap for a new native dependency. Pin a commit or verify a
   release archive by SHA-256. Keep patches in the source tree. For a Python
   change, regenerate the lockfile with uv and review the complete delta.
3. Exercise a clean download and configure, then build i686 and run host
   tests. Run UI tests for launcher changes, GPU scenarios and validation
   for graphics, and relevant guest probes for ABI changes. For compiler
   updates also run the separate native x64 ASan lane and check both
   workflow tool paths.
4. Keep toolchain and application upgrades independently reversible.
   Restore the previous pin, patches and lockfile together on a regression.
   Verify the restored build in a fresh directory.

The sanitizer lane checks a subset of production components. Its runtime
self-check must pass. Keep the hosted job advisory until repeatable hosted
runs establish that the toolchain works. An x64 run cannot validate i686
guest execution or the fixed-address memory layout.
