project('rtaudio', 'cpp', default_options : ['cpp_std=c++20'])

cpp = meson.get_compiler('cpp')
libs = []
if host_machine.system() == 'windows'
  backend = '-D__WINDOWS_WASAPI__'
  foreach name : ['ksuser', 'mfplat', 'mfuuid', 'wmcodecdspuuid', 'winmm', 'ole32', 'uuid']
    libs += cpp.find_library(name)
  endforeach
elif host_machine.system() == 'linux'
  backend = '-D__LINUX_ALSA__'
  libs = [dependency('alsa'), dependency('threads')]
elif host_machine.system() == 'darwin'
  backend = '-D__MACOSX_CORE__'
  libs = [dependency('appleframeworks', modules : ['CoreAudio', 'CoreFoundation', 'AudioToolbox'])]
else
  error('Unsupported RtAudio host')
endif

rtaudio = static_library('rtaudio', 'RtAudio.cpp', cpp_args : [backend], dependencies : libs)
rtaudio_license = files('LICENSE')[0]
rtaudio_dep = declare_dependency(link_with : rtaudio, include_directories : include_directories('.'),
                                 dependencies : libs)
