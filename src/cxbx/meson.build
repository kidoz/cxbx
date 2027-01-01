cxbx_pcm = static_library(
  'cxbx_pcm',
  'src/core/pcm_converter.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_pcm_dep = declare_dependency(
  link_with : cxbx_pcm,
  include_directories : cxbx_public_inc,
)

cxbx_audio_mixer = static_library(
  'cxbx_audio_mixer',
  'src/core/audio_mixer.cpp',
  dependencies : cxbx_pcm_dep,
)
cxbx_audio_mixer_dep = declare_dependency(
  link_with : cxbx_audio_mixer,
  dependencies : cxbx_pcm_dep,
)

cxbx_xbox_adpcm = static_library(
  'cxbx_xbox_adpcm',
  'src/core/xbox_adpcm_decoder.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_xbox_adpcm_dep = declare_dependency(
  link_with : cxbx_xbox_adpcm,
  include_directories : cxbx_public_inc,
)

cxbx_yuy2 = static_library(
  'cxbx_yuy2',
  'src/core/yuy2_converter.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_yuy2_dep = declare_dependency(
  link_with : cxbx_yuy2,
  include_directories : cxbx_public_inc,
)

thread_dep = dependency('threads')
cxbx_audio_engine = static_library('cxbx_audio_engine', 'src/core/audio_engine.cpp',
  dependencies : [cxbx_audio_mixer_dep, thread_dep])
cxbx_audio_engine_dep = declare_dependency(link_with : cxbx_audio_engine,
  dependencies : [cxbx_audio_mixer_dep, thread_dep])
cxbx_sockets = static_library('cxbx_sockets', 'src/platform/host_sockets.cpp',
  include_directories : cxbx_public_inc)
cxbx_sockets_dep = declare_dependency(link_with : cxbx_sockets,
  include_directories : cxbx_public_inc, link_args : windows_host ? ['-lws2_32'] : [])
kernel_inc = include_directories('src/hle/kernel')
cxbx_thread_registry = static_library(
  'cxbx_thread_registry',
  'src/hle/kernel/guest_thread_registry.cpp',
  portable_host_only ? [] : ['src/platform/win32/native_thread.cpp'],
  include_directories : cxbx_public_inc,
  dependencies : thread_dep,
)
cxbx_thread_registry_dep = declare_dependency(
  link_with : cxbx_thread_registry,
  include_directories : [kernel_inc, cxbx_public_inc],
  dependencies : thread_dep,
)

page_backend = windows_host ? 'win32' : 'linux'
cxbx_virtual_memory = static_library(
  'cxbx_virtual_memory',
  'src/hle/kernel/page_reservation.cpp',
  'src/hle/kernel/guest_memory_range.cpp',
  'src/hle/kernel/image_section.cpp',
  'src/hle/kernel/system_memory.cpp',
  'src/platform/' + page_backend + '/host_pages.cpp',
  dependencies : thread_dep,
  include_directories : [cxbx_public_inc, kernel_inc],
)
cxbx_virtual_memory_dep = declare_dependency(
  link_with : cxbx_virtual_memory,
  include_directories : [cxbx_public_inc, kernel_inc],
  dependencies : thread_dep,
)

cxbx_dsound_voice_model = static_library(
  'cxbx_dsound_voice_model',
  'src/core/dsound_voice_model.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_dsound_voice_model_dep = declare_dependency(
  link_with : cxbx_dsound_voice_model,
  include_directories : cxbx_public_inc,
)

cxbx_software_audio = static_library(
  'cxbx_software_audio',
  'src/core/software_audio_buffer.cpp',
  dependencies : [cxbx_audio_mixer_dep, thread_dep],
  include_directories : cxbx_public_inc,
)

cxbx_audio_buffers_dep = declare_dependency(
  link_with : cxbx_software_audio,
  dependencies : [cxbx_audio_mixer_dep, thread_dep],
  include_directories : cxbx_public_inc,
)

# The APU uses the host's output sink and guest-memory reader at link time.
cxbx_apu_output = static_library(
  'cxbx_apu_output',
  'src/hle/audio/apu_output.cpp',
  dependencies : [cxbx_audio_buffers_dep, cxbx_xbox_adpcm_dep],
)
cxbx_apu_output_dep = declare_dependency(
  link_with : cxbx_apu_output,
  include_directories : include_directories('src/hle/audio'),
  dependencies : [cxbx_audio_buffers_dep, cxbx_xbox_adpcm_dep],
)

cxbx_console_settings = static_library(
  'cxbx_console_settings',
  'src/hw/console_settings.cpp',
  'src/hw/console_smbus.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_console_settings_dep = declare_dependency(
  link_with : cxbx_console_settings,
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_presentation = static_library(
  'cxbx_nv2a_presentation',
  'src/hle/runtime/nv2a_presentation.cpp',
  include_directories : cxbx_public_inc,
)
cxbx_nv2a_presentation_dep = declare_dependency(
  link_with : cxbx_nv2a_presentation,
  include_directories : [cxbx_public_inc, include_directories('src/hle/runtime')],
)

cxbx_guest_layout = static_library('cxbx_guest_layout', 'src/hle/kernel/guest_drive_layout.cpp')
cxbx_guest_layout_dep = declare_dependency(link_with : cxbx_guest_layout, include_directories : kernel_inc)

cxbx_launch_files = static_library('cxbx_launch_files', 'src/frontend/launch_files.cpp',
  'src/frontend/launcher_preferences.cpp', 'src/frontend/device_preferences.cpp',
  include_directories : cxbx_public_inc)
cxbx_launch_files_dep = declare_dependency(link_with : cxbx_launch_files,
  include_directories : [cxbx_public_inc, include_directories('src/frontend')])

cxbx_environment = static_library('cxbx_environment', 'src/platform/environment.cpp',
  include_directories : cxbx_public_inc)
cxbx_environment_dep = declare_dependency(link_with : cxbx_environment, include_directories : cxbx_public_inc)

cxbx_runtime_options = static_library('cxbx_runtime_options', 'src/hle/runtime/runtime_options.cpp',
  dependencies : cxbx_environment_dep,
  include_directories : cxbx_public_inc)
cxbx_runtime_options_dep = declare_dependency(link_with : cxbx_runtime_options,
  include_directories : [cxbx_public_inc, include_directories('src/hle/runtime')])

cxbx_portable_guest = static_library('cxbx_portable_guest',
  'src/portable/guest_image.cpp', 'src/portable/guest_files.cpp',
  include_directories : cxbx_public_inc, dependencies : cxbx_guest_layout_dep)
cxbx_portable_guest_dep = declare_dependency(link_with : cxbx_portable_guest,
  include_directories : [cxbx_public_inc, include_directories('src/portable')],
  dependencies : cxbx_guest_layout_dep)

gamepad_source = portable_host_only ? 'src/platform/null_gamepad.cpp' : 'src/win32/host_input.cpp'
gamepad_deps = [thread_dep]
have_sdl_input = false
if not portable_host_only and not build_host_asan
  # Native audio and optional gamepads share one static, target-architecture SDL.
  cmake = import('cmake')
  sdl_options = cmake.subproject_options()
  have_sdl_input = get_option('sdl_input').enabled()
  sdl_options.add_cmake_defines({
    'SDL_SHARED' : false, 'SDL_STATIC' : true, 'SDL_TEST_LIBRARY' : false,
    'SDL_VIDEO' : false, 'SDL_TRAY' : false, 'SDL_DIALOG' : false,
    'SDL_JOYSTICK' : have_sdl_input, 'SDL_HAPTIC' : have_sdl_input,
    'SDL_HIDAPI' : have_sdl_input, 'SDL_SENSOR' : have_sdl_input, 'SDL_POWER' : have_sdl_input,
    'CMAKE_C_COMPILER_TARGET' : 'i686-pc-windows-msvc',
    'CMAKE_CXX_COMPILER_TARGET' : 'i686-pc-windows-msvc',
  })
  sdl_options.append_compile_args('c', '-D_CRT_SECURE_NO_WARNINGS', '-D_CRT_NONSTDC_NO_WARNINGS')
  if not have_sdl_input
    # SDL_gamepad.c still sets its XInput mapping when joystick support is off.
    sdl_options.append_compile_args('c', '-Wno-error=unused-but-set-global')
  endif
  sdl_project = cmake.subproject('sdl3', options : sdl_options)
  sdl_dep = sdl_project.dependency('SDL3-static')
  sdl_input_dep = sdl_dep
elif not windows_host
  sdl_input_dep = dependency('sdl3', method : 'pkg-config', version : '>=3.2.0',
    required : get_option('sdl_input'), allow_fallback : true)
  have_sdl_input = sdl_input_dep.found()
elif get_option('sdl_input').enabled()
  # Use a target-architecture SDK. Static linking keeps the launcher and
  # its guest process independent of the host DLL search path.
  sdl_input_dep = dependency('SDL3', method : 'cmake', modules : ['SDL3::SDL3-static'],
    version : '>=3.2.0', static : true, allow_fallback : false)
  # Meson's CMake import omits SDL's private Win32 link libraries.
  foreach lib : ['winmm', 'imm32', 'version', 'setupapi', 'dinput8']
    gamepad_deps += meson.get_compiler('cpp').find_library(lib)
  endforeach
  have_sdl_input = true
endif
if have_sdl_input
  gamepad_source = 'src/platform/sdl/gamepad_backend.cpp'
  gamepad_deps += sdl_input_dep
endif
cxbx_host_input = static_library('cxbx_host_input', 'src/core/host_input.cpp', gamepad_source,
  include_directories : [cxbx_public_inc, include_directories('src')],
  dependencies : [gamepad_deps, cxbx_environment_dep])
cxbx_host_input_dep = declare_dependency(link_with : cxbx_host_input,
  include_directories : cxbx_public_inc, dependencies : gamepad_deps)

cxbx_xid_reports = static_library('cxbx_xid_reports', 'src/hle/input/xid_input_report.cpp',
  dependencies : cxbx_host_input_dep)
cxbx_xid_reports_dep = declare_dependency(link_with : cxbx_xid_reports,
  dependencies : cxbx_host_input_dep)

cxbx_nv2a_device = static_library(
  'cxbx_nv2a_device',
  'src/hw/nv2a/nv2a_device_state.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_device_dep = declare_dependency(
  link_with : cxbx_nv2a_device,
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_pfifo = static_library(
  'cxbx_nv2a_pfifo',
  'src/hw/nv2a/nv2a_pfifo.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_pfifo_dep = declare_dependency(
  link_with : cxbx_nv2a_pfifo,
  include_directories : cxbx_public_inc,
)

cxbx_pci = static_library(
  'cxbx_pci',
  'src/hw/pci/pci_config_space.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_pci_dep = declare_dependency(
  link_with : cxbx_pci,
  include_directories : cxbx_public_inc,
)

# All PGRAPH method/state decoders share identical compile settings (cxbx_public_inc
# only, no special args) and have no external-name collisions: helpers live in
# anonymous namespaces and each file exposes uniquely-named cxbx::nv2a::Apply*
# symbols. Compiling them as one archive keeps ownership explicit without
# fragmenting one logical subsystem across ten near-identical Meson targets;
# static-archive resolution still pulls only the referenced object per consumer.
cxbx_nv2a_pgraph_state = static_library(
  'cxbx_nv2a_pgraph_state',
  files(
    'src/hw/nv2a/nv2a_pgraph_surface.cpp',
    'src/hw/nv2a/nv2a_pgraph_render_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_combiner_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_draw_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_vertex_submission_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_texture_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_vertex_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_transform_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_semaphore_state.cpp',
    'src/hw/nv2a/nv2a_pgraph_flip_state.cpp',
  ),
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_pgraph_state_dep = declare_dependency(
  link_with : cxbx_nv2a_pgraph_state,
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_capture = static_library(
  'cxbx_nv2a_capture',
  'src/core/nv2a_capture.cpp',
  include_directories : cxbx_public_inc,
)

cxbx_nv2a_capture_dep = declare_dependency(
  link_with : cxbx_nv2a_capture,
  include_directories : cxbx_public_inc,
)

cxbx_vsh_private_inc = include_directories('src/hw/nv2a/vsh')

cxbx_vsh_components = static_library(
  'cxbx_vsh_components',
  files(
    'src/hw/nv2a/vsh/vsh_cpu_device_state.cpp',
    'src/hw/nv2a/vsh/vsh_shader_creation.cpp',
    'src/hw/nv2a/vsh/vsh_shader_registry.cpp',
  ),
  include_directories : cxbx_public_inc,
)

cxbx_vsh_components_dep = declare_dependency(
  link_with : cxbx_vsh_components,
  include_directories : cxbx_public_inc,
)

cxbx_vsh_host = static_library(
  'cxbx_vsh_host',
  files(
    'src/hw/nv2a/vsh/vsh_decoder.cpp',
    'src/hw/nv2a/vsh/vsh_decoder_legacy.cpp',
    'src/hw/nv2a/vsh/vsh_decoder_host.cpp',
  ),
  include_directories : cxbx_public_inc,
  cpp_args : '-DCXBX_VSH_HOST_TEST',
)

cxbx_vsh_host_dep = declare_dependency(
  link_with : cxbx_vsh_host,
  compile_args : '-DCXBX_VSH_HOST_TEST',
  dependencies : cxbx_vsh_components_dep.partial_dependency(links : true),
  include_directories : [cxbx_public_inc, cxbx_vsh_private_inc],
)

cxbx_nv2a_software = static_library(
  'cxbx_nv2a_software',
  'src/hw/nv2a/nv2a_software.cpp',
  include_directories : cxbx_public_inc,
)
cxbx_nv2a_software_dep = declare_dependency(
  link_with : cxbx_nv2a_software,
  dependencies : [cxbx_nv2a_pgraph_state_dep, cxbx_vsh_host_dep.partial_dependency(links : true)],
  include_directories : cxbx_public_inc,
)

if portable_host_only
  unicorn_root = get_option('unicorn_root')
  if unicorn_root == '' or get_option('portable_guest').disabled()
    unicorn_dep = dependency('unicorn', method : 'pkg-config', version : '>=2.1.4',
      required : get_option('portable_guest'))
  else
    cpp = meson.get_compiler('cpp')
    unicorn_root = meson.project_source_root() / unicorn_root
    unicorn_dep = declare_dependency(
      compile_args : ['-I' + (unicorn_root / 'include')],
      dependencies : cpp.find_library('unicorn', dirs : unicorn_root / 'lib'))
    if not cpp.links('''
      #include <unicorn/unicorn.h>
      static_assert(UC_API_MAJOR > 2 || (UC_API_MAJOR == 2 &&
          (UC_API_MINOR > 1 || (UC_API_MINOR == 1 && UC_API_PATCH >= 4))));
      int main() { return uc_version(nullptr, nullptr) == 0; }
      ''', dependencies : unicorn_dep, name : 'Unicorn SDK >= 2.1.4')
      error('unicorn_root must contain Unicorn 2.1.4 or newer headers and a matching library.')
    endif
  endif
  have_portable_guest = unicorn_dep.found()
  if have_portable_guest
    guest_deps = [cxbx_portable_guest_dep, cxbx_console_settings_dep, cxbx_pci_dep, cxbx_nv2a_device_dep,
      cxbx_xid_reports_dep, cxbx_nv2a_pfifo_dep, cxbx_nv2a_software_dep, thread_dep]
    guest_args = windows_host ? ['-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN'] : []
    if have_sdl_input
      guest_deps += sdl_input_dep
      guest_args += '-DCXBX_SDL_WINDOW'
    endif
    d3d_signatures = custom_target('portable_d3d_signatures',
      input : files('src/hle/dispatch/D3D8.1.0.4627.inl', 'src/hle/dispatch/D3D8.1.0.5849.inl',
        'src/hle/dispatch/D3D8D.1.0.5849.inl', 'src/hle/dispatch/D3D8I.1.0.5849.inl'),
      output : 'portable_d3d.inc',
      depend_files : files('../../tools/oovpa/scan_oovpa.py'),
      command : [import('python').find_installation(), files('../../tools/oovpa/portable_d3d.py'), '@OUTPUT@', '@INPUT@'])
    portable_runner = executable('cxbx-portable',
      'src/portable/guest_d3d.cpp', d3d_signatures,
      'src/hle/runtime/usb_ohci.cpp', 'src/portable/guest_memory.cpp', 'src/portable/guest_gpu.cpp', 'src/portable/guest_audio.cpp',
      'src/portable/guest_threads.cpp', 'src/portable/guest_objects.cpp', 'src/portable/guest_exceptions.cpp', 'src/portable/guest_interrupts.cpp',
      'src/portable/guest_session.cpp', 'src/portable/guest_io.cpp', 'src/portable/guest_window.cpp', 'src/portable/main.cpp',
      cpp_args : guest_args, dependencies : guest_deps + [unicorn_dep])
  endif
  subdir_done()
endif

# The device and CPU resources are independent of guest TLS and the GPU.
cxbx_native_device = static_library(
  'cxbx_native_device',
  'src/hle/d3d8/native_resource.cpp',
  'src/hle/d3d8/native_device.cpp',
  include_directories : cxbx_dxsdk_inc,
)
cxbx_native_device_dep = declare_dependency(
  link_with : cxbx_native_device,
  include_directories : [cxbx_dxsdk_inc, include_directories('src/hle/d3d8')],
)

if build_host_asan
  subdir_done()
endif

# The DirectSound adapter consumes 32-bit Xbox ABI structures. Keep the
# platform buffer and voice model above the native sanitizer boundary.
cxbx_dsound_null_host = static_library(
  'cxbx_dsound_null_host',
  'src/hle/audio/dsound_null_host.cpp',
  include_directories : [
    openxdk_inc,
    cxbx_public_inc,
    cxbx_krnl_inc,
    cxbx_dxsdk_inc,
    cxbx_win32_inc,
  ],
  dependencies : [cxbx_audio_buffers_dep, cxbx_virtual_memory_dep],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_dsound_null_host_dep = declare_dependency(
  link_with : cxbx_dsound_null_host,
  dependencies : [cxbx_audio_buffers_dep.partial_dependency(links : true), cxbx_virtual_memory_dep.partial_dependency(links : true)],
  link_args : '-ldxguid',
)

cxbx_core = static_library(
  'cxbx_core',
  'src/core/error.cpp',
  'src/core/exe.cpp',
  'src/core/open_xdk.cpp',
  'src/core/xbe.cpp',
  include_directories : [
    include_directories('../../include/common'),
    cxbx_public_inc,
    cxbx_win32_inc,
    cxbx_krnl_inc,
  ],
  cpp_args : [
    '-fstack-protector-strong',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_core_dep = declare_dependency(
  link_with : cxbx_core,
  include_directories : [
    cxbx_public_inc,
    cxbx_win32_inc,
  ],
)

cxbx_platform_win32_inc = [
  cxbx_krnl_inc,
  cxbx_dxsdk_inc,
  cxbx_public_inc,
  cxbx_win32_inc,
]

cxbx_platform_win32 = static_library(
  'cxbx_platform_win32',
  'src/platform/win32/log_streams.cpp',
  'src/win32/mutex.cpp',
  'src/win32/xbox_controller.cpp',
  'src/win32/xbox_video.cpp',
  include_directories : cxbx_platform_win32_inc,
  dependencies : cxbx_core_dep.partial_dependency(links : true),
  cpp_args : [
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_platform_win32_dep = declare_dependency(
  link_with : cxbx_platform_win32,
  dependencies : cxbx_core_dep.partial_dependency(links : true),
  link_args : [
    '-ldinput8',
    '-ldxguid',
  ],
  include_directories : cxbx_platform_win32_inc,
)

cxbx_runtime_win32 = static_library(
  'cxbx_runtime_win32',
  'src/platform/win32/shared_controller_config.cpp',
  'src/platform/win32/shared_runtime_state.cpp',
  'src/platform/win32/shared_video_config.cpp',
  'src/platform/win32/shared_runtime_storage.cpp',
  'src/platform/win32/ntdll_emulation.cpp',
  'src/platform/win32/native_memory.cpp',
  dependencies : [cxbx_platform_win32_dep, cxbx_launch_files_dep],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_runtime_win32_dep = declare_dependency(
  link_whole : [cxbx_runtime_win32, cxbx_launch_files],
  dependencies : cxbx_platform_win32_dep.partial_dependency(link_args : true, links : true),
)

cxbx_guest_tls_win32 = static_library(
  'cxbx_guest_tls_win32',
  'src/core/profile_clock.cpp',
  'src/platform/win32/guest_tls/fs_emulation.cpp',
  'src/platform/win32/guest_tls/ldt_emulation.cpp',
  include_directories : [
    openxdk_inc,
    cxbx_krnl_inc,
    cxbx_dxsdk_inc,
    cxbx_public_inc,
    cxbx_win32_inc,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_guest_tls_win32_dep = declare_dependency(
  link_whole : cxbx_guest_tls_win32,
  dependencies : cxbx_runtime_win32_dep.partial_dependency(link_args : true, links : true),
)

cxbx_hle_input = static_library(
  'cxbx_hle_input',
  'src/platform/win32/emulation_window_access.cpp',
  'src/platform/win32/host_input_lifecycle.cpp',
  'src/hle/input/dinput_emulation.cpp',
  dependencies : [
    cxbx_host_input_dep,
    cxbx_platform_win32_dep,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_input_dep = declare_dependency(
  link_whole : cxbx_hle_input,
  dependencies : [
    cxbx_xid_reports_dep.partial_dependency(links : true),
    cxbx_host_input_dep.partial_dependency(links : true),
    cxbx_runtime_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_platform_win32_dep.partial_dependency(link_args : true, links : true),
  ],
)

cxbx_trace = static_library(
  'cxbx_trace',
  'src/core/trace/trace.cpp',
  'src/platform/win32/trace_os.cpp',
  dependencies : cxbx_environment_dep,
  include_directories : cxbx_public_inc,
)

cxbx_trace_dep = declare_dependency(
  link_with : cxbx_trace,
  include_directories : cxbx_public_inc,
)

# Keep host audio headers outside the legacy DirectX includes.
cxbx_sdl_audio = static_library(
  'cxbx_sdl_audio',
  'src/platform/sdl/audio_output.cpp',
  dependencies : [cxbx_audio_engine_dep, cxbx_environment_dep, sdl_dep],
)

cxbx_hle_audio = static_library(
  'cxbx_hle_audio',
  'src/hle/audio/dsound_emulation.cpp',
  'src/hle/audio/dsp_effect_image.cpp',
  'src/hle/audio/dsound_stream.cpp',
  'src/hle/audio/dsound_buffer.cpp',
  'src/hle/audio/dsound_voice.cpp',
  'src/hle/audio/xact_emulation.cpp',
  include_directories : [
    openxdk_inc,
    cxbx_public_inc,
    cxbx_krnl_inc,
    cxbx_dxsdk_inc,
    cxbx_win32_inc,
  ],
  dependencies : [
    cxbx_virtual_memory_dep,
    cxbx_pcm_dep,
    cxbx_trace_dep,
    cxbx_xbox_adpcm_dep,
    cxbx_dsound_voice_model_dep,
    cxbx_audio_buffers_dep,
    cxbx_dsound_null_host_dep,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_audio_dep = declare_dependency(
  link_whole : [cxbx_hle_audio, cxbx_apu_output],
  dependencies : [
    cxbx_virtual_memory_dep.partial_dependency(links : true),
    cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_pcm_dep.partial_dependency(links : true),
    cxbx_trace_dep.partial_dependency(links : true),
    cxbx_xbox_adpcm_dep.partial_dependency(links : true),
    cxbx_dsound_voice_model_dep.partial_dependency(links : true),
    cxbx_audio_buffers_dep.partial_dependency(links : true),
    cxbx_dsound_null_host_dep.partial_dependency(links : true, link_args : true),
  ],
  link_with : cxbx_sdl_audio,
)

# Keep the disc reader available even when the standalone xiso tool is disabled.
cxbx_disc = static_library(
  'cxbx_disc',
  '../xiso/xiso_reader.cpp',
  'src/platform/win32/disc_image.cpp',
  cpp_args : ['-fstack-protector-strong'],
  include_directories : include_directories('../xiso', '../../include/common'),
)
cxbx_disc_dep = declare_dependency(link_with : cxbx_disc,
  include_directories : include_directories('src/platform/win32'))

cxbx_hle_kernel = static_library(
  'cxbx_hle_kernel',
  'src/hle/kernel/file_handles.cpp',
  'src/hle/kernel/object_handles.cpp',
  'src/hle/kernel/file_io.cpp',
  'src/hle/kernel/io_completion.cpp',
  'src/hle/kernel/xbe_sections.cpp',
  'src/hle/kernel/display_interrupt.cpp',
  'src/hle/kernel/device_interrupt.cpp',
  'src/hle/kernel/system_memory_reservation.cpp',
  'src/hle/kernel/kernel_emulation.cpp',
  'src/hle/kernel/rtl_buffers.cpp',
  'src/hle/kernel/namespace_objects.cpp',
  'src/hle/kernel/virtual_memory.cpp',
  'src/hle/kernel/contiguous_memory.cpp',
  'src/hle/kernel/memory_protection.cpp',
  'src/hle/kernel/object_manager.cpp',
  'src/hle/kernel/framebuffer_dump.cpp',
  'src/hle/kernel/object_wait.cpp',
  'src/hle/kernel/thread_suspend.cpp',
  'src/hle/kernel/thread_scheduling.cpp',
  'src/hle/kernel/deferred_calls.cpp',
  'src/hle/kernel/dispatcher_objects.cpp',
  'src/hle/kernel/dispatcher_timers.cpp',
  'src/hle/kernel/interrupt_delivery.cpp',
  'src/hle/kernel/dispatcher_wait.cpp',
  'src/hle/kernel/thread_state.cpp',
  'src/platform/win32/image_alias.cpp',
  'src/platform/win32/native_timer.cpp',
  'src/platform/win32/native_sync.cpp',
  'src/platform/win32/native_file.cpp',
  'src/platform/win32/guest_tls/guest_entry.cpp',
  'src/platform/win32/guest_tls/guest_exception.cpp',
  include_directories : [
    cxbx_win32_inc,
    cxbx_krnl_inc,
    openxdk_inc,
  ],
  dependencies : [
    cxbx_trace_dep, cxbx_pci_dep, cxbx_console_settings_dep, cxbx_disc_dep,
    cxbx_thread_registry_dep, cxbx_virtual_memory_dep,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_kernel_dep = declare_dependency(
  link_whole : [cxbx_hle_kernel, cxbx_guest_layout],
  dependencies : [
    cxbx_thread_registry_dep.partial_dependency(links : true),
    cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_pci_dep.partial_dependency(links : true),
    cxbx_console_settings_dep.partial_dependency(links : true),
    cxbx_trace_dep.partial_dependency(links : true),
  ],
)

cxbx_hle_xapi = static_library(
  'cxbx_hle_xapi',
  'src/hle/xapi/xapi_emulation.cpp',
  include_directories : [
    cxbx_win32_inc,
    cxbx_krnl_inc,
    cxbx_public_inc,
  ],
  dependencies : cxbx_host_input_dep,
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_xapi_dep = declare_dependency(
  link_whole : cxbx_hle_xapi,
  dependencies : [
    cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_input_dep.partial_dependency(link_args : true, links : true),
  ],
)

cxbx_hle_xonline = static_library(
  'cxbx_hle_xonline',
  'src/hle/xonline/xonline_emulation.cpp',
  include_directories : [
    kernel_inc,
    cxbx_public_inc,
    cxbx_win32_inc,
    cxbx_krnl_inc,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_xonline_dep = declare_dependency(
  link_whole : cxbx_hle_xonline,
  dependencies : [cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true), cxbx_sockets_dep],
)

cxbx_hle_xg = static_library(
  'cxbx_hle_xg',
  'src/hle/xg/xg_emulation.cpp',
  include_directories : [
    cxbx_public_inc,
    cxbx_win32_inc,
    cxbx_krnl_inc,
    cxbx_dxsdk_inc,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_xg_dep = declare_dependency(
  link_whole : cxbx_hle_xg,
  dependencies : cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
)

cxbx_hle_dispatch = static_library(
  'cxbx_hle_dispatch',
  'src/hle/dispatch/hle_database.cpp',
  'src/hle/dispatch/kernel_thunk.cpp',
  include_directories : [
    cxbx_win32_inc,
    cxbx_krnl_inc,
    openxdk_inc,
    cxbx_dxsdk_inc,
  ],
  dependencies : cxbx_trace_dep,
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_dispatch_dep = declare_dependency(
  link_whole : cxbx_hle_dispatch,
  dependencies : cxbx_trace_dep.partial_dependency(links : true),
)

cxbx_launcher_src = files(
  'src/platform/win32/shared_controller_config.cpp',
  'src/platform/win32/shared_runtime_state_launcher.cpp',
  'src/platform/win32/shared_video_config.cpp',
  'src/frontend/launcher_session.cpp',
  'src/frontend/title_preview.cpp',
  'src/frontend/win32/guest_process.cpp',
  'src/frontend/launcher_settings.cpp',
  'src/frontend/win32/xbe_to_pe_converter.cpp',
  'src/frontend/win32/executable_prolog.cpp',
)

cxbx_launcher_service = static_library(
  'cxbx_launcher_service',
  cxbx_launcher_src,
  include_directories : include_directories('../xiso', '../../include/common'),
  dependencies : [
    cxbx_disc_dep,
    cxbx_environment_dep,
    cxbx_platform_win32_dep,
    cxbx_core_dep,
  ],
  cpp_args : [
    '-fstack-protector-strong',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_launcher_service_dep = declare_dependency(
  link_whole : [cxbx_launcher_service, cxbx_launch_files],
  dependencies : [
    meson.get_compiler('cpp').find_library('ole32'),
    meson.get_compiler('cpp').find_library('windowscodecs'),
    cxbx_platform_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_core_dep.partial_dependency(links : true),
  ],
)

# This presentation target deliberately does not inherit the legacy DXSDK or
# emulator include closure. The session interface contains standard C++ only.
# NodalKit's optional Vulkan renderer would import vulkan-1.dll at launcher
# startup whenever a Vulkan SDK is installed; the launcher presents through
# D3D11, D3D12, or software only, so keep that renderer disabled.
nodalkit_project = subproject('nodalkit', default_options : ['vulkan=disabled'])
nodalkit_dep = nodalkit_project.get_variable('nk_dep')
cxbx_frontend_nodalkit = static_library(
  'cxbx_frontend_nodalkit',
  'src/frontend/nodalkit/launcher_ui.cpp',
  dependencies : nodalkit_dep,
  override_options : ['cpp_std=c++23'],
  cpp_args : ['-fstack-protector-strong', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX',
              '-DCXBX_VERSION="@0@"'.format(meson.project_version())],
)
cxbx_frontend_nodalkit_dep = declare_dependency(
  link_whole : cxbx_frontend_nodalkit,
  dependencies : nodalkit_dep.partial_dependency(links : true, link_args : true),
)

# Host code needs the CRT math functions. The guest xlibc archive
# overrides atan2, sin, cos and log10 with incompatible implementations.
cxbx_link_libs = [
  libxboxkrnl,
  libxgfx2d,
  libxhal,
  libxvga,
]

if get_option('build_xusb')
  cxbx_link_libs += [libxusb]
endif

cxbx_vsh_runtime = static_library(
  'cxbx_vsh_runtime',
  files(
    'src/hw/nv2a/vsh/vsh_decoder.cpp',
    'src/hw/nv2a/vsh/vsh_decoder_legacy.cpp',
    'src/hw/nv2a/vsh/vsh_decoder_runtime.cpp',
  ),
  include_directories : [
    cxbx_public_inc,
    cxbx_win32_inc,
    cxbx_krnl_inc,
    openxdk_inc,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_vsh_runtime_dep = declare_dependency(
  link_whole : cxbx_vsh_runtime,
  include_directories : cxbx_public_inc,
)

cxbx_d3d8_public_inc = [
  cxbx_public_inc,
  cxbx_win32_inc,
  cxbx_krnl_inc,
  cxbx_dxsdk_inc,
]

cxbx_hle_d3d8 = static_library(
  'cxbx_hle_d3d8',
  'src/hle/d3d8/d3d8_emulation.cpp',
  'src/hle/d3d8/frame_profile.cpp',
  'src/hle/d3d8/vertical_blank.cpp',
  'src/hle/d3d8/d3d8_conversion.cpp',
  'src/hle/d3d8/host_backend.cpp',
  dependencies : [cxbx_native_device_dep, cxbx_virtual_memory_dep],
  include_directories : cxbx_d3d8_public_inc + [cxbx_vsh_private_inc, openxdk_inc],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

subdir('src/hle/d3d8/vulkan')

cxbx_hle_d3d8_dep = declare_dependency(
  link_whole : cxbx_hle_d3d8,
  dependencies : [
    cxbx_virtual_memory_dep.partial_dependency(links : true),
    cxbx_native_device_dep.partial_dependency(links : true),
    cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_input_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_xg_dep.partial_dependency(link_args : true, links : true),
    cxbx_platform_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_trace_dep.partial_dependency(link_args : true, links : true),
    cxbx_vsh_components_dep.partial_dependency(link_args : true, links : true),
    cxbx_vsh_runtime_dep.partial_dependency(link_args : true, links : true),
    cxbx_yuy2_dep.partial_dependency(link_args : true, links : true),
  ],
  link_args : [
    '-lddraw',
    '-lwinmm',
  ],
  include_directories : cxbx_d3d8_public_inc,
)

cxbx_hle_runtime = static_library(
  'cxbx_hle_runtime',
  'src/hle/runtime/emulation_runtime.cpp',
  'src/hle/runtime/dsound_patches.cpp',
  'src/hle/runtime/mmio_fault.cpp',
  'src/hle/runtime/thread_sampler.cpp',
  'src/platform/win32/exception_dispatch.cpp',
  'src/hle/runtime/nv2a_push_reader.cpp',
  'src/hle/runtime/mmio_dispatch.cpp',
  'src/hle/runtime/x86_memory_operand.cpp',
  'src/hle/runtime/physical_map.cpp',
  'src/hle/runtime/nv2a_gpu_trace.cpp',
  'src/hle/runtime/runtime_log.cpp',
  'src/hle/runtime/usb_ohci.cpp',
  'src/platform/win32/usb_memory.cpp',
  include_directories : openxdk_inc,
  dependencies : [
    cxbx_virtual_memory_dep,
    cxbx_console_settings_dep,
    cxbx_core_dep,
    cxbx_host_input_dep,
    cxbx_nv2a_capture_dep,
    cxbx_nv2a_device_dep,
    cxbx_nv2a_pfifo_dep,
    cxbx_nv2a_pgraph_state_dep,
    cxbx_platform_win32_dep,
    cxbx_trace_dep,
  ],
  cpp_args : [
    '-D_CXBXKRNL_INTERNAL',
    '-DXBOXKRNL_NO_EXTERN_C',
    '-Wno-c++11-narrowing',
  ],
)

cxbx_hle_runtime_dep = declare_dependency(
  link_whole : [cxbx_hle_runtime, cxbx_runtime_options],
  dependencies : [
    cxbx_virtual_memory_dep.partial_dependency(links : true),
    cxbx_guest_tls_win32_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_d3d8_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_dispatch_dep.partial_dependency(links : true),
    cxbx_hle_kernel_dep.partial_dependency(link_args : true, links : true),
    cxbx_hle_xapi_dep.partial_dependency(link_args : true, links : true),
    cxbx_host_input_dep.partial_dependency(links : true),
    cxbx_nv2a_capture_dep.partial_dependency(links : true),
    cxbx_nv2a_device_dep.partial_dependency(links : true),
    cxbx_nv2a_pfifo_dep.partial_dependency(links : true),
    cxbx_nv2a_pgraph_state_dep.partial_dependency(links : true),
    cxbx_trace_dep.partial_dependency(links : true),
    cxbx_vsh_runtime_dep.partial_dependency(links : true),
  ],
)

resource_compiler = find_program('llvm-rc')
resource_root = join_paths(meson.project_source_root(), 'Resource')
branding_root = join_paths(meson.project_source_root(), 'docs', 'branding')
cxbx_runtime_resources = custom_target(
  'cxbx_runtime_resources',
  input : files('../../Resource/runtime_resources.rc'),
  output : 'CxbxDll.res',
  command : [
    resource_compiler,
    '/nologo',
    '/fo@OUTPUT@',
    '/I' + resource_root,
    '/I' + branding_root,
    '@INPUT@',
  ],
  depend_files : files(
    '../../docs/branding/cxbx.ico',
    '../../include/cxbx/include/win32/cxbxkrnl/runtime_resource_ids.gen.h',
  ),
)
cxbx_launcher_resources = custom_target(
  'cxbx_launcher_resources',
  input : files('../../Resource/launcher_resources.rc'),
  output : 'Cxbx.res',
  command : [
    resource_compiler,
    '/nologo',
    '/fo@OUTPUT@',
    '/I' + resource_root,
    '/I' + branding_root,
    '@INPUT@',
  ],
  depend_files : files(
    '../../docs/branding/cxbx.ico',
  ),
)

cxbx_runtime = shared_library(
  'Cxbx',
  cxbx_runtime_resources,
  dependencies : [
    cxbx_hle_audio_dep,
    cxbx_hle_d3d8_dep,
    cxbx_hle_d3d8_vulkan_dep,
    cxbx_hle_dispatch_dep,
    cxbx_hle_kernel_dep,
    cxbx_hle_runtime_dep,
    cxbx_nv2a_presentation_dep,
    cxbx_hle_xapi_dep,
    cxbx_hle_xonline_dep,
    cxbx_hle_xg_dep,
    cxbx_hle_input_dep,
    cxbx_guest_tls_win32_dep,
    cxbx_platform_win32_dep,
    cxbx_core_dep,
    cxbx_nv2a_capture_dep,
    cxbx_nv2a_device_dep,
    cxbx_nv2a_pfifo_dep,
    cxbx_nv2a_pgraph_state_dep,
    cxbx_trace_dep,
    cxbx_vsh_runtime_dep,
    cxbx_yuy2_dep,
  ],
  link_with : cxbx_link_libs,
  override_options : ['debug=false'],
  link_args : [
    '-Wl,/DEBUG',
    '-Wl,/PDB:' + join_paths(meson.current_build_dir(), 'cxbx_runtime.pdb'),
    '-Wl,/BASE:0x10000000',
    '-Wl,/DYNAMICBASE:NO',
  ],
  name_prefix : '',
)

cxbx_launcher = executable(
  'cxbx',
  cxbx_launcher_resources,
  'src/frontend/win32/win_main.cpp',
  dependencies : [cxbx_launcher_service_dep, cxbx_frontend_nodalkit_dep,
    cxbx_platform_win32_dep.partial_dependency(includes : true, compile_args : true),
    cxbx_core_dep.partial_dependency(includes : true)],
  cpp_args : ['-fstack-protector-strong', '-DXBOXKRNL_NO_EXTERN_C', '-Wno-c++11-narrowing'],
  link_with : [
    cxbx_runtime,
  ],
  win_subsystem : 'windows',
)
