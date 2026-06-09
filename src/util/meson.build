util_inc = include_directories('.')

# -----------------------------
# Options (MUST come from top-level)
# -----------------------------

usb      = get_option('usb')
udev     = get_option('udev')
dbus     = get_option('dbus')
drm      = get_option('drm')
x11      = get_option('x11')

targetbsd = get_option('targetbsd')
envcmds   = get_option('envcmds')
failsim   = get_option('failsim')
systemd   = get_option('systemd')

# -----------------------------
# Base sources
# -----------------------------

util_sources = files([
  'data_structures.c',
  'ddcutil_config_file.c',
  'debug_util.c',
  'backtrace.c',
  'drm_card_connector_util.c',
  'edid.c',
  'error_info.c',
  'file_util.c',
  'file_util_base.c',
  'glib_util.c',
  'glib_string_util.c',
  'i2c_util.c',
  'linux_util.c',
  'msg_util.c',
  'multi_level_map.c',
  'pnp_ids.c',
  'regex_util.c',
  'report_util.c',
  'simple_ini_file.c',
  'string_util.c',
  'sysfs_util.c',
  'subprocess_util.c',
  'timestamp.c',
  'traced_function_stack.c',
  'utilrpt.c',
  'xdg_util.c'
])

# -----------------------------
# Platform-specific
# -----------------------------

if not targetbsd
  util_sources += files([
    'sysfs_filter_functions.c',
    'sysfs_i2c_util.c'
  ])
endif

# -----------------------------
# Device ID backend
# -----------------------------

if usb or envcmds
  util_sources += files('device_id_util.c')
endif

# -----------------------------
# Optional subsystems
# -----------------------------

if udev
  util_sources += files([
    'udev_i2c_util.c',
    'udev_usb_util.c',
    'udev_util.c'
  ])
endif

if failsim
  util_sources += files('failsim.c')
endif

if drm
  util_sources += files([
    'libdrm_util.c',
    'libdrm_aux_util.c'
  ])
endif

if dbus
  util_sources += files('dbus_util.c')
endif

if systemd
  util_sources += files('systemd_util.c')
endif

if x11
  util_sources += files('x11_util.c')
endif

# -----------------------------
# Library
# -----------------------------

util_deps = [glib_dep, jansson_dep]
if dbus
  util_deps += [gio_dep, gobj_dep]
endif
if usb
  util_deps += usb_dep
endif
if udev
  util_deps += udev_dep
endif
if drm
  util_deps += libdrm_dep
endif
if x11
  util_deps += [x11_dep, xext_dep, xrandr_dep]
endif

libutil = static_library(
  'util',
  util_sources,
  include_directories: [project_inc, util_inc],
  dependencies: util_deps
)

util_dep = declare_dependency(
  link_with: libutil,
  include_directories: [project_inc, util_inc]
)
