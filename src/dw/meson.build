dw_sources = files([
  'dw_status_events.c'
])

if use_udev
  dw_sources += files([
    'dw_common.c',
    'dw_main.c',
    'dw_poll.c',
    'dw_watch_poll.c',
    'dw_watch_udev.c',
    'dw_dref.c',
    'dw_udev2.c',
    'dw_worker.c',
    'dw_services.c'
  ])

  if use_x11
    dw_sources += files([
      'dw_xevent.c',
      'dw_watch_x11.c'
    ])
  endif
endif

dw_deps = [glib_dep, gio_dep, jansson_dep]
if use_drm
  dw_deps += libdrm_dep
endif
if use_udev
  dw_deps += udev_dep
endif
if use_x11
  dw_deps += x11_deps
endif

libdw = static_library(
  'dw',
  dw_sources,
  include_directories: project_inc,
  dependencies: dw_deps,
)

dw_dep = declare_dependency(
  link_with: libdw,
  include_directories: project_inc,
  dependencies: dw_deps
)