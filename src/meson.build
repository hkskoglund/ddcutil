# src/meson.build

# Subdirectories following the traversal logic in src/Makefile.am
mandatory_subdirs = [
  'util', 'usb_util', 'base', 'vcp', 'i2c', 'usb',
  'dynvcp', 'ddc', 'sysfs', 'cmdline', 'dw'
]

foreach d : mandatory_subdirs
  subdir(d)
endforeach

if use_lib
  subdir('libmain')
  subdir('sample_clients')
endif

if use_envcmds
  subdir('app_sysenv')
endif

subdir('app_ddcutil')

if use_testcases
  subdir('test')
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
  ddc_dep, dynvcp_dep, vcp_dep, i2c_dep,
  sysfs_dep, util_dep, base_dep, cmdline_dep,
]

# Use get_variable with default to safely handle optional internal deps
if not install_lib_only and is_variable('app_ddcutil_dep')
  internal_deps += app_ddcutil_dep
endif

# Note: A cleaner way is to ensure every subdir defines its _dep variable 
# even if it's an empty dependency() if the feature is disabled.

external_deps = [glib_dep, jansson_dep, acl_dep]

if use_usb
  internal_deps += [usb_lib_dep, usb_util_dep]
  external_deps += usb_dep
endif

if use_udev
  internal_deps += dw_dep
  external_deps += udev_dep
endif

if use_envcmds
  internal_deps += app_sysenv_dep
endif

if use_testcases
  internal_deps += testcases_dep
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
