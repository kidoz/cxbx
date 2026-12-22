# Vulkan Memory Allocator 3.4.0 (vendored)

This single-header GPU memory allocator is reserved for texture and image
allocation in the native Vulkan host backend. The repository pins its
version alongside volk. No build target currently compiles it.

- Source: https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
- Tag: `v3.4.0` (fetched 2026-09-06)
- Files: `include/vk_mem_alloc.h` (unmodified), `LICENSE.txt` (MIT)
- When wired in, it must be compiled from exactly one translation unit with
  `VMA_IMPLEMENTATION` defined, and it requires the Khronos Vulkan headers on
  the include path.
