sharedlib_sources = [
  'api_base.c',
  'api_displays.c',
  'api_error_info_internal.c',
  'api_metadata.c',
  'api_feature_access.c',
  'api_capabilities.c',
  'api_services_internal.c',
]

libddcutil_deps = [glib_dep, jansson_dep, acl_dep]
libddcutil_links = [
  libutil,
  libbase,
  libddc,
  libvcp,
  libsysfs,
  libi2c,
  libdynvcp,
  libdw,
  libcmdline,
]

# Libtool versioning from configure.ac:
# LT_CURRENT=10
# LT_REVISION=1
# LT_AGE=5
#
# SONAME (soversion) is calculated as CURRENT - AGE
# Full library version string is calculated as (CURRENT - AGE).AGE.REVISION
libtool_current = 10
libtool_revision = 1
libtool_age = 5

if usb
  libddcutil_deps += usb_dep
endif

if get_option('x11')
  x11_dep = dependency('x11')
  xrandr_dep = dependency('xrandr')
  xext_dep = dependency('xext')
  libddcutil_deps += [x11_dep, xrandr_dep, xext_dep]
endif

if get_option('drm')
  libddcutil_deps += libdrm_dep
endif

if get_option('udev')
  udev_dep = dependency('libudev')
  libddcutil_deps += udev_dep
endif

if get_option('usb')
  libddcutil_links += libusb
endif

libddcutil = shared_library(
  'libddcutil',
  sharedlib_sources,
  include_directories: include_directories('..', '../public', '../..'),
  dependencies: libddcutil_deps,
  link_with: libddcutil_links,
  name_prefix: '',
  # The SONAME (API version)
  soversion: (libtool_current - libtool_age).to_string(),
  # The full library version
  version: '@0@.@1@.@2@'.format(libtool_current - libtool_age, libtool_age, libtool_revision),
  install: true
)