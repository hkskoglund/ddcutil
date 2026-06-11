core_sources = [
  # util
  'util/data_structures.c', 'util/ddcutil_config_file.c', 'util/debug_util.c',
  'util/backtrace.c', 'util/drm_card_connector_util.c', 'util/edid.c',
  'util/error_info.c', 'util/file_util.c', 'util/file_util_base.c',
  'util/glib_util.c', 'util/glib_string_util.c', 'util/i2c_util.c',
  'util/linux_util.c', 'util/msg_util.c', 'util/multi_level_map.c',
  'util/pnp_ids.c', 'util/regex_util.c', 'util/report_util.c',
  'util/simple_ini_file.c', 'util/string_util.c', 'util/sysfs_util.c',
  'util/subprocess_util.c', 'util/timestamp.c', 'util/traced_function_stack.c',
  'util/utilrpt.c', 'util/xdg_util.c',
  
  # base
  'base/base_services.c', 'base/build_info.c', 'base/build_timestamp.c',
  'base/core.c', 'base/core_per_thread_settings.c', 'base/ddc_command_codes.c',
  'base/ddc_errno.c', 'base/ddc_packets.c', 'base/display_lock.c',
  'base/displays.c', 'base/dsa2.c', 'base/dw_base.c', 'base/dynamic_features.c',
  'base/execution_stats.c', 'base/feature_lists.c', 'base/feature_metadata.c',
  'base/feature_set_ref.c', 'base/flock.c', 'base/i2c_bus_base.c',
  'base/linux_errno.c', 'base/monitor_model_key.c', 'base/monitor_quirks.c',
  'base/per_thread_data.c', 'base/rtti.c', 'base/sleep.c', 'base/stats.c',
  'base/trace_control.c', 'base/tuned_sleep.c', 'base/status_code_mgt.c',
  'base/vcp_version.c', 'base/per_display_data.c', 'base/display_retry_data.c',

  # vcp & dynvcp
  'vcp/parse_capabilities.c', 'vcp/parsed_capabilities_feature.c',
  'vcp/persistent_capabilities.c', 'vcp/vcp_feature_codes.c', 'vcp/vcp_feature_values.c',
  'dynvcp/vcp_feature_set.c', 'dynvcp/dyn_feature_set.c', 
  'dynvcp/dyn_parsed_capabilities.c', 'dynvcp/dyn_feature_codes.c', 'dynvcp/dyn_feature_files.c',

  # i2c & sysfs & cmdline
  'i2c/i2c_bus_core.c', 'i2c/i2c_bus_selector.c', 'i2c/i2c_edid.c', 
  'i2c/i2c_execute.c', 'i2c/i2c_services.c', 'i2c/i2c_strategy_dispatcher.c',
  'sysfs/sysfs_base.c', 'sysfs/sysfs_conflicting_drivers.c', 'sysfs/sysfs_dpms.c',
  'sysfs/sysfs_i2c_info.c', 'sysfs/sysfs_i2c_sys_info.c', 'sysfs/sysfs_sys_drm_connector.c',
  'sysfs/sysfs_top.c', 'sysfs/sysfs_services.c',
  'cmdline/cmd_parser_aux.c', 'cmdline/cmd_parser_goption.c', 'cmdline/parsed_cmd.c',

  # ddc
  'ddc/ddc_common_init.c', 'ddc/ddc_displays.c', 'ddc/ddc_display_ref_reports.c',
  'ddc/ddc_display_selection.c', 'ddc/ddc_dumpload.c', 'ddc/ddc_initial_checks.c',
  'ddc/ddc_multi_part_io.c', 'ddc/ddc_output.c', 'ddc/ddc_packet_io.c',
  'ddc/ddc_phantom_displays.c', 'ddc/ddc_read_capabilities.c', 'ddc/ddc_save_current_settings.c',
  'ddc/ddc_serialize.c', 'ddc/ddc_services.c', 'ddc/ddc_strategy.c',
  'ddc/ddc_vcp.c', 'ddc/ddc_vcp_version.c', 'ddc/ddc_try_data.c',
  'dw/dw_status_events.c'
]

if not use_targetbsd
  core_sources += ['util/sysfs_filter_functions.c', 'util/sysfs_i2c_util.c']
endif
if use_usb or use_envcmds
  core_sources += ['util/device_id_util.c']
endif
if use_usb
  core_sources += [
    'usb/usb_base.c', 'usb/usb_displays.c', 'usb/usb_edid.c', 'usb/usb_services.c', 'usb/usb_vcp.c',
    'usb_util/usb_hid_common.c', 'usb_util/hiddev_reports.c', 'usb_util/hiddev_util.c',
    'usb_util/hidraw_util.c', 'usb_util/libusb_reports.c', 'usb_util/libusb_util.c',
    'usb_util/base_hid_report_descriptor.c', 'usb_util/hid_report_descriptor.c'
  ]
endif
if use_udev
  core_sources += [
    'util/udev_usb_util.c', 'util/udev_util.c', 'util/udev_i2c_util.c',
    'dw/dw_common.c', 'dw/dw_main.c', 'dw/dw_poll.c', 'dw/dw_watch_poll.c',
    'dw/dw_watch_udev.c', 'dw/dw_dref.c', 'dw/dw_udev2.c', 'dw/dw_worker.c', 'dw/dw_services.c'
  ]
  if use_x11
    core_sources += ['dw/dw_xevent.c', 'dw/dw_watch_x11.c']
  endif
endif
if use_drm
  core_sources += ['base/drm_connector_state.c', 'util/libdrm_util.c', 'util/libdrm_aux_util.c']
endif
if use_dbus
  core_sources += ['util/dbus_util.c']
endif
if use_systemd
  core_sources += ['util/systemd_util.c']
endif
if use_failsim
  core_sources += ['util/failsim.c']
endif
if use_x11
  core_sources += ['util/x11_util.c']
endif

if use_testcases
  core_sources += ['test/i2c/i2c_testutil.c', 'test/testcase_table.c', 'test/testcases.c']
else
  core_sources += ['test/testcase_mock_table.c']
endif

core_deps = [glib_dep, jansson_dep, acl_dep]
if use_udev
  core_deps += udev_dep
endif
if use_usb
  core_deps += usb_dep
endif
if use_drm
  core_deps += libdrm_dep
endif
if use_dbus
  core_deps += [gio_dep, gobj_dep]
endif
if use_systemd
  core_deps += systemd_dep
endif
if use_x11
  core_deps += x11_deps
endif

libcore_internal = static_library('core_internal',
  [core_sources, build_details_h],
  include_directories: project_inc,
  dependencies: core_deps,
  install: false
)

if use_lib
  libddcutil = shared_library('ddcutil',
    ['libmain/api_base.c', 'libmain/api_displays.c', 'libmain/api_error_info_internal.c',
     'libmain/api_metadata.c', 'libmain/api_feature_access.c', 'libmain/api_capabilities.c',
     'libmain/api_services_internal.c'],
    include_directories: project_inc,
    dependencies: core_deps,
    link_with: libcore_internal,
    soversion: lib_soversion,
    version: lib_version,
    install: true
  )
  install_headers('public/ddcutil_macros.h', 'public/ddcutil_status_codes.h',
                  'public/ddcutil_types.h', 'public/ddcutil_c_api.h')

  sample_programs = {
    'laclient': 'sample_clients/clmain.c',
    'demo_capabilities': 'sample_clients/demo_capabilities.c',
    'demo_display_selection': 'sample_clients/demo_display_selection.c',
    'demo_feature_list': 'sample_clients/demo_feature_list.c',
    'demo_get_set_vcp': 'sample_clients/demo_get_set_vcp.c',
    'demo_global_settings': 'sample_clients/demo_global_settings.c',
    'demo_profile_features': 'sample_clients/demo_profile_features.c',
    'demo_redirection': 'sample_clients/demo_redirection.c',
    'demo_vcpinfo': 'sample_clients/demo_vcpinfo.c',
  }

  foreach name, src : sample_programs
    executable(name, src,
      include_directories: project_inc,
      link_with: libddcutil,
      dependencies: glib_dep,
      c_args: ['-Wall'],
      pie: true,
      install: false
    )
  endforeach
endif

if not install_lib_only
  app_sources = ['app_ddcutil/app_capabilities.c', 'app_ddcutil/app_dumpload.c',
                 'app_ddcutil/app_dynamic_features.c', 'app_ddcutil/app_experimental.c',
                 'app_ddcutil/app_getvcp.c', 'app_ddcutil/app_probe.c',
                 'app_ddcutil/app_ddcutil_services.c', 'app_ddcutil/app_setvcp.c',
                 'app_ddcutil/app_vcpinfo.c', 'app_ddcutil/app_watch.c']
  if use_envcmds
    app_sources += [
      'app_ddcutil/app_interrogate.c', 'app_sysenv/app_sysenv_services.c',
      'app_sysenv/query_sysenv.c', 'app_sysenv/query_sysenv_access.c',
      'app_sysenv/query_sysenv_base.c', 'app_sysenv/query_sysenv_sysfs.c',
      'app_sysenv/query_sysenv_dmidecode.c', 'app_sysenv/query_sysenv_i2c.c',
      'app_sysenv/query_sysenv_logs.c', 'app_sysenv/query_sysenv_modules.c',
      'app_sysenv/query_sysenv_procfs.c', 'app_sysenv/query_sysenv_sysfs_common.c',
      'app_sysenv/query_sysenv_original_sys_scans.c', 'app_sysenv/query_sysenv_detailed_bus_pci_devices.c',
      'app_sysenv/query_sysenv_simplified_sys_bus_pci_devices.c', 'app_sysenv/query_sysenv_xref.c'
    ]
    if use_usb
      app_sources += ['app_sysenv/query_sysenv_usb.c']
    endif
    if use_drm
      app_sources += ['app_sysenv/query_sysenv_drm.c']
    endif
  endif

  executable('ddcutil', ['app_ddcutil/main.c', app_sources],
    include_directories: project_inc,
    dependencies: core_deps,
    link_with: libcore_internal,
    install: true,
    pie: true,
    export_dynamic: true
  )
endif
