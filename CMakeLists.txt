cmake_minimum_required(VERSION 3.16)
project(ddcutil VERSION 2.2.7 LANGUAGES C)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)
include(CheckIncludeFile)
include(CheckFunctionExists)
include(CheckCSourceCompiles)
include(FindPkgConfig)

option(BUILD_SHARED_LIB "Build shared library and API components" ON)
option(INSTALL_LIB_ONLY "Only install the shared library, skipping the CLI binary" OFF)
option(ENABLE_ENVCMDS "Enable environment query commands" ON)
option(ENABLE_FAILSIM "Enable failure simulation subsystem" OFF)
option(ENABLE_FORCE_SUSE "Force SUSE docdir installation paths" OFF)
option(TARGET_BSD "Target FreeBSD/OpenBSD instead of Linux" OFF)
option(STATIC_FUNCTIONS_VISIBLE "Make static functions globally visible for debugging" OFF)
option(ENABLE_ASAN "Enable AddressSanitizer memory checking" OFF)
option(BUILD_TIMESTAMP "Include build timestamp generation" ON)
option(DOCBASE "Install Debian doc-base files" OFF)
option(DOXYGEN "Generate API documentation with Doxygen" OFF)

if(DOXYGEN)
  find_package(Doxygen QUIET)
  if(NOT DOXYGEN_FOUND)
    message(FATAL_ERROR "DOXYGEN=ON requires Doxygen to be installed")
  endif()

  set(DX_DOCDIR "${CMAKE_BINARY_DIR}/docs/doxygen")
  set(top_srcdir "${CMAKE_SOURCE_DIR}")
  file(MAKE_DIRECTORY "${DX_DOCDIR}")
  configure_file("${CMAKE_SOURCE_DIR}/docs/doxygen/doxyfile.in"
                 "${DX_DOCDIR}/doxyfile" @ONLY)

  add_custom_target(doxygen-doc
    COMMAND ${DOXYGEN_EXECUTABLE} "${DX_DOCDIR}/doxyfile"
    WORKING_DIRECTORY "${DX_DOCDIR}"
    COMMENT "Generate Doxygen documentation"
    VERBATIM)
endif()

set(ENABLE_USB "auto" CACHE STRING "Enable USB support via libusb (auto/on/off)")
set_property(CACHE ENABLE_USB PROPERTY STRINGS auto on off)
set(ENABLE_UDEV "auto" CACHE STRING "Enable Udev support via libudev (auto/on/off)")
set_property(CACHE ENABLE_UDEV PROPERTY STRINGS auto on off)
set(ENABLE_DBUS "auto" CACHE STRING "Enable DBus support via GIO/GObject (auto/on/off)")
set_property(CACHE ENABLE_DBUS PROPERTY STRINGS auto on off)
set(ENABLE_LIBDRM "auto" CACHE STRING "Enable DRM support via libdrm (auto/on/off)")
set_property(CACHE ENABLE_LIBDRM PROPERTY STRINGS auto on off)
set(ENABLE_X11 "auto" CACHE STRING "Enable X11 support via Xrandr/Xext (auto/on/off)")
set_property(CACHE ENABLE_X11 PROPERTY STRINGS auto on off)
set(ENABLE_SYSTEMD "auto" CACHE STRING "Enable systemd support via libsystemd (auto/on/off)")
set_property(CACHE ENABLE_SYSTEMD PROPERTY STRINGS auto on off)
set(WATCH_DISPLAYS ON CACHE BOOL "Enable display watching capabilities")
set(INCLUDE_TESTCASES OFF CACHE BOOL "Include internal testcases")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_definitions(_GNU_SOURCE)

# Verify C11 compiler support
include(CheckCCompilerFlag)
include(CheckCSourceCompiles)
check_c_compiler_flag("-std=c11" C11_SUPPORTED)
if(NOT C11_SUPPORTED)
  message(FATAL_ERROR "C11 compiler support is required")
endif()

# Verify __attribute__ support (used throughout codebase for section markers and packed structs)
# This is a GNU extension supported by GCC, Clang, and most modern C compilers
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
  set(HAVE_ATTRIBUTE TRUE)
else()
  # For unknown compilers, attempt a compile test
  check_c_source_compiles(
    "int x __attribute__((unused)); int main(void) { return 0; }"
    HAVE_ATTRIBUTE
  )
  if(NOT HAVE_ATTRIBUTE)
    message(FATAL_ERROR "Compiler must support __attribute__ extensions (required for packed structs)")
  endif()
endif()

# Centralized option validation and conflict resolution
function(validate_and_resolve_options)
  # ENABLE_ENVCMDS conflicts with TARGET_BSD (BSD lacks required syscalls)
  if(TARGET_BSD AND ENABLE_ENVCMDS)
    message(STATUS "ENABLE_ENVCMDS disabled: incompatible with TARGET_BSD")
    set(ENABLE_ENVCMDS OFF PARENT_SCOPE)
  endif()
  
  # ENABLE_ENVCMDS requires CLI executable, incompatible with INSTALL_LIB_ONLY
  if(INSTALL_LIB_ONLY AND ENABLE_ENVCMDS)
    message(STATUS "ENABLE_ENVCMDS disabled: incompatible with INSTALL_LIB_ONLY")
    set(ENABLE_ENVCMDS OFF PARENT_SCOPE)
  endif()
  
  # WATCH_DISPLAYS requires DRM support
  if(NOT USE_LIBDRM AND WATCH_DISPLAYS)
    message(STATUS "WATCH_DISPLAYS disabled: requires ENABLE_LIBDRM")
    set(WATCH_DISPLAYS OFF PARENT_SCOPE)
  endif()
  
  # USB support requires UDEV on Linux
  if(USE_USB AND NOT USE_UDEV AND NOT TARGET_BSD)
    message(STATUS "USB support disabled: requires UDEV on Linux")
    set(USE_USB OFF PARENT_SCOPE)
  endif()
endfunction()

pkg_check_modules(GLIB REQUIRED glib-2.0>=2.40)
pkg_check_modules(JANSSON REQUIRED jansson>=2.0)
pkg_check_modules(ACL REQUIRED libacl)

if(BUILD_SHARED_LIB)
  pkg_check_modules(ZLIB REQUIRED zlib)
endif()

find_library(DL_LIBRARY dl)

function(pkg_check_optional option_name pkg_var modules)
  if(NOT ${option_name} STREQUAL "off")
    pkg_check_modules(${pkg_var} QUIET ${modules})
  else()
    set(${pkg_var}_FOUND FALSE CACHE INTERNAL "")
  endif()
endfunction()

pkg_check_optional(ENABLE_USB LIBUSB libusb-1.0>=1.0.15)
pkg_check_optional(ENABLE_UDEV UDEV libudev)
pkg_check_optional(ENABLE_DBUS GIO gio-2.0)
pkg_check_optional(ENABLE_DBUS GOBJECT gobject-2.0)
pkg_check_optional(ENABLE_LIBDRM LIBDRM libdrm>=2.4.67)
pkg_check_optional(ENABLE_X11 X11 x11)
pkg_check_optional(ENABLE_X11 XEXT xext)
pkg_check_optional(ENABLE_X11 XRANDR xrandr)
pkg_check_optional(ENABLE_SYSTEMD SYSTEMD libsystemd)

function(resolve_optional_feature option_name detected_var)
  set(${detected_var} OFF PARENT_SCOPE)
  set(pkg_found_vars ${ARGN})
  
  # If explicitly disabled, skip resolution
  if(${option_name} STREQUAL "off")
    return()
  endif()
  
  # Check if all required packages are found
  set(found TRUE)
  foreach(pkg_var IN LISTS pkg_found_vars)
    if(NOT ${pkg_var})
      set(found FALSE)
      break()
    endif()
  endforeach()
  
  # Set result based on mode and availability
  if(found)
    set(${detected_var} ON PARENT_SCOPE)
  elseif(${option_name} STREQUAL "on")
    # Only warn if explicitly requested but not found
    message(WARNING "${option_name} requested but dependency not found")
  endif()
endfunction()

resolve_optional_feature(ENABLE_USB USE_USB LIBUSB_FOUND)
resolve_optional_feature(ENABLE_UDEV USE_UDEV UDEV_FOUND)
resolve_optional_feature(ENABLE_DBUS USE_DBUS GIO_FOUND GOBJECT_FOUND)
resolve_optional_feature(ENABLE_LIBDRM USE_LIBDRM LIBDRM_FOUND)
resolve_optional_feature(ENABLE_X11 USE_X11 X11_FOUND XEXT_FOUND XRANDR_FOUND)
resolve_optional_feature(ENABLE_SYSTEMD USE_SYSTEMD SYSTEMD_FOUND)

# Now that all features are detected and resolved, validate option compatibility
validate_and_resolve_options()

# Resolved feature flags are now validated above

check_include_file(execinfo.h HAVE_EXECINFO_H)

set(PACKAGE "${PROJECT_NAME}")
set(PACKAGE_BUGREPORT "rockowitz@minsoft.com")
set(PACKAGE_NAME "${PROJECT_NAME}")
set(PACKAGE_STRING "${PROJECT_NAME} ${PROJECT_VERSION}")
set(PACKAGE_TARNAME "${PROJECT_NAME}")
set(PACKAGE_VERSION "${PROJECT_VERSION}")
set(VERSION_VMAJOR ${PROJECT_VERSION_MAJOR})
set(VERSION_VMINOR ${PROJECT_VERSION_MINOR})
set(VERSION_VMICRO ${PROJECT_VERSION_PATCH})
set(VERSION_VSUFFIX "DEV")

# Mirror resolved feature flags into explicit CMake booleans for config.h generation.
set(ENABLE_UDEV ${USE_UDEV})
set(ENABLE_USB ${USE_USB})
set(ENABLE_DBUS ${USE_DBUS})
set(ENABLE_LIBDRM ${USE_LIBDRM})
set(ENABLE_X11 ${USE_X11})
set(ENABLE_SYSTEMD ${USE_SYSTEMD})
set(TARGET_LINUX ${TARGET_BSD})
if(NOT TARGET_BSD)
  set(TARGET_LINUX ON)
endif()


string(TIMESTAMP BUILD_TIME "%s")
configure_file(${CMAKE_SOURCE_DIR}/cmake/build_details.h.in ${CMAKE_BINARY_DIR}/build_details.h @ONLY)
configure_file(${CMAKE_SOURCE_DIR}/cmake/config.h.in ${CMAKE_BINARY_DIR}/config.h)
configure_file(${CMAKE_SOURCE_DIR}/src/public/ddcutil_macros.h.in ${CMAKE_BINARY_DIR}/src/public/ddcutil_macros.h @ONLY)

set(PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
set(PC_EXEC_PREFIX "\${prefix}")
set(PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
set(PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
set(PC_PACKAGE "${PROJECT_NAME}")
set(PC_VERSION "${PROJECT_VERSION}")
configure_file(${CMAKE_SOURCE_DIR}/data/ddcutil.pc.in ${CMAKE_BINARY_DIR}/ddcutil.pc @ONLY)

add_subdirectory(src)
add_subdirectory(data)
add_subdirectory(man)

# Print configuration summary
message(STATUS "
ddcutil ${PROJECT_VERSION}
=============

	prefix:                 ${CMAKE_INSTALL_PREFIX}
	libdir:                 ${CMAKE_INSTALL_LIBDIR}
	includedir:             ${CMAKE_INSTALL_INCLUDEDIR}
	bindir:                 ${CMAKE_INSTALL_BINDIR}
	datarootdir:            ${CMAKE_INSTALL_DATAROOTDIR}
	datadir:                ${CMAKE_INSTALL_DATADIR}
	mandir:                 ${CMAKE_INSTALL_MANDIR}

	Build options:
	build_lib:              ${BUILD_SHARED_LIB}
	install_lib_only:       ${INSTALL_LIB_ONLY}
	build_timestamp:        ${BUILD_TIMESTAMP}
	enable_envcmds:         ${ENABLE_ENVCMDS}

	Optional features:
	enable_udev:            ${USE_UDEV}
	enable_usb:             ${USE_USB}
	enable_drm:             ${USE_LIBDRM}
	enable_dbus:            ${USE_DBUS}
	enable_systemd:         ${USE_SYSTEMD}
	enable_watch_displays:  ${WATCH_DISPLAYS}
	enable_x11:             ${USE_X11}

	Developer-only options:
	enable_targetbsd:       ${TARGET_BSD}
	enable_doxygen:         ${DOXYGEN}
	enable_failsim:         ${ENABLE_FAILSIM}
	enable_asan:            ${ENABLE_ASAN}
	static_functions_visible: ${STATIC_FUNCTIONS_VISIBLE}
	include_testcases:      ${INCLUDE_TESTCASES}

	compiler:               ${CMAKE_C_COMPILER}
	C_FLAGS:                ${CMAKE_C_FLAGS}
	C_FLAGS_RELEASE:        ${CMAKE_C_FLAGS_RELEASE}
")
