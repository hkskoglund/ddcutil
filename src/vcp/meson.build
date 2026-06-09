vcp_sources = [
  'parse_capabilities.c',
  'parsed_capabilities_feature.c',
  'persistent_capabilities.c',
  'vcp_feature_codes.c',
  'vcp_feature_values.c',
]

libvcp = static_library(
  'vcp',
  vcp_sources,
  include_directories: include_directories('..', '../public', '../..'),
  dependencies: [glib_dep],
)

vcp_dep = declare_dependency(
  link_with: libvcp,
  include_directories: project_inc
)