# NVIDIA Vulkan support and debugging

[Vulkan host backend](vulkan-backend.md) · [Title runner](../reference/title-run.md)

CXBX uses the same Vulkan 1.3 renderer on NVIDIA and other vendors. The
only NVIDIA device extension CXBX requests is the optional diagnostic
checkpoint extension. Guest NV2A emulation and host NVIDIA driver support
are separate. The launcher also has its own graphics device.

## Find the failing command

Start a short run with the same executable, input and graphics settings as
the failing run. Replace the path with the title under investigation.

```powershell
python tools/run_title.py "path\to\default.xbe" --seconds 30 --isolated-data --env CXBX_VK_DIAGNOSTICS=1
```

1. In the resulting `run.log`, find `VULKAN| selected=`, `process_bits=`,
   `diagnostics=`, `depth=` and `device ready`. Check the driver, queue,
   depth format, actual present mode and enabled workarounds. An
   `advertised` line only records what the driver offered. Look for
   `nv_checkpoints_active=1` to confirm that both checkpoint commands loaded.
2. Find the first `VULKAN| failure` or validation error. The operation and
   numeric Vulkan result identify where the host observed the problem.
   The last eight `source=cpu` entries show recently recorded commands,
   newest first. They can include work that never reached the queue.
3. After `VK_ERROR_DEVICE_LOST`, compare `source=gpu` entries across pipeline
   stages. Each marker tells you which command the GPU reached at that stage.
   A marker before a draw does not prove that draw completed or caused the
   failure. The collector retains 4,096 marker identities and prints
   `op=unknown` for missing or overwritten entries. It reads up to 32 GPU
   entries and prints the available count. A hang or abrupt process exit can
   prevent the driver from reporting device loss.
4. For a repeatable problem, use a draw marker's one-based batch and draw
   numbers on a second run. For example, this selects draw 2 in batch 1200.

```powershell
python tools/run_title.py "path\to\default.xbe" --seconds 30 --isolated-data --env CXBX_VK_DIAGNOSTICS=1 --env CXBX_VK_TRACE_DRAW=1200:2
```

Match `VKDRAW| batch` and `ordinal` to the checkpoint or to the
`Batch 1200` and `draw 2` labels in a capture. The older `draw=` field in
`VKDRAW|` is zero-based. `rt=-1` means the main target. Other values are
temporary render-target slots. `indices` and `base` identify indexed draws.
`VKVTX|` samples the supplied vertex span in memory order. The index buffer
can reference these vertices in a different order.

For missing geometry without device loss, inspect the sampled `submit` lines
for the path, draw counts, and how often the renderer closed dynamic rendering
to order attachment writes. The log samples batches 1–8, every 120th batch
and the selected batch. Readbacks and staging growth can cause many
submissions in one displayed frame. Batch numbers can change across runs.
Standalone transfers and external scanout use batch zero.

The selector also works alone. It adds no GPU wait or depth readback.
`CXBX_VK_DRAW_TRACE=1` captures the first eight draws of **every** batch
and enables extra synchronization and depth inspection. Run it separately
when investigating timing. For API misuse add `--env CXBX_VULKAN_VALIDATE=1`
and verify `Khronos validation active`. Use a matching architecture for the
[validation layer](vulkan-backend.md#diagnostics). These are renderer log
messages. The binary host trace format is unchanged.

## What the backend uses

[NVIDIA's Vulkan driver support list](https://developer.nvidia.com/vulkan-driver)
includes the RTX 5070 Ti and describes Vulkan 1.4 support for Blackwell,
Ada Lovelace, Ampere and Turing. CXBX checks the device at runtime. A GPU
family or driver version alone cannot establish what an i686 process sees.

| Area | Behavior in CXBX |
| --- | --- |
| Device selection | [vulkan_backend.cpp](../../src/cxbx/src/hle/d3d8/vulkan/vulkan_backend.cpp) checks Vulkan 1.3, [dynamic rendering](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceVulkan13Features.html), `VK_KHR_swapchain` and a graphics queue that can present to the Win32 surface. It prefers a qualifying discrete GPU. Large points are optional. |
| Depth and textures | [vulkan_renderer.cpp](../../src/cxbx/src/hle/d3d8/vulkan/vulkan_renderer.cpp) prefers D32 float with stencil when attachment, sampling and transfer support are available. It falls back to D24 with stencil. Texture uploads close active rendering before recording transfers. |
| Draw ordering | On NVIDIA the renderer separates opaque RGB-only depth writes, opaque NV2A strips with RGBA and LEQUAL depth writes, and depth-clamped, read-only LEQUAL draws on the main target. The supersampled-target rule applies across vendors. The submit log counts each case separately. |
| Labels and validation | [VK_EXT_debug_utils](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_debug_utils.html) supplies object names, labels and the validation callback. Labels work independently of layer installation. For labels alone use `CXBX_D3D_PERF_MARKERS=1`. |
| Checkpoints | [VK_NV_device_diagnostic_checkpoints](https://docs.vulkan.org/refpages/latest/refpages/source/VK_NV_device_diagnostic_checkpoints.html) attaches opaque IDs to commands when requested and available. [vulkan_diagnostics.cpp](../../src/cxbx/src/hle/d3d8/vulkan/vulkan_diagnostics.cpp) queries the queue [only after device loss](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetQueueCheckpointDataNV.html). CPU history works without the extension. |
| Other diagnostics | [VK_NV_device_diagnostics_config](https://docs.vulkan.org/refpages/latest/refpages/source/VK_NV_device_diagnostics_config.html) configures Nsight Aftermath. [VK_KHR_device_fault](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_device_fault.html) and `VK_EXT_device_fault` offer separate fault reports. CXBX does not enable these or write a vendor crash dump. |
| Presentation | The presenter uses FIFO or requested mailbox when available. It does not enable [NVIDIA Reflex latency controls](https://docs.vulkan.org/refpages/latest/refpages/source/VK_NV_low_latency2.html). |

Forza Motorsport draws its sky in several strips just beyond the far
plane. On an RTX 5070 Ti, some frames retained the gray clear color even
when the game submitted identical vertices. Ending the rendering instance
only at the start or end of the group still allowed flashes. The renderer
now separates each affected draw, keeping the depth test, color and depth
attachments, and queue submission intact. The `clamped_depth_splits`
counter records these boundaries.

In Baldur's Gate Dark Alliance the same adapter intermittently left black
patches where the tavern floor and pillars should appear. Parts of the
player model could disappear too. The affected draws are unblended
triangle strips with a scissor, all four color channels enabled, LEQUAL
depth testing and depth writes. Characters also use alpha testing. The renderer
ends dynamic rendering between these draws on the main target. Check
`strip_depth_splits` in the submit log and inspect several frames during
the camera pan. A single frame can look correct even without the workaround.

## Measured extension inventory

Windows, GeForce RTX 5070 Ti (`10DE:2C05`), driver 621.47, device Vulkan
1.4.357, queue family 0. The i686 renderer saw **52** NVIDIA device
extensions. The x64 renderer saw **62**. Both reported checkpoint revision
2, active labels and checkpoints, large points, and D32 float with stencil.
The loader also exposed the instance extension
`VK_NV_external_memory_capabilities`. This is a snapshot of one machine.
Use the `advertised` lines for the exact extension names and revisions on
another system.

The following table omits the `VK_NV_` prefix except for `VK_NVX_` names.
Only the last row was exclusive to the x64 process in this comparison.

| Group | Advertised device extensions |
| --- | --- |
| Diagnostics and display | `device_diagnostic_checkpoints`, `device_diagnostics_config`, `acquire_winrt_display`, `low_latency`, `low_latency2`, `present_metering` |
| Rasterization and views | `clip_space_w_scaling`, `corner_sampled_image`, `coverage_reduction_mode`, `fill_rectangle`, `fragment_coverage_to_color`, `fragment_shading_rate_enums`, `framebuffer_mixed_samples`, `inherited_viewport_scissor`, `linear_color_attachment`, `representative_fragment_test`, `sample_mask_override_coverage`, `scissor_exclusive`, `shading_rate_image`, `viewport_array2`, `viewport_swizzle`, `VK_NVX_multiview_per_view_attributes` |
| Shaders and compute | `compute_occupancy_priority`, `compute_shader_derivatives`, `cooperative_matrix`, `cooperative_matrix2`, `cooperative_matrix_decode_vector`, `cooperative_vector`, `fragment_shader_barycentric`, `geometry_shader_passthrough`, `mesh_shader`, `push_constant_bank`, `raw_access_chains`, `shader_atomic_float16_vector`, `shader_image_footprint`, `shader_sm_builtins`, `shader_subgroup_partitioned` |
| Commands, resources and interop | `copy_memory_indirect`, `dedicated_allocation`, `dedicated_allocation_image_aliasing`, `descriptor_pool_overallocation`, `device_generated_commands`, `device_generated_commands_compute`, `disk_cache_utils`, `extended_sparse_address_space`, `external_compute_queue`, `external_memory`, `external_memory_win32`, `memory_decompression`, `win32_keyed_mutex` |
| Driver internals | `internal_handle`, `internal_nvpresent` |
| Additional x64 extensions | `cluster_acceleration_structure`, `cuda_kernel_launch`, `optical_flow`, `partitioned_acceleration_structure`, `ray_tracing`, `ray_tracing_invocation_reorder`, `ray_tracing_linear_swept_spheres`, `ray_tracing_motion_blur`, `VK_NVX_binary_import`, `VK_NVX_image_view_handle` |
