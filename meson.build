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
lt_revision = 0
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

if get_option('asan')
  add_project_arguments(['-fsanitize=address', '-fno-omit-frame-pointer'], language: 'c')
  add_link_arguments('-fsanitize=address', language: 'c')
endif

# -----------------------------
# Options & Variables
# -----------------------------
usb                      = get_option('usb')
udev                     = get_option('udev')
dbus                     = get_option('dbus')
drm                      = get_option('drm')
x11                      = get_option('x11')
envcmds                  = get_option('envcmds')
testcases                = get_option('testcases')
install_lib_only         = get_option('install_lib_only')
lib                      = get_option('lib')
targetbsd                = get_option('targetbsd')
failsim                  = get_option('failsim')
systemd                  = get_option('systemd')
watch_displays           = get_option('watch-displays')
static_functions_visible = get_option('static-functions-visible')

if not drm and watch_displays
  warning('DRM disabled, forcing display watch disabled')
  watch_displays = false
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

if targetbsd
  conf_data.set('TARGET_BSD', 1)
else
  conf_data.set('TARGET_LINUX', 1)
endif

if lib
  conf_data.set('BUILD_SHARED_LIB', 1)
endif
if usb
  conf_data.set('ENABLE_USB', 1)
endif
if udev
  conf_data.set('ENABLE_UDEV', 1)
endif
if dbus
  conf_data.set('USE_DBUS', 1)
endif
if drm
  conf_data.set('USE_LIBDRM', 1)
endif
if watch_displays
  conf_data.set('WATCH_DISPLAYS', 1)
endif
if x11
  conf_data.set('USE_X11', 1)
endif
if failsim
  conf_data.set('ENABLE_FAILSIM', 1)
endif
if systemd
  conf_data.set('USE_SYSTEMD', 1)
endif
if get_option('build_timestamp')
  conf_data.set('BUILD_TIMESTAMP', 1)
endif
if envcmds
  conf_data.set('ENABLE_ENVCMDS', 1)
endif
if testcases
  conf_data.set('INCLUDE_TESTCASES', 1)
endif
if get_option('asan')
  conf_data.set('WITH_ASAN', 1)
endif
if static_functions_visible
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

if get_option('doxygen')
  subdir('docs') # docs/meson.build should handle docs/doxygen
endif

summary({
  'USB': usb,
  'Udev': udev,
  'DBus': dbus,
  'DRM': drm,
  'X11': x11,
  'Env commands': envcmds,
  'Testcases': testcases,
  'Install lib only': install_lib_only,
  'Build library': lib,
  'Systemd support': systemd,
  'BSD Target': targetbsd,
  'Watch displays': watch_displays,
  'Static functions visible': static_functions_visible,
  'Failure simulation': failsim,
  'ASAN': get_option('asan'),
  'Doxygen': get_option('doxygen'),
  'Docbase': get_option('docbase'),
  'Config.h generated': true,
  'Build timestamp': get_option('build_timestamp'),
}, section: 'Features', bool_yn: true)
summary({
  'Build type': get_option('buildtype'),
  'Library version': lib_version,
  'prefix': get_option('prefix'),
  'libdir': get_option('libdir'),
  'datadir': get_option('datadir'),
}, section: 'Configuration')