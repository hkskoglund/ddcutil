usb_util_sources = [
  'usb_hid_common.c',
  'hiddev_reports.c',
  'hiddev_util.c',
  'hidraw_util.c',
  'libusb_reports.c',
  'libusb_util.c',
  'base_hid_report_descriptor.c',
  'hid_report_descriptor.c',
]

if get_option('usb')
  libusbutil = static_library(
    'usbutil',
    usb_util_sources,
    include_directories: include_directories('..', '../public', '../..'),
    dependencies: [glib_dep],
  )

  usb_util_dep = declare_dependency(
    link_with: libusbutil,
    include_directories: project_inc
  )
endif
