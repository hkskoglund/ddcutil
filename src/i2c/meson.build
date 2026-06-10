i2c_sources = files([
  'i2c_bus_core.c',
  'i2c_bus_selector.c',
  'i2c_edid.c',
  'i2c_execute.c',
  'i2c_services.c',
  'i2c_strategy_dispatcher.c',
])

i2c_inc = include_directories('.')

libi2c = static_library(
  'i2c',
  i2c_sources,
  include_directories: [project_inc, i2c_inc],
  dependencies: [glib_dep, libdrm_dep],
)

i2c_dep = declare_dependency(
  link_with: libi2c,
  include_directories: [project_inc, i2c_inc],
  dependencies: [glib_dep, libdrm_dep]
)