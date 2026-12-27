# These tests boot an original guest, separate from the host-only contracts.
if windows_host
  # Clang normally emits COFF on Windows. Target i386 ELF explicitly
  # so LLD can link the same assembly fixtures used on Linux.
  asm = find_program('clang', required : false)
  linker = find_program('ld.lld', required : false)
  asm_args = ['--target=i386-unknown-linux-gnu', '-c']
  link_args = ['--image-base=0']
else
  asm = find_program('as', required : false)
  linker = find_program('ld', required : false)
  asm_args = ['--32']
  link_args = []
endif
if asm.found() and linker.found() and host_machine.cpu_family() == 'x86_64'
  python = import('python').find_installation()
  foreach name : ['storage', 'file_sync', 'rtl', 'threads', 'exceptions', 'dispatch', 'devices', 'services', 'deferred', 'interrupts', 'reboot', 'objects', 'kernel', 'virtual', 'graphics']
    object = custom_target(name + '_object', input : name + '.s', output : name + '.o',
      depend_files : files('xbe.inc'),
      command : [asm, asm_args, '-I', meson.current_source_dir(), '@INPUT@', '-o', '@OUTPUT@'])
    xbe = custom_target(name + '_xbe', input : object, output : name + '.xbe',
      command : [linker, link_args, '-m', 'elf_i386', '--oformat', 'binary', '-Ttext', '0x10000', '@INPUT@', '-o', '@OUTPUT@'])
    if name == 'storage'
      guest_args = [files('run_storage.py'), portable_runner, xbe]
      test('portable-storage', python, args : guest_args, suite : 'guest')
    else
      guest_env = name == 'devices' ? ['CXBX_USB_CONNECT=1', 'CXBX_USB_HID=0',
        'CXBX_INPUT_STATE=0x34,42', 'CXBX_INPUT_STATE_SEQUENCE='] : []
      test('portable-' + name, python, args : [files('run_guest.py'), portable_runner, xbe],
        env : guest_env, suite : 'guest')
      if name == 'devices' and have_sdl_input
        test('portable-audio', python, args : [files('run_guest.py'), portable_runner, xbe, '--audio'],
          env : guest_env + ['SDL_AUDIO_DRIVER=dummy'], suite : 'guest')
      endif
    endif
  endforeach
  if have_sdl_input
    test('portable-window', python, args : guest_args + ['--window'], env : ['SDL_VIDEO_DRIVER=dummy'], suite : 'guest')
  endif
elif windows_host
  warning('Guest fixtures require clang and ld.lld on PATH. Only host tests are available.')
endif
