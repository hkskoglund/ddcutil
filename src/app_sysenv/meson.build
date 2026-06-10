if use_envcmds
  app_sysenv_sources = files([
    'app_sysenv_services.c',
    'query_sysenv.c',
    'query_sysenv_access.c',
    'query_sysenv_base.c',
    'query_sysenv_dmidecode.c',
    'query_sysenv_i2c.c',
    'query_sysenv_logs.c',
    'query_sysenv_modules.c',
    'query_sysenv_procfs.c',
    'query_sysenv_sysfs_common.c',
    'query_sysenv_original_sys_scans.c',
    'query_sysenv_detailed_bus_pci_devices.c',
    'query_sysenv_simplified_sys_bus_pci_devices.c',
    'query_sysenv_sysfs.c',
    'query_sysenv_xref.c',
  ])

  if use_usb
    app_sysenv_sources += files('query_sysenv_usb.c')
  endif

  if use_drm
    app_sysenv_sources += files('query_sysenv_drm.c')
  endif

  app_sysenv_inc = project_inc

  app_sysenv_deps = [glib_dep]
  if use_drm
    app_sysenv_deps += libdrm_dep
  endif

  libappsysenv = static_library('appsysenv',
    app_sysenv_sources,
    include_directories: app_sysenv_inc,
    dependencies: app_sysenv_deps,
    install: false
  )

  app_sysenv_dep = declare_dependency(
    link_with: libappsysenv,
    include_directories: app_sysenv_inc,
    dependencies: app_sysenv_deps
  )
endif