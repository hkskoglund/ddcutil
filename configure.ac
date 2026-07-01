#
# ddcutil autotools configure script
#

# Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
# SPDX-License-Identifier: GPL-2.0-or-later

AC_DEFUN([DDC_NOTICE_OPTION_STATE], [
AS_IF([test "x$1" = "xyes"],
  [AC_MSG_NOTICE([$2])],
  [AC_MSG_NOTICE([$3])])
])

AC_DEFUN([DDC_FORCE_DISABLE_IF], [
AS_IF([test "x$[]$1" $2 "xyes" -a "x$[]$3" = "xyes"],
  [ AC_MSG_NOTICE([$4])
    $3=no
  ])
])

###
### Initial Setup
###

AC_PREREQ([2.69])

m4_define([ddcutil_major_version], [2])
m4_define([ddcutil_minor_version], [2])
m4_define([ddcutil_micro_version], [7])
m4_define([ddcutil_version_suffix], ["DEV"])
# m4_ifelse(ddcutil_version_suffix,[], m4_define([ddcutil_version], [a]),define([ddcutil_version],[b]))
m4_define([ddcutil_version], [ddcutil_major_version.ddcutil_minor_version.ddcutil_micro_version])

AC_INIT([ddcutil],[ddcutil_version],[rockowitz@minsoft.com])
AC_USE_SYSTEM_EXTENSIONS

AC_DEFINE( [VERSION_VMAJOR], [ ddcutil_major_version  ], [ddcutil major version] )
AC_DEFINE( [VERSION_VMINOR], [ ddcutil_minor_version  ], [ddcutil minor version] )
AC_DEFINE( [VERSION_VMICRO], [ ddcutil_micro_version  ], [ddcutil micro version] )
AC_DEFINE( [VERSION_VSUFFIX],[ ddcutil_version_suffix ], [ddcutil version suffix] )

AC_SUBST( VERSION_VMAJOR,  [ddcutil_major_version] )
AC_SUBST( VERSION_VMINOR,  [ddcutil_minor_version] )
AC_SUBST( VERSION_VMICRO,  [ddcutil_micro_version] )
AC_SUBST( VERSION_VSUFFIX, [ddcutil_version_suffix] )

AC_ARG_VAR(DBG, [Turn on script debugging messages(0/1)])

AM_CONDITIONAL(WARNINGS_ARE_ERRORS_COND, [test "x$ddcutil_version_suffix" != "x"] )

AS_IF( [test 0$DBG -ne 0],
   AC_MSG_NOTICE([debug messages enabled]),
   AC_MSG_NOTICE([debug messages disabled])
   )

AC_CONFIG_AUX_DIR(config)
AC_CONFIG_SRCDIR([src/util/coredefs.h])
AC_CONFIG_HEADERS([config.h])
AC_CONFIG_MACRO_DIR([m4])

AC_CONFIG_FILES([
	Makefile
	src/Makefile
	man/Makefile
	data/Makefile
	docs/Makefile
	docs/doxygen/Makefile
	src/public/ddcutil_macros.h
	data/ddcutil.pc
  ],
 )

# AC_DEFINE_UNQUOTED([DDCUTIL_MAJOR_VERSION], [$ddcutil_major_version], [ddcutil major version])

AM_INIT_AUTOMAKE([1.14 -Wall -Wno-extra-portability foreign subdir-objects ])

AM_SILENT_RULES([yes])

AM_PROG_AR

PKG_PROG_PKG_CONFIG
required_packages=

# AC_PROG_C99 for CENTOS 7 in OBS, EOL 6/30/2024
m4_version_prereq(2.70, [AC_PROG_CC], [m4_warn([obsolete],
[AC_PROG_CC_C99 is obsolete; use AC_PROG_CC
])dnl
AC_REQUIRE(AC_PROG_CC)])

LT_INIT([disable-static])

AC_SUBST([LIBTOOL_DEPS])

###
### Version specification
###

# libtool versioning - applies to libddcutil
#
# See http://sources.redhat.com/autobook/autobook/autobook_91.html#SEC91 for details
#
# increment;
# CURRENT   If the API or ABI interface has changed (reset REVISION to 0)
# REVISION  If the API and ABI remains the same, but bugs are fixed.
# AGE       backward compatibility (i.e. number of releases prior to current
#           for which this release is backward compatible)
#
# Alternative comments:
#
# Here are a set of rules to help you update your library version
# information:
#
#  1. Start with version information of `0:0:0' for each libtool library.
#  2. Update the version information only immediately before a public
#     release of your software. More frequent updates are unnecessary, and
#     only guarantee that the current interface number gets larger faster.
#  3. If the library source code has changed at all since the last update,
#     then increment revision (`c:r:a' becomes `c:r+1:a').
#  4. If any interfaces have been added, removed, or changed since the last
#     update, increment current, and set revision to 0.
#  5. If any interfaces have been added since the last public release, then
#     increment age.
#  6. If any interfaces have been removed since the last public release,
#     then set age to 0.
#

# The LT_... values are used to create the argument for the --version-info parm.
# Note that this parm is processed differently depending on operating system.
# For Linux, the second and third fields in the shared object name's suffix are
# taken directly from the command line, while the first is calculated as current-age.
# For example, if LT_CURRENT=13, LT_REVISION=4, LT_AGE=4, the geneated parm
# is --version-info "13:1:4", and the generated SO name looks like xxx.so.9.4.1

LT_CURRENT=10
LT_REVISION=1
LT_AGE=5
AC_SUBST(LT_CURRENT)
AC_SUBST(LT_REVISION)
AC_SUBST(LT_AGE)

###
### Recognize command options for configure script
###

###
### Documented options
###

AC_MSG_NOTICE( [Checking configure command options...] )

adl_header_dir=""
AM_CONDITIONAL([HAVE_ADL_COND], [test -n "$adl_header_dir"] )

AC_ARG_ENABLE([lib],
              [ AS_HELP_STRING([--enable-lib=@<:@yes/no@:>@], [Build shared library and clients@<:@default=yes@:>@] )],
              [enable_lib=${enableval}],
              [enable_lib=yes] )
AM_CONDITIONAL([ENABLE_SHARED_LIB_COND], [test "x$enable_lib" = "xyes"] )
AS_IF([test "x$enable_lib" = "xyes"],
      AC_MSG_NOTICE( [lib...              enabled] )
      AC_SUBST(ENABLE_SHARED_LIB_FLAG, 1)
	  AC_DEFINE( [BUILD_SHARED_LIB], [1], [If defined, build shared library.])
     ,
      AC_MSG_NOTICE( [lib...              disabled] )
      AC_SUBST(ENABLE_SHARED_LIB_FLAG, 0)
     )

AC_ARG_ENABLE([install-lib-only],
              [ AS_HELP_STRING([--enable-install-lib-only=@<:@yes/no@:>@], [Install only shared library@<:@default=no@:>@] )],
              [enable_install_lib_only=${enableval}],
              [enable_install_lib_only=no] )
AM_CONDITIONAL([INSTALL_LIB_ONLY_COND], [test "x$enable_install_lib_only" = "xyes"] )
AS_IF([test "x$enable_install_lib_only" = "xyes"],
      AC_MSG_NOTICE( [install_lib_only... enabled] )
     ,
      AC_MSG_NOTICE( [install_lib_only... disabled] )
     )

AS_IF([test "x$enable_lib" = "xno" -a "x$enable_install_lib_only" = "xyes" ],
       AC_MSG_ERROR( [--disable-lib contradicts --enable-install-lib-only] )
   )

AC_ARG_ENABLE([build-timestamp],
              [ AS_HELP_STRING([--enable-build-timestamp=@<:@yes/no@:>@], [Insert build date/time in executables@<:@default=yes@:>@] )],
              [enable_build_timestamp=${enableval}],
              [enable_build_timestamp=yes] )
AM_CONDITIONAL([ENABLE_BUILD_TIMESTAMP_COND], [test "x$enable_build_timestamp" = "xyes"] )
AS_IF([test "x$enable_build_timestamp" = "xyes"],
      AC_MSG_NOTICE( [build-timestamp...  enabled] )
      AC_SUBST(ENABLE_BUILD_TIMESTAMP_FLAG, 1)
      AC_DEFINE( [BUILD_TIMESTAMP], [1], [If defined, include build date/time in executables.])
     ,
      AC_MSG_NOTICE( [build-timestamp...  disabled] )
      AC_SUBST(ENABLE_BUILD_TIMESTAMP_FLAG, 0)
     )

AC_ARG_ENABLE([envcmds],
              [ AS_HELP_STRING([--enable-envcmds=@<:@yes/no@:>@], [Include environment and usbenvironment@<:@default=yes@:>@] )],
              [enable_envcmds=${enableval}],
              [enable_envcmds=yes] )
AS_IF([test "x$enable_envcmds" = "xyes"],
      AC_MSG_NOTICE( [envcmds...          enabled (provisional) ]  )
      ,
      AC_MSG_NOTICE( [envcmds...          disabled] )
     )

AC_ARG_ENABLE([udev],
              [ AS_HELP_STRING([--enable-udev=@<:@yes/no@:>@], [Use UDEV@<:@default=yes@:>@] )],
              [enable_udev=${enableval}],
              [enable_udev=yes] )

AC_ARG_ENABLE([usb],
              [ AS_HELP_STRING( [--enable-usb=@<:@yes/no@:>@], [Support USB connected displays@<:@default=yes@:>@] )],
              [enable_usb=${enableval}],
              [enable_usb=yes] )
DDC_NOTICE_OPTION_STATE([$enable_usb],[usb...              enabled (provisional) ],[usb...              disabled])

AC_ARG_ENABLE([systemd],
              [ AS_HELP_STRING( [--enable-systemd=@<:@yes/no@:>@], [Use systemd@<:@default=yes@:>@] )],
              [enable_systemd=${enableval}],
              [enable_systemd=yes] )
DDC_NOTICE_OPTION_STATE([$enable_systemd],[systemd...           enabled (provisional) ],[systemd...           disabled])

AC_ARG_ENABLE([dbus],
              [ AS_HELP_STRING( [--enable-dbus=@<:@yes/no@:>@], [Use dbus@<:@default=yes@:>@] )],
              [enable_dbus=${enableval}],
              [enable_dbus=yes] )
DDC_NOTICE_OPTION_STATE([$enable_dbus],[dbus...              enabled (provisional) ],[dbus...              disabled])

AC_ARG_ENABLE([drm],
              [ AS_HELP_STRING( [--enable-drm=@<:@yes/no@:>@], [Use DRM@<:@default=yes@:>@] )],
              [enable_drm=${enableval}],
              [enable_drm=yes] )
DDC_NOTICE_OPTION_STATE([$enable_drm],[drm...              enabled (provisional) ],[drm...              disabled])

AC_ARG_ENABLE([watch_displays],
              [ AS_HELP_STRING( [--enable-watch-displays=@<:@yes/no@:>@], [Watch for display changes@<:@default=yes@:>@] )],
              [enable_watch_displays=${enableval}],
              [enable_watch_displays=yes] )
DDC_NOTICE_OPTION_STATE([$enable_watch_displays],[watch-displays...   enabled (provisional) ],[watch-displays...   disabled])

AC_ARG_ENABLE([x11],
              [ AS_HELP_STRING( [--enable-x11=@<:@yes/no@:>@], [Use X11@<:@default=yes@:>@] )],
              [enable_x11=${enableval}],
              [enable_x11=yes] )
# enable_x11=no
#  AS_IF([test "x$enable_x11" = "xyes"],
#        AC_MSG_NOTICE( [x11...              Deprecated option ignored]  ),
#       AC_MSG_NOTICE( [x11...              disabled] )
#       )

DDC_NOTICE_OPTION_STATE([$enable_x11],[x11...              enabled (provisional) ],[x11...              disabled])

AC_ARG_ENABLE([static-functions-visible],
              [ AS_HELP_STRING( [--enable-static-functions-visible=@<:@no/yes@:>@], [Remove static qualifier from functions@<:@default=no@:>@] )],
              [enable_static_functions_visible=${enableval}],
              [enable_static_functions_visible=no] )
AM_CONDITIONAL([STATIC_FUNCTIONS_VISIBLE_COND], [test "x$enable_static_functions_visible" = "xyes"] )
AS_IF( [test "x$enable_static_functions_visible" = "xyes"],
         AC_DEFINE( [STATIC_FUNCTIONS_VISIBLE], [1], [If defined, remove static qualifier from function declarations and definitions.])
         AC_MSG_NOTICE( [static_functions_visible... enabled] )
      ,
         AC_MSG_NOTICE( [static_functions_visible... disabled] )
     )

AC_ARG_ENABLE([asan],
              [ AS_HELP_STRING( [--enable-asan=@<:@no/yes@:>@], [Build for asan (address sanitizer)@<:@default=no@:>@] )],
              [enable_asan=${enableval}],
              [enable_asan=no] )
AM_CONDITIONAL([ASAN_COND], [test "x$enable_asan" = "xyes"] )
AS_IF( [test "x$enable_asan" = "xyes"],
         AC_DEFINE( [WITH_ASAN], [1], [If defined, building for Asan instrumentation.])
         AC_MSG_NOTICE( [asan...             enabled] )
      ,
         AC_MSG_NOTICE( [asan...             disabled] )
     )

AC_ARG_ENABLE([targetbsd],
              [ AS_HELP_STRING([--enable-targetbsd=@<:@no/yes@:>@], [Build for BSD@<:@default=no@:>@ (Developer-only)] )],
              [enable_targetbsd=${enableval}],
              [enable_targetbsd=no] )

AC_ARG_ENABLE([doxygen],
              [ AS_HELP_STRING( [--enable-doxygen=@<:@no/yes@:>@], [Build API documentation using Doxygen (if it is installed)@<:@default=no@:>@ (Developer-only)] )],
              [enable_doxygen=${enableval}],
              [enable_doxygen=no] )
AM_CONDITIONAL([ENABLE_DOXYGEN_COND], [test "x$enable_doxygen" = "xyes"] )
AS_IF([test "x$enable_doxygen" = "xyes"],
        AC_MSG_NOTICE( [doxygen...          enabled]  )
      ,
        AC_MSG_NOTICE( [doxygen...          disabled] )
     )

###
### Resolve choices for public options
###

AC_MSG_NOTICE( [Resolving options...] )

DDC_FORCE_DISABLE_IF([enable_targetbsd],[=],[enable_envcmds],[--enable-targetbsd forces --disable-envcmds])
DDC_FORCE_DISABLE_IF([enable_targetbsd],[=],[enable_udev],[--enable-targetbsd forces --disable-udev])
DDC_FORCE_DISABLE_IF([enable_targetbsd],[=],[enable_usb],[--enable-targetbsd forces --disable-usb])
DDC_FORCE_DISABLE_IF([enable_udev],[!=],[enable_usb],[--disable-udev forces --disable-usb])

# --enable-install-lib-only => --disable-envcmds

DDC_FORCE_DISABLE_IF([enable_install_lib_only],[=],[enable_envcmds],[--enable-install-lib-only forces --disable-envcmds])

###
### Report resolved options and set conditionals, substitutions, and defines
###

AM_CONDITIONAL([ENABLE_TARGETBSD_COND], [test "x$enable_targetbsd" = "xyes"] )
AS_IF([test "x$enable_targetbsd" = "xyes"],
      AC_MSG_NOTICE( [targetbsd...        enabled] )
      AC_DEFINE( [TARGET_BSD], [1], [If defined, building for BSD.])
      AC_SUBST(ENABLE_TARGETBSD_FLAG, 1)
     ,
      AC_MSG_NOTICE( [targetbsd...        disabled] )
      AC_SUBST(ENABLE_TARGETBSD_FLAG, 0)
      AC_DEFINE( [TARGET_LINUX], [1], [If defined, building for Linux.])
     )

AM_CONDITIONAL([ENABLE_ENVCMDS_COND], [test "x$enable_envcmds" = "xyes"] )
AS_IF([test "x$enable_envcmds" = "xyes"],
      AC_MSG_NOTICE( [envcmds...          enabled] )
      AC_DEFINE( [ENABLE_ENVCMDS], [1], [If defined, enable environment commands.])
      AC_SUBST(ENABLE_ENVCMDS_FLAG, 1)
     ,
      AC_MSG_NOTICE( [envcmds...          disabled] )
      AC_SUBST(ENABLE_ENVCMDS_FLAG, 0)
     )

AM_CONDITIONAL([ENABLE_UDEV_COND], [test "x$enable_udev" = "xyes"] )
AS_IF([test "x$enable_udev" = "xyes"],
      AC_MSG_NOTICE( [udev...             enabled] )
      AC_DEFINE( [ENABLE_UDEV], [1], [If defined, use UDEV.])
      AC_SUBST(ENABLE_UDEV_FLAG, 1)
     ,
      AC_MSG_NOTICE( [udev...             disabled] )
      AC_SUBST(ENABLE_UDEV_FLAG, 0)
     )

AM_CONDITIONAL([ENABLE_USB_COND], [test "x$enable_usb" = "xyes"] )
AS_IF([test "x$enable_usb" = "xyes"],
        AC_DEFINE( [ENABLE_USB], [1], [If defined, enable USB communication.])
        AC_SUBST(  ENABLE_USB_FLAG, [1] )
        AC_MSG_NOTICE( [usb...              enabled]  )
      ,
        AC_SUBST( ENABLE_USB_FLAG, [0] )
        AC_MSG_NOTICE( [usb...              disabled] )
     )

AS_IF([test "x$enable_x11" = "xyes"],
        AC_MSG_NOTICE( [x11...              enabled]  )
      ,
        AC_MSG_NOTICE( [x11...              disabled] )
     )

### Private options

AC_ARG_ENABLE([testcases],
              [ AS_HELP_STRING( [--enable-testcases=@<:@no/yes@:>@], [Include test cases @<:@default=no@:>@] (Developer-only) )],
              [include_testcases=${enableval}],
              [include_testcases=no] )
AM_CONDITIONAL([INCLUDE_TESTCASES_COND], [test "x$include_testcases" = "xyes"] )
AS_IF([test "x$include_testcases" = "xyes"],
      AC_DEFINE( [INCLUDE_TESTCASES], [1], [If defined, build with test cases.])
      AC_MSG_NOTICE( [testcases...        enabled]  )
      ,
      AC_MSG_NOTICE( [testcases...        disabled] )
     )

AC_ARG_ENABLE([callgraph],
              [ AS_HELP_STRING( [--enable-callgraph=@<:@no/yes@:>@], [Create .expand files for static call graph@<:@default=no@:>@] (Developer-only) )],
              [enable_callgraph=${enableval}],
              [enable_callgraph=no] )
AM_CONDITIONAL([ENABLE_CALLGRAPH_COND], [test "x$enable_callgraph" = "xyes"] )
AS_IF([test "x$enable_callgraph" = "xyes"],
      AC_MSG_NOTICE( [callgraph...        enabled]  ),
      AC_MSG_NOTICE( [callgraph...        disabled] )
     )

AC_ARG_ENABLE([failsim],
              [ AS_HELP_STRING( [--enable-failsim=@<:@no/yes@:>@], [Build with failure simulation@<:@default=no@:>@ (Developer-only)] )],
              [enable_failsim=${enableval}],
              [enable_failsim=no] )
AM_CONDITIONAL([ENABLE_FAILSIM_COND], [test "x$enable_failsim" = "xyes"] )
AS_IF( [test "x$enable_failsim" = "xyes"],
         AC_DEFINE( [ENABLE_FAILSIM], [1], [If defined, enable failsim.])
         AC_MSG_NOTICE( [failsim...          enabled] )
      ,
         AC_MSG_NOTICE( [failsim...          disabled] )
     )

AC_ARG_ENABLE([force-suse],
              [ AS_HELP_STRING( [--enable-force-suse=@<:@no/yes@:>@], [Force SUSE target directories@<:@default=no@:>@ (Developer-only)]  )],
              [enable_force_suse=${enableval}],
              [enable_force_suse=no] )
AM_CONDITIONAL([ENABLE_FORCE_SUSE_COND], [test "x$enable_force_suse" = "xyes"] )
AS_IF( [test "x$enable_force_suse" = "xyes"],
         AC_DEFINE( [ENABLE_FORCE_SUSE], [1], [If defined, force SUSE target directories.])
         AC_MSG_NOTICE( [force-suse...       enabled] )
      ,
         AC_MSG_NOTICE( [force-suse...       disabled] )
     )

###
### Checks for typedefs, structures, and compiler characteristics.
###

AC_CHECK_HEADER_STDBOOL
AC_C_INLINE
AC_C_BIGENDIAN
AC_TYPE_SIZE_T
AC_TYPE_SSIZE_T
AC_TYPE_UINT16_T
AC_TYPE_UINT32_T
AC_TYPE_UINT8_T

###
### Checks for standard library functions.
###

AC_FUNC_MALLOC
AC_FUNC_REALLOC
AC_FUNC_STRERROR_R
AC_CHECK_FUNCS([clock_gettime memset nl_langinfo stpcpy strchr strdup strerror strrchr strtol])

AC_SEARCH_LIBS([dlopen], [dl dld], [], [
  AC_MSG_ERROR([unable to find the dlopen() function])
])

###
### Checks for header files.
###

AC_CHECK_HEADERS([fcntl.h langinfo.h libintl.h limits.h stdint.h stdlib.h string.h sys/ioctl.h termios.h unistd.h wchar.h  dlfcn.h execinfo.h])

###
### Required library tests
###

PKG_CHECK_MODULES(GLIB,  glib-2.0 >= 2.40 gio-2.0 gobject-2.0)
required_packages="$required_packages glib-2.0 >= 2.40 gio-2.0 gobject-2.0"
PKG_CHECK_MODULES(JANSSON, jansson >= 2.0)
required_packages="$required_packages jansson >= 2.0"
PKG_CHECK_MODULES(ACL, libacl)
required_packages="$required_packages libacl"

AS_IF( [test "x$enable_udev" = "xyes" ],
  [   PKG_CHECK_MODULES(UDEV,   libudev,
       [ libudev_found=1],
       [ libudev_found=0
           AC_MSG_NOTICE( [The package providing libudev.h varies by Linux distribution and release.] )
           AC_MSG_NOTICE( [It may be a udev specific package, e.g. libudev-dev, libudev-devel] )
           AC_MSG_NOTICE( [or it may be part of systemd, e.g systemd-devel] )
           AC_MSG_ERROR( [libudev not found] )
       ] )
       ]
     ,
     )

###
### Optional library tests
###

### libusb

AS_IF([test "x$enable_usb" = "xyes"],
         [ PKG_CHECK_MODULES(LIBUSB, libusb-1.0 >= 1.0.15, [libusb_found=yes] ) ],
         [ AC_MSG_NOTICE( [usb disabled, not checking for libusb] ) ]
     )

AS_IF( [test 0$DBG -ne 0],
       [
          AC_MSG_NOTICE( [LIBUSB_CFLAGS:    $LIBUSB_CFLAGS] )
          AC_MSG_NOTICE( [LIBUSB_LIBS:      $LIBUSB_LIBS] )
       ])

### libsystemd

AS_IF([test "x$enable_systemd" = "xyes"],
         [ PKG_CHECK_MODULES(SYSTEMD, libsystemd,
             [libsystemd_found=yes],
             [libsystemd_found=no
              AC_MSG_WARN( [systemd not found.])
              enable_systemd=no
             ]
           )
         ],
         [ AC_MSG_NOTICE( [systemd disabled, not checking for libsystemd] ) ]
     )

AM_CONDITIONAL([USE_SYSTEMD_COND], [test "x$enable_systemd" = "xyes"] )
AS_IF([test "x$enable_systemd" = "xyes"],
        AC_DEFINE([USE_SYSTEMD], [1], [Use systemd])
        AC_MSG_NOTICE( [systemd...             enabled]  )
      ,
        AC_MSG_NOTICE( [systemd...             disabled] )
     )

AS_IF( [test 0$DBG -ne 0],
       [
          AC_MSG_NOTICE( [systemd_CFLAGS:    $systemd_CFLAGS] )
          AC_MSG_NOTICE( [systemd_LIBS:      $systemd_LIBS] )
       ])

### libdbus

AS_IF([test "x$enable_dbus" = "xyes"],
         [ PKG_CHECK_MODULES(GIO, [gio-2.0 gobject-2.0], [libgio_found=yes], [libgio_found=no])
           PKG_CHECK_MODULES(DBUS, [gio-2.0 gobject-2.0],
             [libdbus_found=yes],
             [libdbus_found=no
              AC_MSG_WARN( [gio-2.0 or gobject-2.0 not found.])
              enable_dbus=no
             ]
           )
           required_packages="$required_packages gio-2.0 gobject-2.0"
         ],
         [ AC_MSG_NOTICE( [dbus disabled, not checking for libdbus] ) ]
     )

AM_CONDITIONAL([USE_DBUS_COND], [test "x$enable_dbus" = "xyes"] )
AS_IF([test "x$enable_dbus" = "xyes"],
        AC_DEFINE([USE_DBUS], [1], [Use dbus])
        AC_MSG_NOTICE( [dbus...             enabled]  )
      ,
        AC_MSG_NOTICE( [dbus...             disabled] )
     )

AS_IF( [test 0$DBG -ne 0],
       [
          AC_MSG_NOTICE( [DBUS_CFLAGS:    $DBUS_CFLAGS] )
          AC_MSG_NOTICE( [DBUS_LIBS:      $DBUS_LIBS] )
       ])

### libdrm

AS_IF([test "x$enable_drm" = "xyes"],
         [ PKG_CHECK_MODULES(LIBDRM, libdrm >= 2.4.67,
             [libdrm_found=yes],
             [libdrm_found=no
              AC_MSG_WARN( [libdrm >= 2.4.67 not found. Forcing --disable-drm])
              enable_drm=no
             ]
           )
         ],
         [ AC_MSG_NOTICE( [drm disabled, not checking for libdrm] ) ]
     )

AM_CONDITIONAL([USE_LIBDRM_COND], [test "x$enable_drm" = "xyes"] )
AS_IF([test "x$enable_drm" = "xyes"],
        AC_DEFINE([USE_LIBDRM], [1], [Use libdrm])
        AC_MSG_NOTICE( [drm...             enabled]  )
      ,
        AC_MSG_NOTICE( [drm...             disabled] )
     )

AS_IF( [test 0$DBG -ne 0],
       [
          AC_MSG_NOTICE( [LIBDRM_CFLAGS:    $LIBDRM_CFLAGS] )
          AC_MSG_NOTICE( [LIBDRM_LIBS:      $LIBDRM_LIBS] )
       ])

 AS_IF( [test "x$enable_drm" = "xno" -a "x$enable_watch_displays" = "xyes" ],
         [
	         AC_MSG_WARN( [DRM disabled, forcing display watch disabled] )
		      enable_watch_displays=no
		   ])

AM_CONDITIONAL([WATCH_DISPLAYS_COND], [test "x$enable_watch_displays" = "xyes"] )
AS_IF([test "x$enable_watch_displays" = "xyes"],
       AC_DEFINE([WATCH_DISPLAYS], [1], [Watch for display changes])
       AC_MSG_NOTICE( [watch displays..   enabled]  )
     ,
       AC_MSG_NOTICE( [watch displays...  disabled] )
    )

### X11

AS_IF([test "x$enable_x11" = "xyes"],
         [ PKG_CHECK_MODULES(LIBX11, x11)
           PKG_CHECK_MODULES(XRANDR, xrandr)
		   PKG_CHECK_MODULES(XEXT, xext)
         ])

AM_CONDITIONAL([USE_X11_COND], [test "x$enable_x11" = "xyes"] )
AS_IF([test "x$enable_x11" = "xyes"],
        AC_DEFINE([USE_X11], [1], [Use X11])
        AC_MSG_NOTICE( [x11...             enabled]  )
      ,
        AC_MSG_NOTICE( [x11...             disabled] )
     )

AS_IF( [test 0$DBG -ne 0],
       [
          AC_MSG_NOTICE( [LIBX11_CFLAGS:    $LIBX11_CFLAGS] )
          AC_MSG_NOTICE( [LIBX11_LIBS:      $LIBX11_LIBS] )
       ])

### DOXYGEN

AS_IF([test "x$enable_doxygen" = "xyes"],
      [
        AC_MSG_NOTICE([Checking for Doxygen...])
        FLM_PROG_TRY_DOXYGEN

        AS_IF( [test -n $DOXYGEN],
          [
            AC_MSG_NOTICE([Calling dx_init_doxygen...])
            DX_PDF_FEATURE(ON)
            DX_HTML_FEATURE(ON)
            DX_INIT_DOXYGEN(ddcutil)
            AS_IF( [test 0$DBG -ne 0],
               [
                  AC_MSG_NOTICE([Set by dx_init_doxygen:])
                  AC_MSG_NOTICE([  DOXYGEN:             $DOXYGEN            ])
                  AC_MSG_NOTICE([  dx_DOT_FEATURE:      $DX_DOT_FEATURE     ])
                  AC_MSG_NOTICE([  dx_FEATURE_doc       $DX_FEATURE_doc     ])
                  AC_MSG_NOTICE([  dx_DOXYGEN_FEATURE:  $DX_DOXYGEN_FEATURE ])
                  AC_MSG_NOTICE([  dx_HTML_FEATURE:     $DX_HTML_FEATURE    ])
                  AC_MSG_NOTICE([  dx_FLAG_html:        $DX_FLAG_HTML       ])
                  AC_MSG_NOTICE([  dx_PDF_FEATURE:      $DX_PDF_FEATURE     ])
                  AC_MSG_NOTICE([  DX_PROJECT:          $DX_PROJECT         ])
                  AC_MSG_NOTICE([  DX_CONFIG:           $DX_CONFIG          ])
                  AC_MSG_NOTICE([  DX_DOCDIR:           $DX_DOCDIR          ])
               ])
            AC_CONFIG_FILES( [docs/doxygen/doxyfile] )
          ]
          ,
          [
             AC_MSG_NOTICE([doxygen not found])
             enable_doxygen=no
          ]
        )
      ]
      ,
      [
        AC_MSG_NOTICE([doxygen disabled, not checking for Doxygen])
      ]
    )

AM_CONDITIONAL( [USE_DOXYGEN], [test "x$enable_doxygen" = "xyes"])

AM_COND_IF([USE_DOXYGEN],
    AC_MSG_NOTICE([USE_DOXYGEN is set])
    ,
    AC_MSG_NOTICE([USE_DOXYGEN not set])
    )

### DOC-BASE

AC_CHECK_PROGS( [DOCBASE_INSTALL_DOCS], [install-docs])
AS_IF( [test -n "$DOCBASE_INSTALL_DOCS"],
          AC_MSG_NOTICE([doc-base execuable found])
          AC_CONFIG_FILES([docs/ddcutil-c-api]),
          AC_MSG_WARN([doc-base not installed - continuing without doc-base support])
     )
AM_CONDITIONAL( [HAVE_DOCBASE], [test -n "$DOCBASE_INSTALL_DOCS"])

### Library

AS_IF([test "x$enable_lib" = "xyes"],
     [ PKG_CHECK_MODULES(ZLIB,  zlib)  ],
     )

AS_IF( [test "x$enable_asan" = "xyes"], [
   required_packages="asan $required_packages"
   # has no effect on $CFLAGS
   CFLAGS="$CFLAGS -fsanitize=address"
   CFLAGS="$CFLAGS -fsanitize-address-use-after-scope -fno-omit-frame-pointer"
   ])

AC_SUBST(REQUIRED_PACKAGES,$required_packages)

### Opsys variability

AC_MSG_CHECKING( [target OS using /etc/os-release] )
AS_IF( [ grep suse /etc/os-release > /dev/null], [
   AC_MSG_RESULT( [target is SUSE])
   docdir=\${datarootdir}/doc/packages/\${PACKAGE_TARNAME}
   AC_MSG_NOTICE( [..Forcing docdir to ${docdir}] )
   ], [
   AC_MSG_RESULT( [target is not SUSE ] )
   ] )

AC_MSG_NOTICE([Meson build system available via 'meson setup build'])

AC_CHECK_PROG(MESON, meson, meson, no)

AM_CONDITIONAL([HAVE_MESON], [test "$MESON" != "no"])

###
### Generate output
###

AC_OUTPUT

AC_MSG_RESULT([
	ddcutil $VERSION
	version suffix:   ddcutil_version_suffix
	=============

	libtool version  	${LT_CURRENT}:${LT_REVISION}:${LT_AGE}

	prefix:                 ${prefix}
	exec_prefix:            ${exec_prefix}
	libexecdir:             ${libexecdir}
	bindir:                 ${bindir}
	libdir:                 ${libdir}
	datarootdir:            ${datarootdir}
	datadir:                ${datadir}
	docdir:                 ${docdir}
	mandir:               	${mandir}
	includedir:             ${includedir}
	pkgconfigdir:           ${pkgconfigdir}
	required_packages:      ${required_packages}

	enable_lib:             ${enable_lib}
	enable_install_lib_only ${enable_install_lib_only}
	enable_build_timestamp  ${enable_build_timestamp}
	enable_envcmds          ${enable_envcmds}
	enable_udev             ${enable_udev}
	enable_usb:             ${enable_usb}
	enable_drm:             ${enable_drm}
	enable_dbus:            ${enable_dbus}
	enable_systemd:         ${enable_systemd}
	enable_watch_displays:  ${enable_watch_displays}
	enable_x11:             ${enable_x11}
	enable_asan:            ${enable_asan}
	enable_static_functions_visible:  ${enable_static_functions_visible}

	Developer-only options:
	enable_targetbsd:       ${enable_targetbsd}
	enable_doxygen:         ${enable_doxygen}
	enable_failsim:         ${enable_failsim}
	include_testcases:      ${include_testcases}

	compiler:               ${CC}
	CFLAGS:                 ${CFLAGS}
	CPPFLAGS:               ${CPPFLAGS}
	LDFLAGS:                ${LDFLAGS}
])
