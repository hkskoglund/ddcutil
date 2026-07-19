set(project_inc
  ${CMAKE_BINARY_DIR}
  ${CMAKE_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/src/public
  ${CMAKE_SOURCE_DIR}/src/base
  ${CMAKE_SOURCE_DIR}/src/util
  ${CMAKE_SOURCE_DIR}/src/i2c
  ${CMAKE_SOURCE_DIR}/src/usb_util
  ${CMAKE_SOURCE_DIR}/src/vcp
  ${CMAKE_SOURCE_DIR}/src/usb
  ${CMAKE_SOURCE_DIR}/src/dynvcp
  ${CMAKE_SOURCE_DIR}/src/ddc
  ${CMAKE_SOURCE_DIR}/src/sysfs
  ${CMAKE_SOURCE_DIR}/src/cmdline
  ${CMAKE_SOURCE_DIR}/src/dw
  ${CMAKE_SOURCE_DIR}/src/app_sysenv
  ${CMAKE_SOURCE_DIR}/src/app_ddcutil
  ${CMAKE_BINARY_DIR}/src/public
)

set(core_sources
  ${CMAKE_BINARY_DIR}/build_details.h
  ${CMAKE_BINARY_DIR}/src/public/ddcutil_macros.h
  util/data_structures.c
  util/ddcutil_config_file.c
  util/debug_util.c
  util/backtrace.c
  util/drm_card_connector_util.c
  util/edid.c
  util/error_info.c
  util/file_util.c
  util/file_util_base.c
  util/glib_util.c
  util/glib_string_util.c
  util/i2c_util.c
  util/linux_util.c
  util/msg_util.c
  util/multi_level_map.c
  util/pnp_ids.c
  util/regex_util.c
  util/report_util.c
  util/simple_ini_file.c
  util/string_util.c
  util/sysfs_util.c
  util/subprocess_util.c
  util/timestamp.c
  util/traced_function_stack.c
  util/utilrpt.c
  util/xdg_util.c
  base/base_services.c
  base/build_info.c
  base/build_timestamp.c
  base/core.c
  base/core_per_thread_settings.c
  base/ddc_command_codes.c
  base/ddc_errno.c
  base/ddc_packets.c
  base/displays.c
  base/dw_base.c
  base/dsa2.c
  base/dynamic_features.c
  base/execution_stats.c
  base/feature_lists.c
  base/feature_metadata.c
  base/feature_set_ref.c
  base/flock.c
  base/i2c_bus_base.c
  base/linux_errno.c
  base/monitor_model_key.c
  base/monitor_quirks.c
  base/per_thread_data.c
  base/rtti.c
  base/sleep.c
  base/stats.c
  base/trace_control.c
  base/tuned_sleep.c
  base/status_code_mgt.c
  base/vcp_version.c
  base/per_display_data.c
  base/display_retry_data.c
  vcp/parse_capabilities.c
  vcp/parsed_capabilities_feature.c
  vcp/persistent_capabilities.c
  vcp/vcp_feature_codes.c
  vcp/vcp_feature_values.c
  dynvcp/vcp_feature_set.c
  dynvcp/dyn_feature_set.c
  dynvcp/dyn_parsed_capabilities.c
  dynvcp/dyn_feature_codes.c
  dynvcp/dyn_feature_files.c
  i2c/i2c_bus_core.c
  i2c/i2c_bus_selector.c
  i2c/i2c_edid.c
  i2c/i2c_execute.c
  i2c/i2c_services.c
  i2c/i2c_strategy_dispatcher.c
  sysfs/sysfs_base.c
  sysfs/sysfs_conflicting_drivers.c
  sysfs/sysfs_sys_drm_connector.c
  sysfs/sysfs_dpms.c
  sysfs/sysfs_i2c_info.c
  sysfs/sysfs_i2c_sys_info.c
  sysfs/sysfs_top.c
  sysfs/sysfs_services.c
  cmdline/cmd_parser_aux.c
  cmdline/cmd_parser_goption.c
  cmdline/parsed_cmd.c
  ddc/ddc_common_init.c
  ddc/ddc_displays.c
  ddc/ddc_display_ref_reports.c
  ddc/ddc_display_selection.c
  ddc/ddc_dumpload.c
  ddc/ddc_initial_checks.c
  ddc/ddc_multi_part_io.c
  ddc/ddc_output.c
  ddc/ddc_packet_io.c
  ddc/ddc_phantom_displays.c
  ddc/ddc_read_capabilities.c
  ddc/ddc_save_current_settings.c
  ddc/ddc_serialize.c
  ddc/ddc_services.c
  ddc/ddc_strategy.c
  ddc/ddc_vcp.c
  ddc/ddc_vcp_version.c
  ddc/ddc_try_data.c
  dw/dw_status_events.c
)

if(NOT TARGET_BSD)
  list(APPEND core_sources util/sysfs_filter_functions.c util/sysfs_i2c_util.c)
endif()

if(USE_USB)
  list(APPEND core_sources
    util/device_id_util.c
    usb/usb_base.c
    usb/usb_displays.c
    usb/usb_edid.c
    usb/usb_services.c
    usb/usb_vcp.c
    usb_util/usb_hid_common.c
    usb_util/hiddev_reports.c
    usb_util/hiddev_util.c
    usb_util/hidraw_util.c
    usb_util/libusb_reports.c
    usb_util/libusb_util.c
    usb_util/base_hid_report_descriptor.c
    usb_util/hid_report_descriptor.c
  )
endif()

if(USE_UDEV)
  list(APPEND core_sources
    util/udev_usb_util.c
    util/udev_util.c
    util/udev_i2c_util.c
    dw/dw_common.c
    dw/dw_main.c
    dw/dw_poll.c
    dw/dw_watch_poll.c
    dw/dw_watch_udev.c
    dw/dw_dref.c
    dw/dw_udev2.c
    dw/dw_worker.c
    dw/dw_services.c
  )
  if(USE_X11)
    list(APPEND core_sources dw/dw_xevent.c dw/dw_watch_x11.c)
  endif()
endif()

if(USE_LIBDRM)
  list(APPEND core_sources base/drm_connector_state.c util/libdrm_util.c util/libdrm_aux_util.c)
endif()

if(USE_X11)
  list(APPEND core_sources util/x11_util.c)
endif()

if(USE_DBUS)
  list(APPEND core_sources util/dbus_util.c)
endif()

if(INCLUDE_TESTCASES)
  list(APPEND core_sources test/i2c/i2c_testutil.c test/testcase_table.c test/testcases.c)
else()
  list(APPEND core_sources test/testcase_mock_table.c)
endif()

add_library(core_internal STATIC ${core_sources})
target_include_directories(core_internal PUBLIC ${project_inc} ${GLIB_INCLUDE_DIRS} ${JANSSON_INCLUDE_DIRS} ${ACL_INCLUDE_DIRS})

target_link_libraries(core_internal PUBLIC
  ${GLIB_LIBRARIES}
  ${JANSSON_LIBRARIES}
  ${ACL_LIBRARIES}
)

if(DL_LIBRARY)
  target_link_libraries(core_internal PUBLIC ${DL_LIBRARY})
endif()

if(USE_USB)
  target_include_directories(core_internal PUBLIC ${LIBUSB_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${LIBUSB_LIBRARIES})
endif()

if(USE_UDEV)
  target_include_directories(core_internal PUBLIC ${UDEV_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${UDEV_LIBRARIES})
endif()

if(USE_DBUS)
  target_include_directories(core_internal PUBLIC ${GIO_INCLUDE_DIRS} ${GOBJECT_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${GIO_LIBRARIES} ${GOBJECT_LIBRARIES})
endif()

if(USE_LIBDRM)
  target_include_directories(core_internal PUBLIC ${LIBDRM_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${LIBDRM_LIBRARIES})
endif()

if(USE_X11)
  target_include_directories(core_internal PUBLIC ${X11_INCLUDE_DIRS} ${XEXT_INCLUDE_DIRS} ${XRANDR_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${X11_LIBRARIES} ${XEXT_LIBRARIES} ${XRANDR_LIBRARIES})
endif()

if(USE_SYSTEMD)
  target_include_directories(core_internal PUBLIC ${SYSTEMD_INCLUDE_DIRS})
  target_link_libraries(core_internal PUBLIC ${SYSTEMD_LIBRARIES})
endif()

option(ENABLE_STRICT_WARNINGS "Enable -Werror for CI/strict builds" OFF)
set(COMMON_COMPILE_OPTIONS
  -Wall
  -Wextra
  -Wshadow
  -Wswitch-default
  -Wswitch-enum
  -Wundef
  -Wcast-align
  -Wmissing-field-initializers
  -std=c11
  -Werror=unused-result
  -Wformat-security
  -fno-common
  #-Wconversion
)

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
  target_compile_options(core_internal PRIVATE ${COMMON_COMPILE_OPTIONS}
    -Wno-compound-token-split-by-macro
    -Wimplicit-fallthrough
    -Wimplicit-function-declaration
    -Werror=implicit
    -Werror=incompatible-pointer-types
    -Werror=int-conversion
    -Wformat=2
    -Wstrict-prototypes
    -Wmissing-prototypes
    -Wold-style-definition
  )
  if(ENABLE_STRICT_WARNINGS)
    target_compile_options(core_internal PRIVATE -Werror)
  endif()
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  target_compile_options(core_internal PRIVATE ${COMMON_COMPILE_OPTIONS}
    -Wimplicit-function-declaration
    -Wimplicit-fallthrough
    -Werror=implicit
    -Werror=incompatible-pointer-types
    -Werror=int-conversion
    -Wformat=2
    -Wstrict-prototypes
    -Wmissing-prototypes
    -Wold-style-definition
  )
  if(ENABLE_STRICT_WARNINGS)
    target_compile_options(core_internal PRIVATE -Werror)
  endif()
else()
  # Fallback conservative set for unknown compilers
  target_compile_options(core_internal PRIVATE
    -Wall -Wextra -Wshadow -std=c11 -fno-common
  )
  if(ENABLE_STRICT_WARNINGS)
    target_compile_options(core_internal PRIVATE -Werror)
  endif()
endif()

if(ENABLE_ASAN)
  target_compile_options(core_internal PRIVATE -fsanitize=address -fno-omit-frame-pointer)
  target_link_libraries(core_internal PRIVATE -fsanitize=address)
endif()

if(BUILD_SHARED_LIB)
  add_library(ddcutil_shared SHARED
    libmain/api_base.c
    libmain/api_displays.c
    libmain/api_error_info_internal.c
    libmain/api_metadata.c
    libmain/api_feature_access.c
    libmain/api_capabilities.c
    libmain/api_services_internal.c
    libmain/powerdevil_dimming.c
  )
  target_include_directories(ddcutil_shared PRIVATE ${project_inc} ${GLIB_INCLUDE_DIRS})
  target_link_libraries(ddcutil_shared PRIVATE core_internal ${GLIB_LIBRARIES} ${ZLIB_LIBRARIES})
  set_target_properties(ddcutil_shared PROPERTIES
    OUTPUT_NAME ddcutil
    VERSION 5.5.1
    SOVERSION 5
  )
  install(TARGETS ddcutil_shared
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  )
endif()

if(NOT INSTALL_LIB_ONLY)
  add_executable(ddcutil app_ddcutil/main.c)
  target_sources(ddcutil PRIVATE
    app_ddcutil/app_capabilities.c
    app_ddcutil/app_dumpload.c
    app_ddcutil/app_dynamic_features.c
    app_ddcutil/app_experimental.c
    app_ddcutil/app_getvcp.c
    app_ddcutil/app_probe.c
    app_ddcutil/app_ddcutil_services.c
    app_ddcutil/app_setvcp.c
    app_ddcutil/app_vcpinfo.c
    app_ddcutil/app_watch.c
  )
  if(ENABLE_ENVCMDS)
    target_sources(ddcutil PRIVATE
      app_ddcutil/app_interrogate.c
      app_sysenv/app_sysenv_services.c
      app_sysenv/query_sysenv.c
      app_sysenv/query_sysenv_access.c
      app_sysenv/query_sysenv_base.c
      app_sysenv/query_sysenv_sysfs.c
      app_sysenv/query_sysenv_dmidecode.c
      app_sysenv/query_sysenv_i2c.c
      app_sysenv/query_sysenv_logs.c
      app_sysenv/query_sysenv_modules.c
      app_sysenv/query_sysenv_procfs.c
      app_sysenv/query_sysenv_sysfs_common.c
      app_sysenv/query_sysenv_original_sys_scans.c
      app_sysenv/query_sysenv_detailed_bus_pci_devices.c
      app_sysenv/query_sysenv_simplified_sys_bus_pci_devices.c
      app_sysenv/query_sysenv_xref.c
    )
    if(USE_USB)
      target_sources(ddcutil PRIVATE app_sysenv/query_sysenv_usb.c)
    endif()
    if(USE_LIBDRM)
      target_sources(ddcutil PRIVATE app_sysenv/query_sysenv_drm.c)
    endif()
  endif()
  target_include_directories(ddcutil PRIVATE ${project_inc} ${GLIB_INCLUDE_DIRS})
  target_link_libraries(ddcutil PRIVATE core_internal ${GLIB_LIBRARIES})
  
  # Add position-independent executable flag (portable across GCC/Clang)
  check_c_compiler_flag("-pie" HAS_PIE)
  if(HAS_PIE)
    target_compile_options(ddcutil PRIVATE -pie)
    target_link_options(ddcutil PRIVATE -pie)
  endif()
  
  # Export symbols for dynamic linking (GNU ld specific, but widely supported)
  # Using LINKER: prefix to work with all linkers that support this feature
  if(UNIX AND NOT APPLE)  # Linux and BSD but not macOS
    target_link_options(ddcutil PRIVATE "LINKER:--export-dynamic")
  endif()
  install(TARGETS ddcutil RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BUILD_SHARED_LIB)
  install(FILES
    ${CMAKE_BINARY_DIR}/src/public/ddcutil_macros.h
    ${CMAKE_SOURCE_DIR}/src/public/ddcutil_status_codes.h
    ${CMAKE_SOURCE_DIR}/src/public/ddcutil_types.h
    ${CMAKE_SOURCE_DIR}/src/public/ddcutil_c_api.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  )
endif()

install(FILES ${CMAKE_BINARY_DIR}/config.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
