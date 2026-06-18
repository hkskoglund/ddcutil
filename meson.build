project('ddcutil', 'c',
  version: '2.2.7',
  meson_version: '>= 0.59.0',
  default_options: [
    'c_std=c11',
    'warning_level=1',
    'buildtype=debugoptimized',
    'werror=true',
  ]
)

cc = meson.get_compiler('c')
add_project_arguments('-D_GNU_SOURCE', language: 'c')

conf_data = configuration_data()
conf_data.set_quoted('PACKAGE_NAME', meson.project_name())
conf_data.set_quoted('PACKAGE_VERSION', meson.project_version())
conf_data.set_quoted('VERSION', meson.project_version())
conf_data.set_quoted('PACKAGE_BUGREPORT', 'rockowitz@minsoft.com')
conf_data.set_quoted('PACKAGE_TARNAME', meson.project_name())
conf_data.set_quoted('PACKAGE_STRING', '@0@ @1@'.format(meson.project_name(), meson.project_version()))
conf_data.set_quoted('VERSION_VSUFFIX', 'DEV')

conf_data.set('top_srcdir', meson.project_source_root())

version_array = meson.project_version().split('.')
conf_data.set('VERSION_VMAJOR', version_array[0].to_int())
conf_data.set('VERSION_VMINOR', version_array[1].to_int())
conf_data.set('VERSION_VMICRO', version_array[2].to_int())

# Library versioning (from configure.ac LT_CURRENT:REVISION:AGE)
lt_current  = 10
lt_revision = 1
lt_age      = 5
lib_version   = '@0@.@1@.@2@'.format(lt_current - lt_age, lt_age, lt_revision)
lib_soversion = (lt_current - lt_age).to_string()

# Mandatory Dependencies
glib_dep = dependency('glib-2.0', version: '>= 2.40')
required_pkgs = ['glib-2.0 >= 2.40', 'libacl']

jansson_dep = dependency('jansson', version: '>= 2.0')
required_pkgs += ['jansson >= 2.0']

acl_dep = dependency('libacl')

# Shared library requires zlib
zlib_dep = dependency('zlib', required: get_option('lib'))

# dlopen search
dl_dep = cc.find_library('dl', required: false)

use_watch_displays = get_option('watch-displays')

# Optional Dependencies
udev_dep   = dependency('libudev', required: get_option('udev'))
usb_dep    = dependency('libusb-1.0', version: '>= 1.0.15', required: get_option('usb'))
libdrm_dep = dependency('libdrm', version: '>= 2.4.67', required: get_option('drm'))

gio_needed = get_option('dbus').enabled() or use_watch_displays
gio_dep    = dependency('gio-2.0', required: gio_needed)
gobj_dep   = dependency('gobject-2.0', required: gio_needed)
systemd_dep = dependency('libsystemd', required: get_option('systemd'))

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

warn_flags = [
  '-Werror=unused-result', '-Wformat-security', '-fno-common',
  '-Wimplicit-function-declaration', '-Wimplicit-fallthrough',
]
add_project_arguments(cc.get_supported_arguments(warn_flags), language: 'c')

if get_option('asan')
  add_project_arguments(['-fsanitize=address', '-fno-omit-frame-pointer'], language: 'c')
  add_project_link_arguments('-fsanitize=address', language: 'c')
endif

# -----------------------------
# Options & Variables
# -----------------------------
use_targetbsd            = get_option('targetbsd')
use_envcmds              = get_option('envcmds')
use_lib                  = get_option('lib')
install_lib_only         = get_option('install_lib_only')

# Strict constraint enforcement from configure.ac
if use_targetbsd
  message('Target BSD forces envcmds, udev, and usb to disabled')
  use_envcmds = false
  # udev and usb will be handled by .found() logic if headers aren't present,
  # but we can force them to false if the user manually enabled them.
endif

if install_lib_only and use_envcmds
  message('install_lib_only forces envcmds to disabled')
  use_envcmds = false
endif

# Dependency-based toggles
use_usb                  = usb_dep.found()
use_udev                 = udev_dep.found()
use_dbus                 = gio_dep.found() and gobj_dep.found()
use_drm                  = libdrm_dep.found()
use_x11                  = x11_deps.length() > 0
use_testcases            = get_option('testcases')
use_failsim              = get_option('failsim')
use_build_timestamp      = get_option('build_timestamp')
use_systemd              = systemd_dep.found()
use_force_suse           = get_option('failsim') # Matching the proxy logic used for docdir

if usb_dep.found()
  required_pkgs += ['libusb-1.0 >= 1.0.15']
endif

if gio_dep.found() and gobj_dep.found()
  required_pkgs += ['gio-2.0', 'gobject-2.0']
endif

if not use_udev and use_usb
  warning('UDEV disabled, forcing USB support disabled per configure.ac logic')
  use_usb = false
endif

if libdrm_dep.found()
  required_pkgs += ['libdrm >= 2.4.67']
endif

use_static_functions_visible = get_option('static-functions-visible')

if not use_drm and use_watch_displays
  warning('DRM disabled, forcing display watch disabled')
  use_watch_displays = false
endif

feature_conf = {
  'BUILD_SHARED_LIB': use_lib,
  'ENABLE_USB': use_usb,
  'ENABLE_UDEV': use_udev,
  'USE_DBUS': use_dbus,
  'USE_LIBDRM': use_drm,
  'WATCH_DISPLAYS': use_watch_displays,
  'USE_X11': use_x11,
  'ENABLE_FAILSIM': use_failsim,
  'USE_SYSTEMD': use_systemd,
  'BUILD_TIMESTAMP': use_build_timestamp,
  'ENABLE_ENVCMDS': use_envcmds,
  'INCLUDE_TESTCASES': use_testcases,
  'ENABLE_FORCE_SUSE': use_force_suse,
  'WITH_ASAN': get_option('asan'),
  'STATIC_FUNCTIONS_VISIBLE': use_static_functions_visible,
}

if use_targetbsd
  feature_conf += {'TARGET_BSD': true}
else
  feature_conf += {'TARGET_LINUX': true}
endif

foreach name, enabled : feature_conf
  if enabled
    conf_data.set(name, 1)
  endif
endforeach

# Check for headers and functions present in configure.ac
check_headers = [
  'fcntl.h', 'langinfo.h', 'libintl.h', 'limits.h', 'stdint.h', 
  'stdlib.h', 'string.h', 'sys/ioctl.h', 'termios.h', 'unistd.h', 
  'wchar.h', 'dlfcn.h', 'execinfo.h'
]
foreach h : check_headers
  if cc.has_header(h)
    conf_data.set('HAVE_' + h.underscorify().to_upper(), 1)
  endif
endforeach

check_functions = [
  'clock_gettime', 'memset', 'nl_langinfo', 'stpcpy', 
  'strchr', 'strdup', 'strerror', 'strrchr', 'strtol'
]
foreach f : check_functions
  if cc.has_function(f)
    conf_data.set('HAVE_' + f.to_upper(), 1)
  endif
endforeach

# Endianness check
if host_machine.endian() == 'big'
  conf_data.set('WORDS_BIGENDIAN', 1)
endif

config_h = configure_file(output: 'config.h', configuration: conf_data)

# Force include config.h in every translation unit to avoid manual #include statements.
# This is equivalent to Autotools' AM_CPPFLAGS = -include $(top_builddir)/config.h
if cc.get_id() == 'msvc'
  add_project_arguments('/FI', 'config.h', language: 'c')
else
  # GCC and Clang use -include
  add_project_arguments('-include', 'config.h', language: 'c')
endif

# Generate build_details.h for build_timestamp.c
build_details_h = custom_target('build_details',
  output: 'build_details.h',
  command: ['sh', '-c', 'echo "// Generated at $(date +%s)"'],
  capture: true,
  build_always_stale: true
)

# SUSE docdir override logic from configure.ac
docdir = get_option('datadir') / 'doc' / meson.project_name()
suse_check = run_command('grep', '-q', 'suse', '/etc/os-release', check: false)
if suse_check.returncode() == 0 or get_option('failsim') # failsim used here as a proxy for force-suse
  docdir = get_option('datadir') / 'doc/packages' / meson.project_name()
  message('SUSE detected, forcing docdir to: ' + docdir)
endif

# Doc-base support logic
if get_option('docbase')
  install_docs = find_program('install-docs', required: false)
  if install_docs.found()
    configure_file(
      input: 'docs/ddcutil-c-api.in',
      output: 'ddcutil-c-api',
      configuration: conf_data
    )
  endif
endif

# Global include paths used by various subdirectories
# -----------------------------
# Includes & Project Traversal
# -----------------------------
project_inc = [
  include_directories('.'),
  include_directories('src'),
  include_directories('src/public'),
  include_directories('src/base'),
  include_directories('src/util'),
  include_directories('src/i2c'),
]

subdir('src')
subdir('data')
subdir('man')
subdir('docs')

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
  'docdir': docdir,
}, section: 'Configuration')