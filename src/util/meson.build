util_inc = include_directories('.')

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

if not use_targetbsd
  util_sources += files([
    'sysfs_filter_functions.c',
    'sysfs_i2c_util.c'
  ])
endif

# -----------------------------
# Device ID backend
# -----------------------------

if use_usb or use_envcmds
  util_sources += files('device_id_util.c')
endif

# -----------------------------
# Optional subsystems
# -----------------------------

if use_udev
  util_sources += files([
    'udev_usb_util.c',
    'udev_util.c',
    'udev_i2c_util.c'
  ])
endif

if use_failsim
  util_sources += files('failsim.c')
endif

if use_drm
  util_sources += files([
    'libdrm_util.c',
    'libdrm_aux_util.c'
  ])
endif

if use_dbus
  util_sources += files('dbus_util.c')
endif

if use_systemd
  util_sources += files('systemd_util.c')
endif

if use_x11
  util_sources += files('x11_util.c')
endif

# -----------------------------
# Library
# -----------------------------

util_deps = [glib_dep, jansson_dep]
if use_dbus
  util_deps += [gio_dep, gobj_dep]
endif
if use_usb
  util_deps += usb_dep
endif
if use_udev
  util_deps += udev_dep
endif
if use_drm
  util_deps += libdrm_dep
endif
if use_systemd
  util_deps += systemd_dep
endif
if use_x11
  util_deps += x11_deps
endif

libutil = static_library(
  'util',
  util_sources,
  include_directories: project_inc + [util_inc],
  dependencies: util_deps
)

util_dep = declare_dependency(
  link_with: libutil,
  include_directories: project_inc + [util_inc],
  dependencies: util_deps
)
