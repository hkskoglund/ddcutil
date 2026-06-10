cmdline_sources = files([
  'cmd_parser_aux.c',
  'cmd_parser_goption.c',
  'parsed_cmd.c',
])

libcmdline = static_library(
  'cmdline',
  cmdline_sources,
  include_directories: project_inc,
  dependencies: [glib_dep],
)

cmdline_dep = declare_dependency(
  link_with: libcmdline,
  include_directories: project_inc,
  dependencies: [glib_dep]
)