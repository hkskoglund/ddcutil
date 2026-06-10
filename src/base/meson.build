base_sources = files([
  'base_services.c',
  'build_info.c',
  'build_timestamp.c',
  'core.c',
  'core_per_thread_settings.c',
  'ddc_command_codes.c',
  'ddc_errno.c',
  'ddc_packets.c',
  'display_lock.c',
  'displays.c',
  'dsa2.c',
  'dw_base.c',
  'dynamic_features.c',
  'execution_stats.c',
  'feature_lists.c',
  'feature_metadata.c',
  'feature_set_ref.c',
  'flock.c',
  'i2c_bus_base.c',
  'linux_errno.c',
  'monitor_model_key.c',
  'monitor_quirks.c',
  'per_thread_data.c',
  'rtti.c',
  'sleep.c',
  'stats.c',
  'trace_control.c',
  'tuned_sleep.c',
  'status_code_mgt.c',
  'vcp_version.c',
  'per_display_data.c',
  'display_retry_data.c',
])

if use_drm
  base_sources += files('drm_connector_state.c')
endif

# Use custom_target to generate build_details.h, which forces recompilation of build_timestamp.c
# This replaces the Makefile.am rule for build_details.h
build_details_h = custom_target('build_details',
  output: 'build_details.h',
  command: [
    'sh', '-c',
    'echo "// Generated at $(date +%s)"'
  ],
  capture: true,
  build_always_stale: true
)

libbase = static_library(
  'base',
  [base_sources, build_details_h],
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep], # Assuming glib_dep and libdrm_dep are defined in parent meson.build
)

base_dep = declare_dependency(
  link_with: libbase,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep]
)