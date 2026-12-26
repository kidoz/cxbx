# These tests boot an original guest, separate from the host-only contracts.
asm = find_program('as', required : false)
linker = find_program('ld', required : false)
if asm.found() and linker.found() and host_machine.cpu_family() == 'x86_64'
  storage_object = custom_target('storage_object', input : 'storage.s', output : 'storage.o',
    command : [asm, '--32', '@INPUT@', '-o', '@OUTPUT@'])
  storage_xbe = custom_target('storage_xbe', input : storage_object, output : 'storage.xbe',
    command : [linker, '-m', 'elf_i386', '--oformat', 'binary', '-Ttext', '0x10000', '@INPUT@', '-o', '@OUTPUT@'])
  python = import('python').find_installation()
  guest_args = [files('run_storage.py'), portable_runner, storage_xbe]
  test('portable-storage', python, args : guest_args, suite : 'guest')
  if have_sdl_input
    test('portable-window', python, args : guest_args + ['--window'], env : ['SDL_VIDEO_DRIVER=dummy'], suite : 'guest')
  endif
endif
