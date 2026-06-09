# Data and configuration files installation

resfiles = [
  'etc/modprobe.d/nvidia-i2c.conf',
  'etc/udev/rules.d/60-ddcutil-i2c.rules',
  'etc/udev/rules.d/60-ddcutil-usb.rules',
  'etc/X11/xorg.conf.d/90-nvidia-i2c.conf',
]

rulesfiles = [
  'usr/lib/udev/rules.d/60-ddcutil-i2c.rules',
]

modulesfiles = [
  'usr/lib/modules-load.d/ddcutil.conf',
]

install_lib_only = get_option('install_lib_only')

if not install_lib_only
  # Resource files
  install_data(resfiles,
    install_dir: get_option('datadir') / 'ddcutil' / 'data'
  )

  # Udev rules (installed relative to prefix per Makefile.am logic)
  install_data(rulesfiles,
    install_dir: 'lib' / 'udev' / 'rules.d'
  )

  # Kernel modules load configuration
  install_data(modulesfiles,
    install_dir: 'lib' / 'modules-load.d'
  )

  # CMake Find module
  if get_option('lib')
    install_data('cmake/ddcutil/FindDDCUtil.cmake',
      install_dir: get_option('libdir') / 'cmake' / 'ddcutil'
    )
  endif
endif

# Pkg-config file generation
pkg_conf = configuration_data()
pkg_conf.set('prefix', get_option('prefix'))
pkg_conf.set('exec_prefix', '${prefix}')
pkg_conf.set('libdir', '${prefix}' / get_option('libdir'))
pkg_conf.set('includedir', '${prefix}' / get_option('includedir'))
pkg_conf.set('VERSION', meson.project_version())
pkg_conf.set('PACKAGE', meson.project_name())
pkg_conf.set('REQUIRED_PACKAGES', '') # Commented out in .pc.in, but required for configuration

configure_file(
  input: 'ddcutil.pc.in',
  output: 'ddcutil.pc',
  configuration: pkg_conf,
  install: not install_lib_only,
  install_dir: get_option('libdir') / 'pkgconfig'
)