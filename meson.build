project('ddcutil', 'c',
  version: '2.2.7',
  meson_version: '>= 0.56.0',
  default_options: [
    'c_std=c11',
    'warning_level=1',
    'buildtype=debugoptimized',
  ]
)

# Extract configuration options
usb = get_option('usb')
udev = get_option('udev')
dbus = get_option('dbus')
x11 = get_option('x11')
drm = get_option('drm')
envcmds = get_option('envcmds')
testcases = get_option('testcases')
install_lib_only = get_option('install_lib_only')

# Dependency discovery
glib_dep = dependency('glib-2.0')
jansson_dep = dependency('jansson')
udev_dep = dependency('libudev', required: udev)
usb_dep = dependency('libusb-1.0', version: '>= 1.0.15', required: usb)
libdrm_dep = dependency('libdrm', required: drm)
gio_dep = dependency('gio-2.0', required: dbus)
gobj_dep = dependency('gobject-2.0', required: dbus)
x11_dep = dependency('x11', required: x11)
xext_dep = dependency('xext', required: x11)
xrandr_dep = dependency('xrandr', required: x11)
acl_dep = dependency('libacl')

add_project_arguments(
  '-Werror=unused-result',
  '-Wformat-security',
  '-fno-common',
  '-Wimplicit-function-declaration',
  '-Wno-compound-token-split-by-macro',
  '-Wimplicit-fallthrough',
  '-Werror=implicit',
  '-Werror=incompatible-pointer-types',
  '-Werror=int-conversion',
  '-D_GNU_SOURCE',
  language: 'c'
)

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
  subdir('docs')
endif

summary(build_configuration, section: 'Features', bool_yn: true)
summary({
  'Build type': get_option('buildtype'),
  'prefix': get_option('prefix'),
  'libdir': get_option('libdir'),
  'datadir': get_option('datadir'),
}, section: 'Configuration')