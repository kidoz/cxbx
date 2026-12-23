# Dependency inventory and updates

[Reference](README.md)

The build uses [Meson](../../meson.build). The [CXBX targets](../../src/cxbx/meson.build)
define which dependencies reach the launcher, runtime DLL and host tests.

| Component | Source and version | Consumer and update boundary |
|---|---|---|
| NodalKit | [Git wrap](../../subprojects/nodalkit.wrap), 0.7.3, MIT | Launcher presentation only. Keep the immutable revision and [library-only patch](../../subprojects/packagefiles/nodalkit-library-only.diff) together. |
| Vulkan headers | [Khronos 1.4.350](../../third_party/vulkan-headers/1.4.350/README.md) | Vulkan backend and loader. Preserve upstream license files. |
| volk | [1.4.350](../../third_party/volk/1.4.350/README.md), MIT | Vulkan function loader. Check header compatibility and update both Meson and the standalone validation runner. |
| Vulkan Memory Allocator | [3.4.0](../../third_party/vma/3.4.0/README.md), MIT | Stored for future use. No target compiles it. |
| OpenXDK | [Bundled sources](../../src/open-xdk) | Kernel declarations and support libraries follow the repository revision. Keep xusb optional and the standalone glibc tree excluded. |
| Legacy DirectX SDK | [Bundled headers](../../3rdparty/dxsdk) | Legacy Win32 APIs and ABI declarations. Preserve the existing notices and review redistribution terms before replacing material. |
| Windows SDK, MSVC libraries and GPU driver | Host installation | Verify the i686 compiler and linker against the installed headers. Vulkan rendering requires a compatible runtime and driver. |
| LLVM | [CI wrap](../../subprojects/llvm-ci.wrap), 23.1.7 | Windows quality builds and native x64 AddressSanitizer. Developers can use an installed compatible LLVM. |
| Python tooling | [Project manifest](../../pyproject.toml) and [lockfile](../../uv.lock) | Python 3.15+, Ruff and mypy. The [quality workflow](../../.github/workflows/quality.yml) pins Meson, uv and actions. Ninja comes from the build environment. |
| Probe toolchains | [Suite guide](../../tests/suite/README.md) and [optional MSYS2 Make wrap](../../subprojects/msys2-make.wrap), 4.4.1-3 | nxdk and XDK probes use separately configured SDKs. MSYS2 Make requires the existing MSYS2 runtime. |
| GitHub Actions | [Quality](../../.github/workflows/quality.yml) and [conformance](../../.github/workflows/conformance.yml) workflows | Use full upstream commit IDs with version comments. Conformance uses a self-hosted Windows runner. |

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
