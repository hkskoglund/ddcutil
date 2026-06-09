project('ddcutil', 'c',
  version: '2.2.7',
  meson_version: '>= 0.58.0',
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
lib_soversion = (lt_current - lt_age).to_string()

# Mandatory Dependencies
glib_dep = dependency('glib-2.0', version: '>= 2.40')
required_pkgs = ['glib-2.0 >= 2.40', 'gio-2.0', 'gobject-2.0']

jansson_dep = dependency('jansson', version: '>= 2.0')
required_pkgs += 'jansson >= 2.0'

acl_dep = dependency('libacl')
required_pkgs += 'libacl'

# Optional Dependencies
udev_dep   = dependency('libudev', required: get_option('udev'))
usb_dep    = dependency('libusb-1.0', version: '>= 1.0.15', required: get_option('usb'))
libdrm_dep = dependency('libdrm', version: '>= 2.4.67', required: get_option('drm'))
gio_dep    = dependency('gio-2.0', required: get_option('dbus'))
gobj_dep   = dependency('gobject-2.0', required: get_option('dbus'))

x11_opt = get_option('x11')
x11_deps = []
if not x11_opt.disabled()
  dep_x11    = dependency('x11', required: x11_opt)
  dep_xext   = dependency('xext', required: x11_opt)
  dep_xrandr = dependency('xrandr', required: x11_opt)
  if dep_x11.found() and dep_xext.found() and dep_xrandr.found()
    x11_deps = [dep_x11, dep_xext, dep_xrandr]
    required_pkgs += ['x11', 'xrandr', 'xext']
  endif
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

if get_option('asan')
  add_project_arguments(['-fsanitize=address', '-fno-omit-frame-pointer'], language: 'c')
  add_link_arguments('-fsanitize=address', language: 'c')
endif

# -----------------------------
# Options & Variables
# -----------------------------
use_usb                  = usb_dep.found()
use_udev                 = udev_dep.found()
use_dbus                 = gio_dep.found() and gobj_dep.found()
use_drm                  = libdrm_dep.found()
use_x11                  = x11_deps.length() > 0
use_envcmds              = get_option('envcmds')
use_testcases            = get_option('testcases')
install_lib_only         = get_option('install_lib_only')
use_lib                  = get_option('lib')
use_targetbsd            = get_option('targetbsd')
use_failsim              = get_option('failsim')
use_build_timestamp      = get_option('build_timestamp')
use_systemd              = get_option('systemd')

if usb_dep.found()
  required_pkgs += 'libusb-1.0 >= 1.0.15'
endif
if libdrm_dep.found()
  required_pkgs += 'libdrm >= 2.4.67'
endif

use_watch_displays       = get_option('watch-displays')
use_static_functions_visible = get_option('static-functions-visible')

if not use_drm and use_watch_displays
  warning('DRM disabled, forcing display watch disabled')
  use_watch_displays = false
endif

conf_data = configuration_data()
conf_data.set_quoted('PACKAGE_NAME', meson.project_name())
conf_data.set_quoted('PACKAGE_VERSION', meson.project_version())
conf_data.set_quoted('VERSION', meson.project_version())
conf_data.set_quoted('VERSION_VSUFFIX', 'DEV')

version_array = meson.project_version().split('.')
conf_data.set('VERSION_VMAJOR', version_array[0].to_int())
conf_data.set('VERSION_VMINOR', version_array[1].to_int())
conf_data.set('VERSION_VMICRO', version_array[2].to_int())

if use_targetbsd
  conf_data.set('TARGET_BSD', 1)
else
  conf_data.set('TARGET_LINUX', 1)
endif

if use_lib
  conf_data.set('BUILD_SHARED_LIB', 1)
endif
if use_usb
  conf_data.set('ENABLE_USB', 1)
endif
if use_udev
  conf_data.set('ENABLE_UDEV', 1)
endif
if use_dbus
  conf_data.set('USE_DBUS', 1)
endif
if use_drm
  conf_data.set('USE_LIBDRM', 1)
endif
if use_watch_displays
  conf_data.set('WATCH_DISPLAYS', 1)
endif
if use_x11
  conf_data.set('USE_X11', 1)
endif
if use_failsim
  conf_data.set('ENABLE_FAILSIM', 1)
endif
if use_systemd
  conf_data.set('USE_SYSTEMD', 1)
endif
if use_build_timestamp
  conf_data.set('BUILD_TIMESTAMP', 1)
endif
if use_envcmds
  conf_data.set('ENABLE_ENVCMDS', 1)
endif
if use_testcases
  conf_data.set('INCLUDE_TESTCASES', 1)
endif
if get_option('asan')
  conf_data.set('WITH_ASAN', 1)
endif
if use_static_functions_visible
  conf_data.set('STATIC_FUNCTIONS_VISIBLE', 1)
endif

configure_file(output: 'config.h', configuration: conf_data)

# Global include paths used by various subdirectories
inc_root = include_directories('.')
internal_inc = include_directories('src')
public_inc = include_directories('src/public')
project_inc = [inc_root, internal_inc, public_inc]

# Project traversal
subdir('src')
subdir('data')
subdir('man')

if not get_option('doxygen').disabled()
  subdir('docs') # docs/meson.build should handle docs/doxygen
endif

summary({
  'USB (libusb)': use_usb,
  'Udev (libudev)': use_udev,
  'DRM (libdrm)': use_drm,
  'X11 (Xrandr)': use_x11,
  'DBus (GDBus/GIO)': use_dbus,
}, section: 'I/O Backends', bool_yn: true)

summary({
  'Environment commands': use_envcmds,
  'Watch displays': use_watch_displays,
  'Systemd support': use_systemd,
  'BSD Target': use_targetbsd,
  'Failure simulation': use_failsim,
  'Static functions visible': use_static_functions_visible,
  'Build timestamp': use_build_timestamp,
  'Config.h generated': true,
}, section: 'Project Features', bool_yn: true)

summary({
  'Build library': use_lib,
  'Install lib only': install_lib_only,
  'Testcases': use_testcases,
  'ASAN': get_option('asan'),
  'Doxygen': get_option('doxygen'),
  'Docbase': get_option('docbase'),
}, section: 'Build Options', bool_yn: true)

summary({
  'Build type': get_option('buildtype'),
  'Library version': lib_version,
  'prefix': get_option('prefix'),
  'libdir': get_option('libdir'),
  'datadir': get_option('datadir'),
}, section: 'Configuration')