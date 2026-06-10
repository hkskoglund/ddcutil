sharedlib_sources = files([
  'api_base.c',
  'api_displays.c',
  'api_error_info_internal.c',
  'api_metadata.c',
  'api_feature_access.c',
  'api_capabilities.c',
  'api_services_internal.c'
])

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
if use_usb
  libddcutil_deps += usb_dep
endif

if use_x11
  libddcutil_deps += x11_deps
endif

if use_drm
  libddcutil_deps += libdrm_dep
endif

if use_udev
  libddcutil_deps += udev_dep
endif

if use_dbus
  libddcutil_deps += [gio_dep, gobj_dep]
endif

if use_usb
  libddcutil_links += libusb
endif

libddcutil = shared_library(
  'ddcutil',
  sharedlib_sources,
  include_directories: project_inc,
  dependencies: libddcutil_deps,
  link_with: libddcutil_links,
  # The SONAME (API version)
  soversion: lib_soversion,
  # The full library version
  version: lib_version,
  install: true
)