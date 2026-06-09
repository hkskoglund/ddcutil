dynvcp_sources = [
  'vcp_feature_set.c',
  'dyn_feature_set.c',
  'dyn_parsed_capabilities.c',
  'dyn_feature_codes.c',
  'dyn_feature_files.c',
]

libdynvcp = static_library(
  'dynvcp',
  dynvcp_sources,
  include_directories: include_directories('..', '../public', '../..'),
  dependencies: [glib_dep],
)

dynvcp_dep = declare_dependency(
  link_with: libdynvcp,
  include_directories: project_inc
)