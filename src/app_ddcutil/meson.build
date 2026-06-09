app_ddcutil_sources = [
  'app_capabilities.c',
  'app_dumpload.c',
  'app_dynamic_features.c',
  'app_experimental.c',
  'app_getvcp.c',
  'app_probe.c',
  'app_ddcutil_services.c',
  'app_setvcp.c',
  'app_vcpinfo.c',
  'app_watch.c',
]

if get_option('envcmds')
  app_ddcutil_sources += 'app_interrogate.c'
endif

libapp_ddcutil = static_library(
  'app_ddcutil',
  app_ddcutil_sources,
  include_directories: include_directories('..', '../public', '../..'),
  dependencies: [glib_dep, libdrm_dep],
)

app_ddcutil_dep = declare_dependency(
  link_with: libapp_ddcutil,
  include_directories: project_inc
)