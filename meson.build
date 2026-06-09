project('ddcutil', 'c',
  version: '2.2.7',
  meson_version: '>= 0.56.0',
  default_options: [
    'c_std=c11',
    'warning_level=1',
    'buildtype=debugoptimized',
  ]
)

# Library versioning (from configure.ac LT_CURRENT:REVISION:AGE)
lt_current  = 10
lt_revision = 1
lt_age      = 5
lib_version   = '@0@.@1@.@2@'.format(lt_current - lt_age, lt_age, lt_revision)
lib_soversion = '@0@'.format(lt_current - lt_age)

# Mandatory Dependencies
glib_dep = dependency('glib-2.0', version: '>= 2.40')
jansson_dep = dependency('jansson', version: '>= 2.0')
acl_dep = dependency('libacl')

# Optional Dependencies
udev_dep   = dependency('libudev', required: get_option('udev'))
usb_dep    = dependency('libusb-1.0', version: '>= 1.0.15', required: get_option('usb'))
libdrm_dep = dependency('libdrm', version: '>= 2.4.67', required: get_option('drm'))
gio_dep    = dependency('gio-2.0', required: get_option('dbus'))
gobj_dep   = dependency('gobject-2.0', required: get_option('dbus'))

x11_deps = []
if get_option('x11')
  x11_deps = [dependency('x11'), dependency('xext'), dependency('xrandr')]
endif

add_project_arguments([
  '-D_GNU_SOURCE',
  '-Werror=unused-result',
  '-Wformat-security',
  '-fno-common',
  '-Wimplicit-function-declaration',
  '-Wimplicit-fallthrough',
  '-Werror=implicit',
  '-Werror=incompatible-pointer-types',
  '-Werror=int-conversion',
], language: 'c')

if host_machine.system() == 'linux'
  add_project_arguments('-DTARGET_LINUX', language: 'c')
elif host_machine.system().contains('bsd')
  add_project_arguments('-DTARGET_BSD', language: 'c')
endif

if get_option('asan')
  add_project_arguments(['-fsanitize=address', '-fno-omit-frame-pointer'], language: 'c')
  add_link_arguments('-fsanitize=address', language: 'c')
endif

usb = get_option('usb')
udev = get_option('udev')
dbus = get_option('dbus')
drm = get_option('drm')
x11 = get_option('x11')
envcmds = get_option('envcmds')
testcases = get_option('testcases')
install_lib_only = get_option('install_lib_only')

# It is cleaner to keep dependencies as individual variables for use in targets,
# but you can use a dictionary to organize project metadata for a summary.
build_configuration = {
  'USB support': usb,
  'Udev support': udev,
  'DBus support': dbus,
  'DRM support': drm,
  'X11 support': x11,
  'Environment commands': envcmds,
  'Testcases': testcases,
  'Install lib only': install_lib_only,
}

# Global include paths used by various subdirectories
inc_root = include_directories('.')
internal_inc = include_directories('src')
public_inc = include_directories('src/public')
project_inc = [inc_root, internal_inc, public_inc]

# Project traversal
subdir('src')
subdir('data')
subdir('man')

if get_option('doxygen')
  subdir('docs') # docs/meson.build should handle docs/doxygen
endif

summary({
  'USB': get_option('usb'),
  'Udev': get_option('udev'),
  'DBus': get_option('dbus'),
  'DRM': get_option('drm'),
  'X11': get_option('x11'),
  'Env commands': get_option('envcmds'),
  'Testcases': get_option('testcases'),
  'Install lib only': get_option('install_lib_only'),
}, section: 'Features', bool_yn: true)
summary({
  'Build type': get_option('buildtype'),
  'prefix': get_option('prefix'),
  'libdir': get_option('libdir'),
  'datadir': get_option('datadir'),
}, section: 'Configuration')