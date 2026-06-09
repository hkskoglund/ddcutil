usb_sources = [
  'usb_base.c',
  'usb_displays.c',
  'usb_edid.c',
  'usb_services.c',
  'usb_vcp.c',
]

if use_usb
  libusb = static_library(
    'usb',
    usb_sources,
    include_directories: include_directories('..', '../public', '../..'),
    dependencies: [glib_dep, usb_dep],
    link_with: libusbutil,
  )

  usb_lib_dep = declare_dependency(
    link_with: libusb,
    include_directories: project_inc
  )
endif