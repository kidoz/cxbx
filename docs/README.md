# CXBX documentation

Choose a starting point based on what you need to do. These docs follow
[Diátaxis](https://diataxis.fr/): lessons, task guides, technical reference,
and explanations each have their own place.

| Your need | Section | First page |
|---|---|---|
| Learn through a guided exercise | [Tutorials](tutorials/README.md) | [Explore a conformance probe](tutorials/explore-conformance.md) |
| Build, launch, test, or diagnose something | [How-to guides](how-to/README.md) | [Build CXBX](how-to/build.md) |
| Look up settings, formats, contracts, or recorded results | [Reference](reference/README.md) | [Launcher reference](reference/launcher.md) |
| Understand architecture and design decisions | [Explanation](explanation/README.md) | [Launcher architecture](explanation/launcher.md) |

New contributors can begin with [Explore a conformance probe](tutorials/explore-conformance.md),
then [build CXBX](how-to/build.md). For title bring-up, start with
[Collect and narrow down a title failure](how-to/debug-title.md).

For a graphics regression, [capture an NV2A frame](how-to/capture-nv2a.md),
[compare the baseline and candidate](how-to/compare-nv2a-captures.md), and
[inspect offline state and pixels](how-to/inspect-nv2a-capture.md).
The [capture reference](reference/nv2a-capture.md) defines the format and replay
contracts; [title-debugging design](explanation/title-debugging.md) explains
why the evidence is collected. The [Vulkan host backend](explanation/vulkan-backend.md)
explains how Direct3D HLE calls become presented frames.

## Project records and assets

- [Historical records](reference/history/README.md): release history, old task
  lists, implementation experiments, and acknowledgements.
- [Screenshots](screenshots/) and [branding assets and usage](branding/README.md).
- [Project overview](../README.md).

## Contributing documentation

Follow [Write and organize documentation](how-to/write-documentation.md) when
adding a page or splitting a page that serves several reader needs.
