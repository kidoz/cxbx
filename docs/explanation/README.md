# Explanation

[Documentation](../README.md)

Understand the reasoning behind the emulator's structure and subsystem boundaries.

- [Development and OpenXDK](development.md): build and source-layout background.
- [Cross-platform porting plan](portability.md) covers shared code, host adapters and translated guest execution on Linux and Windows x64.
- [Trust model](trust-model.md)
- [Launcher architecture](launcher.md): GUI, runtime, and rendering ownership.
- [Vulkan host backend](vulkan-backend.md): how Direct3D HLE calls become
  presented frames, what the emulator-owned device and the backend each
  own, and the current rendering limits.
- [Direct3D resources](direct3d.md): historical HLE resource-pointer strategies.
- [Input](input.md): shared configuration and controller connection lifetimes.
- [LTCG D3D8](ltcg-d3d8.md): historical findings about the limits of API interception.
- [XACT HLE design](xact-hle.md): complete engine lifecycles, audio ownership,
  and evidence needed to extend support.
- [XMV architecture](xmv-architecture.md): native decode boundaries and evidence
  needed before replacing them.
- [Title-debugging design](title-debugging.md): evidence collection, replay
  rationale, and future tooling.
- [Tracing a wait back to its signal](wait-tracing.md) examines a controlled
  failure and shows how to locate the first changed operation.

For exact contracts, use [reference](../reference/README.md); to perform a task,
use the [how-to guides](../how-to/README.md).
