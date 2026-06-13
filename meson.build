project('wall', 'c',
  version : '1.0',
  default_options : ['c_std=gnu11', 'b_lto=true', 'warning_level=2'],
  meson_version : '>= 0.56.0',
)

cc = meson.get_compiler('c')

extra_c_args = []
extra_link_args = []

if get_option('native_build')
  extra_c_args += ['-march=native', '-mtune=native']
endif

if get_option('static_build')
  extra_link_args += ['-static']
endif

is_static = get_option('static_build')
dep_x11 = dependency('x11', static: is_static)
dep_xinerama = dependency('xinerama', static: is_static)
dep_m = cc.find_library('m', required: true)

deps = [dep_x11, dep_xinerama, dep_m]

if get_option('use_mimalloc')
  deps += dependency('mimalloc')
endif

executable('wall',
  'wall.c',
  dependencies : deps,
  c_args : extra_c_args,
  link_args : extra_link_args,
  install : true,
)
