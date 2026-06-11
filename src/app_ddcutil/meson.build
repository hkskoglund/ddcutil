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

if use_envcmds
  app_ddcutil_sources += ['app_interrogate.c']
endif

app_ddcutil_dep = declare_dependency(
  sources: app_ddcutil_sources,
  include_directories: project_inc,
  dependencies: [glib_dep, libdrm_dep]
)