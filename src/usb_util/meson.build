usb_util_sources = files([
  'usb_hid_common.c',
  'hiddev_reports.c',
  'hiddev_util.c',
  'hidraw_util.c',
  'libusb_reports.c',
  'libusb_util.c',
  'base_hid_report_descriptor.c',
  'hid_report_descriptor.c',
])

if use_usb
  libusbutil = static_library(
    'usbutil',
    usb_util_sources,
    include_directories: project_inc,
    dependencies: [glib_dep],
  )

  usb_util_dep = declare_dependency(
    link_with: libusbutil,
    include_directories: project_inc,
    dependencies: [glib_dep]
  )
endif
