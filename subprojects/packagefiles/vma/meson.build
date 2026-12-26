project('vma', version : '3.4.0', license : 'MIT')

vma_dep = declare_dependency(
  include_directories : include_directories('include', is_system : true),
  dependencies : subproject('vulkan-headers').get_variable('vulkan_headers_dep'),
)
