if(NOT INSTALL_LIB_ONLY)
  install(FILES
    etc/modprobe.d/nvidia-i2c.conf
    etc/udev/rules.d/60-ddcutil-i2c.rules
    etc/udev/rules.d/60-ddcutil-usb.rules
    etc/X11/xorg.conf.d/90-nvidia-i2c.conf
    DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/modprobe.d
  )

  install(FILES
    usr/lib/udev/rules.d/60-ddcutil-i2c.rules
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/udev/rules.d
  )

  install(FILES
    usr/lib/modules-load.d/ddcutil.conf
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/modules-load.d
  )

  if(BUILD_SHARED_LIB)
    install(FILES cmake/ddcutil/FindDDCUtil.cmake
      DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/ddcutil
    )
  endif()
endif()

install(FILES ${CMAKE_BINARY_DIR}/ddcutil.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
