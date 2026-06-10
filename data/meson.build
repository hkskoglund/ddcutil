# Data and configuration files installation

install_lib_only = get_option('install_lib_only')

if not install_lib_only
  # Resource files
  install_data('etc/modprobe.d/nvidia-i2c.conf',
    install_dir: get_option('sysconfdir') / 'modprobe.d'
  )
  install_data('etc/udev/rules.d/60-ddcutil-i2c.rules',
    install_dir: get_option('sysconfdir') / 'udev' / 'rules.d'
  )
  install_data('etc/udev/rules.d/60-ddcutil-usb.rules',
    install_dir: get_option('sysconfdir') / 'udev' / 'rules.d'
  )
  install_data('etc/X11/xorg.conf.d/90-nvidia-i2c.conf',
    install_dir: get_option('sysconfdir') / 'X11' / 'xorg.conf.d'
  )

  # Udev rules (installed relative to prefix per Makefile.am logic)
  install_data('usr/lib/udev/rules.d/60-ddcutil-i2c.rules',
    install_dir: get_option('libdir') / 'udev' / 'rules.d'
  )

  # Kernel modules load configuration
  install_data('usr/lib/modules-load.d/ddcutil.conf',
    install_dir: get_option('libdir') / 'modules-load.d'
  )

  # CMake Find module
  if get_option('lib')
    install_data('cmake/ddcutil/FindDDCUtil.cmake',
      install_dir: get_option('libdir') / 'cmake' / 'ddcutil'
    )
  endif
endif

# Pkg-config file generation
pkg_conf = configuration_data({
  'prefix': get_option('prefix'),
  'exec_prefix': '${prefix}',
  'libdir': '${prefix}' / get_option('libdir'),
  'includedir': '${prefix}' / get_option('includedir'),
  'VERSION': meson.project_version(),
  'PACKAGE': meson.project_name(),
  'REQUIRED_PACKAGES': ', '.join(required_pkgs),
})

configure_file(
  input: 'ddcutil.pc.in',
  output: 'ddcutil.pc',
  configuration: pkg_conf,
  install: get_option('lib'),
  install_dir: get_option('libdir') / 'pkgconfig'
)