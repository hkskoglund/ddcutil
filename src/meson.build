# src/meson.build

# Subdirectories following the traversal logic in src/Makefile.am
subdir('util')
subdir('usb_util')
subdir('base')
subdir('vcp')
subdir('i2c')
subdir('usb')
subdir('dynvcp')
subdir('ddc')
subdir('sysfs')
subdir('cmdline')
subdir('dw')

if use_testcases
  subdir('test')
endif

if use_lib
  subdir('libmain')
endif

if use_envcmds
  subdir('app_sysenv')
endif

subdir('app_ddcutil')

if use_lib
  subdir('sample_clients')
endif

# Installation of public headers (include_HEADERS in Makefile.am)
if use_lib
  install_headers(
    'public/ddcutil_macros.h',
    'public/ddcutil_status_codes.h',
    'public/ddcutil_types.h',
    'public/ddcutil_c_api.h'
  )
endif

internal_deps = [
  ddc_dep,
  dynvcp_dep,
  vcp_dep,
  i2c_dep,
  sysfs_dep,
  util_dep,
  base_dep,
  cmdline_dep,
]

if not install_lib_only
  internal_deps += app_ddcutil_dep
endif

if use_usb
  internal_deps += [usb_lib_dep, usb_util_dep]
endif

if use_udev
  internal_deps += dw_dep
endif

if use_envcmds
  internal_deps += app_sysenv_dep
endif

if use_testcases
  internal_deps += testcases_dep
endif

external_deps = [
  glib_dep,
  jansson_dep,
  acl_dep,
]

if use_udev
  external_deps += udev_dep
endif
if use_usb
  external_deps += usb_dep
endif
if use_drm
  external_deps += libdrm_dep
endif

# Main ddcutil executable
executable('ddcutil',
  'app_ddcutil/main.c',
  dependencies: internal_deps + external_deps,
  install: not install_lib_only,
  pie: true,
  export_dynamic: true,
)
