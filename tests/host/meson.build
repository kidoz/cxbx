# The Windows build also exercises VirtualQuery against real pages.
range_deps = []
if not portable_host_only
  range_deps += cxbx_guest_memory_range_dep
endif

portable_tests = {
  'host-audio-mixer' : executable('host_audio_mixer_test', 'audio_mixer.cpp', dependencies : cxbx_audio_mixer_dep),
  'host-virtual-memory' : executable('host_virtual_memory_test', 'virtual_memory.cpp',
    dependencies : cxbx_virtual_memory_dep),
  # Avoid the substring "patch" in a 32-bit test executable name. Windows
  # installer detection can otherwise request elevation before main runs.
  'host-guest-dispatcher' : executable('host_guest_waits_test', 'guest_dispatcher.cpp',
    dependencies : thread_dep, include_directories : kernel_inc),
  'host-guest-handle-table' : executable('host_guest_handle_table_test', 'guest_handle_table.cpp',
    dependencies : thread_dep, include_directories : kernel_inc),
  'host-exception-report' : executable('host_exception_report_test', 'exception_report.cpp',
    dependencies : thread_dep, include_directories : include_directories('../../src/cxbx/src/hle/runtime')),
  'host-device-request' : executable('host_device_request_test', 'device_request.cpp',
    dependencies : thread_dep, include_directories : include_directories('../../src/cxbx/src/hle/d3d8')),
  'host-dsound-stream-registry' : executable('host_stream_registry_test', 'dsound_stream_registry.cpp',
    dependencies : thread_dep, include_directories : include_directories('../../src/cxbx/src/hle/audio')),
  'host-thread-suspension' : executable('host_thread_suspension_test', 'thread_suspension.cpp',
    dependencies : thread_dep, include_directories : kernel_inc),
  'host-guest-thread-registry' : executable('host_guest_thread_registry_test', 'guest_thread_registry.cpp',
    dependencies : cxbx_thread_registry_dep),
  'host-guest-memory-range' : executable('host_guest_memory_range_test', 'guest_memory_range.cpp',
    dependencies : range_deps, include_directories : kernel_inc),
  'host-pcm-conversion' : executable('host_pcm_test', 'pcm_conversion.cpp', dependencies : cxbx_pcm_dep),
  'host-xbox-adpcm' : executable('host_xbox_adpcm_test', 'xbox_adpcm.cpp', dependencies : cxbx_xbox_adpcm_dep),
  'host-yuy2-conversion' : executable('host_yuy2_test', 'yuy2_conversion.cpp', dependencies : cxbx_yuy2_dep),
}
foreach test_name, target : portable_tests
  if build_host_asan
    test(test_name, target, env : cxbx_host_asan_test_env, suite : 'sanitizer')
  else
    test(test_name, target)
  endif
endforeach

if not build_host_asan
  host_system_memory_arena_test = executable('host_system_memory_arena_test', 'system_memory_arena.cpp',
    include_directories : cxbx_public_inc)
  test('host-system-memory-arena', host_system_memory_arena_test)
endif

if portable_host_only
  subdir_done()
endif

if not build_host_asan
  audio_cpp = meson.get_compiler('cpp')
  if audio_cpp.has_header('audioclientactivationparams.h', prefix : '#include <windows.h>')
    executable('process_loopback', 'process_loopback.cpp',
      dependencies : [audio_cpp.find_library('mmdevapi'), audio_cpp.find_library('ole32'),
                      audio_cpp.find_library('avrt')])
  endif

  launcher_session_test = executable(
    'launcher_session_test',
    'launcher_session.cpp',
    dependencies : [cxbx_launcher_service_dep, cxbx_core_dep,
      cxbx_platform_win32_dep.partial_dependency(includes : true)],
    link_with : [cxbx_runtime],
  )
  launcher_test_env = environment()
  launcher_test_env.prepend('PATH', meson.project_build_root() / 'src/cxbx')
  test('host-launcher-session', import('python').find_installation(),
    args : [files('run_launcher_session.py'), launcher_session_test],
    env : launcher_test_env,
  )
  test('launcher-ui-smoke', cxbx_launcher, args : ['--ui-smoke-test'],
    suite : 'ui', timeout : 20, is_parallel : false)
  test('launcher-ui-document', import('python').find_installation(),
    args : [files('run_launcher_session.py'), launcher_session_test, cxbx_launcher],
    env : launcher_test_env, suite : 'ui', timeout : 30, is_parallel : false)

  host_vertical_blank_test = executable('host_vertical_blank_test',
    'vertical_blank.cpp', '../../src/cxbx/src/hle/d3d8/vertical_blank.cpp',
    include_directories : include_directories('../../src/cxbx/src/hle/d3d8'),
    link_args : ['-lddraw', '-ldxguid'],
    install : false)
  test('host-vertical-blank', host_vertical_blank_test, is_parallel : false, timeout : 15)

  host_input_test = executable(
    'host_input_test',
    'input_translation.cpp',
    dependencies : cxbx_host_input_win32_dep,
  )

  test('host-input-translation', host_input_test)
  xid_reports_test = executable('xid_reports_test', 'xid_reports.cpp',
    dependencies : cxbx_xid_reports_dep)
  test('host-xid-reports', xid_reports_test,
    env : ['CXBX_INPUT_STATE_SEQUENCE=0@0x12,42', 'CXBX_INPUT_STATE=0x34'])
  test('host-xid-static', xid_reports_test, args : ['static'],
    env : ['CXBX_INPUT_STATE_SEQUENCE=invalid', 'CXBX_INPUT_STATE=0x34,42'])
endif

# The stale-record walk of the vectored exception handler's SEH chain
# repair.
host_seh_chain_policy_test = executable(
  'host_seh_chain_policy_test',
  'seh_chain_policy.cpp',
  include_directories : cxbx_krnl_inc,
  install : false,
)

if build_host_asan
  test('host-seh-chain-policy', host_seh_chain_policy_test, env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-seh-chain-policy', host_seh_chain_policy_test)
  host_image_alias_test = executable('host_image_alias_test',
    'image_alias.cpp', '../../src/cxbx/src/hle/kernel/image_alias.cpp',
    include_directories : include_directories('../../src/cxbx/src/hle/kernel'),
    install : false)
  test('host-image-alias', host_image_alias_test)
endif

host_detached_thread_test = executable('host_detached_thread_test',
  'detached_thread.cpp',
  include_directories : cxbx_public_inc,
  install : false)
if build_host_asan
  test('host-detached-thread', host_detached_thread_test, env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-detached-thread', host_detached_thread_test)
endif

host_guest_drives_test = executable('host_guest_drives_test',
  'guest_drives.cpp', '../../src/cxbx/src/hle/kernel/file_handles.cpp',
  include_directories : include_directories('../../src/cxbx/src/hle/kernel'),
  install : false)
guest_drives_args = [files('run_guest_drives.py'), host_guest_drives_test]
if build_host_asan
  test('host-guest-drives', import('python').find_installation(), args : guest_drives_args,
    env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-guest-drives', import('python').find_installation(), args : guest_drives_args)
endif

host_guest_thread_state_test = executable('host_guest_thread_state_test',
  'guest_thread_state.cpp', '../../src/cxbx/src/hle/kernel/thread_state.cpp',
  dependencies : cxbx_thread_registry_dep,
  install : false)
if build_host_asan
  test('host-guest-thread-state', host_guest_thread_state_test, env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-guest-thread-state', host_guest_thread_state_test)
endif

host_title_profiles_test = executable('host_title_profiles_test', 'title_profiles.cpp',
  include_directories : [cxbx_public_inc, include_directories('../../src/cxbx/src/hle/runtime')],
  install : false)
if build_host_asan
  test('host-title-profiles', host_title_profiles_test, env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-title-profiles', host_title_profiles_test)
endif

host_usb_gamepad = executable('host_usb_gamepad', 'usb_gamepad.cpp',
  include_directories : cxbx_public_inc, install : false)
if build_host_asan
  test('host-usb-gamepad', host_usb_gamepad,
    env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-usb-gamepad', host_usb_gamepad)
endif

host_presentation_test = executable('host_presentation_test', 'nv2a_presentation.cpp',
  include_directories : include_directories('../../src/cxbx/src/hle/d3d8'),
  dependencies : cxbx_nv2a_presentation_dep, install : false)
if build_host_asan
  test('host-nv2a-presentation', host_presentation_test,
    env : cxbx_host_asan_test_env, suite : 'sanitizer')
else
  test('host-nv2a-presentation', host_presentation_test)
endif

host_nv2a_device_state_test = executable(
  'host_nv2a_device_state_test',
  'nv2a_device_state.cpp',
  dependencies : cxbx_nv2a_device_dep,
  install : false,
)

host_nv2a_pfifo_test = executable(
  'host_nv2a_pfifo_test',
  'nv2a_pfifo.cpp',
  dependencies : cxbx_nv2a_pfifo_dep,
  install : false,
)

host_nv2a_pgraph_surface_test = executable(
  'host_nv2a_pgraph_surface_test',
  'nv2a_pgraph_surface.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_render_state_test = executable(
  'host_nv2a_pgraph_render_state_test',
  'nv2a_pgraph_render_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_combiner_state_test = executable(
  'host_nv2a_pgraph_combiner_state_test',
  'nv2a_pgraph_combiner_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_draw_state_test = executable(
  'host_nv2a_pgraph_draw_state_test',
  'nv2a_pgraph_draw_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_vertex_submission_state_test = executable(
  'host_nv2a_pgraph_vertex_submission_state_test',
  'nv2a_pgraph_vertex_submission_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_texture_state_test = executable(
  'host_nv2a_pgraph_texture_state_test',
  'nv2a_pgraph_texture_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_vertex_state_test = executable(
  'host_nv2a_pgraph_vertex_state_test',
  'nv2a_pgraph_vertex_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_transform_state_test = executable(
  'host_nv2a_pgraph_transform_state_test',
  'nv2a_pgraph_transform_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_semaphore_state_test = executable(
  'host_nv2a_pgraph_semaphore_state_test',
  'nv2a_pgraph_semaphore_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

host_nv2a_pgraph_flip_state_test = executable(
  'host_nv2a_pgraph_flip_state_test',
  'nv2a_pgraph_flip_state.cpp',
  dependencies : cxbx_nv2a_pgraph_state_dep,
  install : false,
)

# The boot-time PCI configuration space behind HalReadWritePCISpace, and the
# retail kernel's buffer transfer over it.
host_pci_config_space_test = executable(
  'host_pci_config_space_test',
  'pci_config_space.cpp',
  dependencies : cxbx_pci_dep,
  include_directories : include_directories('../../src/cxbx/src/hle/kernel'),
  install : false,
)

host_xbe_logo_test = executable(
  'host_xbe_logo_test',
  'xbe_logo.cpp',
  include_directories : include_directories('../../src/cxbx/src/core'),
  install : false,
)

# Guest file-path translation and containment for NtCreateFile.
host_guest_file_path_test = executable(
  'host_guest_file_path_test',
  'guest_file_path.cpp',
  include_directories : include_directories('../../src/cxbx/src/hle/kernel'),
  install : false,
)

# The console's non-volatile settings store behind ExQueryNonVolatileSetting
# and ExSaveNonVolatileSetting.
host_console_settings_test = executable(
  'host_console_settings_test',
  'console_settings.cpp',
  dependencies : cxbx_console_settings_dep,
  install : false,
)

# What the kernel reports about the console through XboxHardwareInfo.
host_console_hardware_info_test = executable(
  'host_console_hardware_info_test',
  'console_hardware_info.cpp',
  dependencies : cxbx_pci_dep,
  install : false,
)

# The D3D8 HLE's host-runtime-free device and resources: pure host code
# with no guest runtime, no render backend and no d3d8.dll behind it.
host_native_device_test = executable(
  'host_native_device_test',
  'native_device.cpp',
  dependencies : cxbx_native_device_dep,
  install : false,
)

if build_host_asan
  test(
    'host-xbe-logo',
    host_xbe_logo_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-pci-config-space',
    host_pci_config_space_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-guest-file-path',
    host_guest_file_path_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-console-settings',
    host_console_settings_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-console-hardware-info',
    host_console_hardware_info_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-device-state',
    host_nv2a_device_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pfifo',
    host_nv2a_pfifo_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-surface',
    host_nv2a_pgraph_surface_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-render-state',
    host_nv2a_pgraph_render_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-combiner-state',
    host_nv2a_pgraph_combiner_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-draw-state',
    host_nv2a_pgraph_draw_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-vertex-submission-state',
    host_nv2a_pgraph_vertex_submission_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-texture-state',
    host_nv2a_pgraph_texture_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-vertex-state',
    host_nv2a_pgraph_vertex_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-transform-state',
    host_nv2a_pgraph_transform_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-semaphore-state',
    host_nv2a_pgraph_semaphore_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  test(
    'host-nv2a-pgraph-flip-state',
    host_nv2a_pgraph_flip_state_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_nv2a_capture_test = executable(
    'host_nv2a_capture_test',
    'nv2a_capture.cpp',
    dependencies : cxbx_nv2a_capture_dep,
    install : false,
  )

  test(
    'host-nv2a-capture',
    host_nv2a_capture_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_d3d_present_test = executable(
    'host_d3d_present_test',
    'd3d_present.cpp',
    include_directories : cxbx_public_inc,
    install : false,
  )

  test(
    'host-d3d-present',
    host_d3d_present_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_d3d_push_buffer_test = executable(
    'host_d3d_push_buffer_test',
    'd3d_push_buffer.cpp',
    include_directories : cxbx_public_inc,
    install : false,
  )

  test(
    'host-d3d-push-buffer',
    host_d3d_push_buffer_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_nv2a_raster_test = executable(
    'host_nv2a_raster_test',
    'nv2a_raster.cpp',
    include_directories : cxbx_public_inc,
    install : false,
  )

  test(
    'host-nv2a-raster',
    host_nv2a_raster_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_nvnet_test = executable(
    'host_nvnet_test',
    'nvnet.cpp',
    include_directories : cxbx_public_inc,
    install : false,
  )

  test(
    'host-nvnet',
    host_nvnet_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_psh_translate_test = executable(
    'host_psh_translate_test',
    'psh_translate.cpp',
    include_directories : cxbx_public_inc,
    install : false,
  )

  test(
    'host-psh-translate',
    host_psh_translate_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_dsound_voice_model_test = executable(
    'host_dsound_voice_model_test',
    'dsound_voice_model.cpp',
    dependencies : cxbx_dsound_voice_model_dep,
  )

  test(
    'host-dsound-voice-model',
    host_dsound_voice_model_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_null_audio_test = executable(
    'host_null_audio_test',
    'null_audio.cpp',
    dependencies : cxbx_null_audio_dep,
  )

  test(
    'host-null-audio',
    host_null_audio_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_vsh_recompiler_test = executable(
    'host_vsh_recompiler_test',
    'vsh_recompiler.cpp',
    dependencies : cxbx_vsh_host_dep,
  )

  test(
    'host-vsh-recompiler',
    host_vsh_recompiler_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_vsh_shader_creation_test = executable(
    'host_vsh_shader_creation_test',
    'vsh_shader_creation.cpp',
    dependencies : cxbx_vsh_host_dep,
  )

  test(
    'host-vsh-shader-creation',
    host_vsh_shader_creation_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  # The unlit fixed-function vertex transform the HLE draw calls share.
  host_d3d_fixed_function_test = executable(
    'host_d3d_fixed_function_test',
    'd3d_fixed_function.cpp',
    include_directories : cxbx_public_inc,
  )

  test(
    'host-d3d-fixed-function',
    host_d3d_fixed_function_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )

  host_asan_runtime_probe = executable(
    'host_asan_runtime_probe',
    'asan_runtime_probe.cpp',
    install : false,
  )

  python = import('python').find_installation()
  test(
    'host-asan-runtime',
    python,
    args : [
      files('asan_runtime_probe.py'),
      host_asan_runtime_probe,
    ],
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
    timeout : 30,
  )

  test('host-d3d-native-device', host_native_device_test,
    env : cxbx_host_asan_test_env,
    suite : 'sanitizer',
  )
  subdir_done()
else
  test('host-d3d-native-device', host_native_device_test)
  test('host-pci-config-space', host_pci_config_space_test)
  test('host-guest-file-path', host_guest_file_path_test)
  test('host-xbe-logo', host_xbe_logo_test)
  test('host-console-settings', host_console_settings_test)
  test('host-console-hardware-info', host_console_hardware_info_test)
  test('host-nv2a-device-state', host_nv2a_device_state_test)
  test('host-nv2a-pfifo', host_nv2a_pfifo_test)
  test('host-nv2a-pgraph-surface', host_nv2a_pgraph_surface_test)
  test('host-nv2a-pgraph-render-state', host_nv2a_pgraph_render_state_test)
  test('host-nv2a-pgraph-combiner-state', host_nv2a_pgraph_combiner_state_test)
  test('host-nv2a-pgraph-draw-state', host_nv2a_pgraph_draw_state_test)
  test(
    'host-nv2a-pgraph-vertex-submission-state',
    host_nv2a_pgraph_vertex_submission_state_test,
  )
  test('host-nv2a-pgraph-texture-state', host_nv2a_pgraph_texture_state_test)
  test('host-nv2a-pgraph-vertex-state', host_nv2a_pgraph_vertex_state_test)
  test('host-nv2a-pgraph-transform-state', host_nv2a_pgraph_transform_state_test)
  test('host-nv2a-pgraph-semaphore-state', host_nv2a_pgraph_semaphore_state_test)
  test('host-nv2a-pgraph-flip-state', host_nv2a_pgraph_flip_state_test)
endif

host_d3d_present_test = executable(
  'host_d3d_present_test',
  'd3d_present.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-d3d-present', host_d3d_present_test)

host_d3d_push_buffer_test = executable(
  'host_d3d_push_buffer_test',
  'd3d_push_buffer.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-d3d-push-buffer', host_d3d_push_buffer_test)

host_nv2a_raster_test = executable(
  'host_nv2a_raster_test',
  'nv2a_raster.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-nv2a-raster', host_nv2a_raster_test)

host_nv2a_capture_test = executable(
  'host_nv2a_capture_test',
  'nv2a_capture.cpp',
  dependencies : cxbx_nv2a_capture_dep,
  install : false,
)

test('host-nv2a-capture', host_nv2a_capture_test)

host_nvnet_test = executable(
  'host_nvnet_test',
  'nvnet.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-nvnet', host_nvnet_test)

host_psh_translate_test = executable(
  'host_psh_translate_test',
  'psh_translate.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-psh-translate', host_psh_translate_test)

host_dsound_voice_model_test = executable(
  'host_dsound_voice_model_test',
  'dsound_voice_model.cpp',
  dependencies : cxbx_dsound_voice_model_dep,
)

test('host-dsound-voice-model', host_dsound_voice_model_test)

host_null_audio_test = executable(
  'host_null_audio_test',
  'null_audio.cpp',
  dependencies : cxbx_null_audio_dep,
)

test('host-null-audio', host_null_audio_test)

host_dsound_null_host_test = executable(
  'host_dsound_null_host_test',
  'dsound_null_host.cpp',
  dependencies : cxbx_dsound_null_host_dep,
  include_directories : [
    cxbx_krnl_inc,
    cxbx_dxsdk_inc,
    cxbx_win32_inc,
    cxbx_public_inc,
    include_directories('../../src/cxbx/src/hle/audio'),
  ],
  install : false,
)

test('host-dsound-null-host', host_dsound_null_host_test)

host_vsh_recompiler_test = executable(
  'host_vsh_recompiler_test',
  'vsh_recompiler.cpp',
  dependencies : cxbx_vsh_host_dep,
)

test('host-vsh-recompiler', host_vsh_recompiler_test)

# The creation plan when only the CPU executes vertex programs.
host_vsh_shader_creation_test = executable(
  'host_vsh_shader_creation_test',
  'vsh_shader_creation.cpp',
  dependencies : cxbx_vsh_host_dep,
)

test('host-vsh-shader-creation', host_vsh_shader_creation_test)

# The unlit fixed-function vertex transform the HLE draw calls share.
host_d3d_fixed_function_test = executable(
  'host_d3d_fixed_function_test',
  'd3d_fixed_function.cpp',
  include_directories : cxbx_public_inc,
  install : false,
)

test('host-d3d-fixed-function', host_d3d_fixed_function_test)

host_trace_core_test = executable(
  'host_trace_core_test',
  'trace_core.cpp',
  dependencies : cxbx_trace_dep,
)

test('host-trace-core', host_trace_core_test)

host_trace_ring_test = executable(
  'host_trace_ring_test',
  'trace_ring.cpp',
  dependencies : cxbx_trace_dep,
)

test('host-trace-ring', host_trace_ring_test)

host_trace_benchmark = executable(
  'host_trace_benchmark',
  'trace_benchmark.cpp',
  '../../src/cxbx/src/core/trace/trace.cpp',
  '../../src/cxbx/src/platform/win32/trace_os.cpp',
  include_directories : cxbx_public_inc,
  cpp_args : '-DCXBX_TRACE_BENCH_OPTIMIZATION="3"',
  override_options : ['optimization=3', 'debug=false'],
)

python = import('python').find_installation()
test(
  'host-trace-benchmark',
  python,
  args : [
    files('../../tools/tracebench.py'),
    host_trace_benchmark,
    '--profile',
    files('../../tools/trace/benchmark_profile.toml'),
  ],
  suite : 'performance',
  timeout : 120,
)

host_trace_durability_helper = executable(
  'host_trace_durability_helper',
  'trace_durability_helper.cpp',
  dependencies : cxbx_trace_dep,
)

test(
  'host-trace-durability',
  python,
  args : [files('trace_durability.py'), host_trace_durability_helper],
  timeout : 30,
)

host_stack_precommit_test = executable(
  'host_stack_precommit_test',
  'stack_precommit.cpp',
  include_directories : cxbx_krnl_inc,
  install : false,
)

test('host-stack-precommit', host_stack_precommit_test)

if not build_host_asan
  host_fs_content_swap_policy_test = executable(
    'host_fs_content_swap_policy_test',
    'fs_content_swap_policy.cpp',
    include_directories : cxbx_krnl_inc,
    install : false,
  )

  test('host-fs-content-swap-policy', host_fs_content_swap_policy_test)
endif

if not build_host_asan
  executable(
    'nv2a_gpu_replay',
    'nv2a_gpu_replay.cpp',
    include_directories : include_directories('../../src/cxbx/src/hle/d3d8', '../../src/cxbx/src/hle/runtime'),
    dependencies : [cxbx_hle_d3d8_vulkan_dep, cxbx_nv2a_capture_dep, cxbx_vsh_host_dep,
                    cxbx_nv2a_pgraph_state_dep, meson.get_compiler('cpp').find_library('user32')],
  )
  # Production GPU integration, opt-in through CXBX_TEST_VULKAN=1. No guest
  # runtime or D3D8 dependency; disabled runs report Meson's skip code 77.
  host_vulkan_renderer_test = executable(
    'host_vulkan_renderer_test',
    'vulkan_renderer.cpp',
    include_directories : include_directories('../../src/cxbx/src/hle/d3d8'),
    dependencies : [cxbx_hle_d3d8_vulkan_dep, cxbx_nv2a_pgraph_state_dep,
                    meson.get_compiler('cpp').find_library('user32')],
  )
  foreach scenario : ['vertex', 'index', 'backbuffer', 'target', 'target_write', 'combiner', 'combiner_logic', 'bump', 'fog', 'depth', 'stencil', 'cube', 'shadow', 'volume', 'sampling', 'descriptors', 'raster', 'state_block', 'lifetime', 'present', 'overlay', 'cpu_fallback']
    test('host-vulkan-' + scenario, host_vulkan_renderer_test,
      args : [scenario], suite : 'vulkan-gpu', timeout : 30, is_parallel : false)
  endforeach
endif
