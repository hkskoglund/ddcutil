sysfs_sources = files([
  'sysfs_base.c',
  'sysfs_conflicting_drivers.c',
  'sysfs_dpms.c',
  'sysfs_i2c_info.c',
  'sysfs_i2c_sys_info.c',
  'sysfs_sys_drm_connector.c',
  'sysfs_top.c',
  'sysfs_services.c',
])

libsysfs = static_library(
  'sysfs',
  sysfs_sources,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep],
)

sysfs_dep = declare_dependency(
  link_with: libsysfs,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep]
)