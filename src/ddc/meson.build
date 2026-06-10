ddc_sources = files([
  'ddc_common_init.c',
  'ddc_displays.c',
  'ddc_display_ref_reports.c',
  'ddc_display_selection.c',
  'ddc_dumpload.c',
  'ddc_initial_checks.c',
  'ddc_multi_part_io.c',
  'ddc_output.c',
  'ddc_packet_io.c',
  'ddc_phantom_displays.c',
  'ddc_read_capabilities.c',
  'ddc_save_current_settings.c',
  'ddc_serialize.c',
  'ddc_services.c',
  'ddc_strategy.c',
  'ddc_vcp.c',
  'ddc_vcp_version.c',
  'ddc_try_data.c',
])

libddc = static_library(
  'ddc',
  ddc_sources,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep, jansson_dep],
)

ddc_dep = declare_dependency(
  link_with: libddc,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep, jansson_dep]
)