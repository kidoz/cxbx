project('volk', 'c', version : '1.4.350', license : 'MIT', default_options : ['c_std=c17'])

vulkan_headers_dep = subproject('vulkan-headers').get_variable('vulkan_headers_dep')

volk = static_library(
  'cxbx_volk',
  'volk.c',
  dependencies : vulkan_headers_dep,
  c_args : ['-DVK_USE_PLATFORM_WIN32_KHR'],
)

volk_dep = declare_dependency(
  link_with : volk,
  include_directories : include_directories('.'),
  dependencies : vulkan_headers_dep,
  compile_args : ['-DVK_NO_PROTOTYPES='],
)
