# Keep volk and its Vulkan headers private to the renderer in both builds.
cxbx_hle_d3d8_vulkan = static_library(
  'cxbx_hle_d3d8_vulkan',
  'vulkan_backend.cpp',
  'vulkan_diagnostics.cpp',
  'vulkan_renderer.cpp',
  'draw_resources.cpp',
  'texture_copy.cpp',
  dependencies : subproject('volk').get_variable('volk_dep'),
)

cxbx_hle_d3d8_vulkan_dep = declare_dependency(
  link_whole : cxbx_hle_d3d8_vulkan,
)
