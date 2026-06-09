cmdline_sources = [
  'cmd_parser_aux.c',
  'cmd_parser_goption.c',
  'parsed_cmd.c',
]

libcmdline = static_library(
  'cmdline',
  cmdline_sources,
  include_directories: include_directories('..', '../public', '../..'),
  dependencies: [glib_dep],
)

cmdline_dep = declare_dependency(
  link_with: libcmdline,
  include_directories: project_inc
)