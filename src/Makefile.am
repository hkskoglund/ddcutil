# src/Makefile.am

EXTRA_DIST = bsd public

MOSTLYCLEANFILES = 
CLEANFILES = 
DISTCLEANFILES = public/ddcutil_macros.h
BUILT_SOURCES = 

bin_PROGRAMS = ddcutil
ddcutil_SOURCES = 

if ENABLE_SHARED_LIB_COND
lib_LTLIBRARIES = libddcutil.la
libddcutil_la_SOURCES = 
endif

noinst_LTLIBRARIES = libcommon.la
libcommon_la_SOURCES = 

noinst_LTLIBRARIES += libapp.la
libapp_la_SOURCES = 

# Non-recursive modules
include base/module.am
include util/module.am
include usb_util/module.am
include vcp/module.am
include i2c/module.am
include usb/module.am
include dynvcp/module.am
include ddc/module.am
include sysfs/module.am
include app_sysenv/module.am
include app_ddcutil/module.am
include cmdline/module.am
if INCLUDE_TESTCASES_COND
include test/module.am
endif
if ENABLE_SHARED_LIB_COND
include libmain/module.am
include sample_clients/module.am
endif
if WATCH_DISPLAYS_COND
include dw/module.am
endif

if ENABLE_SHARED_LIB_COND
include_HEADERS = \
public/ddcutil_macros.h \
public/ddcutil_status_codes.h \
public/ddcutil_types.h \
public/ddcutil_c_api.h
endif

AM_CPPFLAGS = \
$(GLIB_CFLAGS) \
$(GIO_CFLAGS) \
$(JANSSON_CFLAGS) \
$(LIBDRM_CFLAGS) \
$(XRANDR_CFLAGS) \
$(LIBUSB_CFLAGS) \
-I$(srcdir) \
-I$(srcdir)/public \
-I$(srcdir)/base \
-I$(builddir)/base \
-I$(srcdir)/util \
-I$(srcdir)/usb_util \
-I$(srcdir)/vcp \
-I$(srcdir)/i2c \
-I$(srcdir)/usb \
-I$(srcdir)/dynvcp \
-I$(srcdir)/ddc \
-I$(srcdir)/sysfs \
-I$(srcdir)/cmdline \
-I$(srcdir)/dw \
-I$(srcdir)/app_sysenv \
-I$(srcdir)/app_ddcutil \
-I$(srcdir)/test \
-I$(srcdir)/libmain

AM_CFLAGS = -Wall -Wextra -Wshadow -Wmissing-prototypes 
AM_CFLAGS += -Wold-style-definition -Wswitch-default -Wswitch-enum -Wundef
AM_CFLAGS += -Wcast-align -Wmissing-field-initializers
AM_CFLAGS += -std=c11 -Werror=unused-result -Wformat-security
AM_CFLAGS += -fno-common
AM_CFLAGS += -Wimplicit-function-declaration
AM_CFLAGS += -Wno-compound-token-split-by-macro
AM_CFLAGS += -Wimplicit-fallthrough
AM_CFLAGS += -D_GLIBCXX_ASSERTIONS
AM_CFLAGS += -Werror=implicit -Werror=incompatible-pointer-types
AM_CFLAGS += -Werror=int-conversion
if WARNINGS_ARE_ERRORS_COND
AM_CFLAGS += -Werror
endif
if ENABLE_CALLGRAPH_COND
AM_CFLAGS += -fdump-rtl-expand
endif
if ASAN_COND
  AM_CFLAGS += -fsanitize=address -fsanitize-address-use-after-scope -fno-omit-frame-pointer -g
  ASAN_OPTIONS = strict_string_checks=1:detect_stack_use_after_return=1:check_initialization_order=1:strict_init_order=1:verbosity=1
endif
AM_CFLAGS += -fPIC
AM_CFLAGS += -D_GNU_SOURCE
AM_CFLAGS_STD = $(AM_CFLAGS)
export AM_CFLAGS_STD

libcommon_la_LIBADD = \
  ${ACL_LIBS} \
  $(JANSSON_LIBS) \
  $(GLIB_LIBS) \
  $(UDEV_LIBS) \
  $(LIBUSB_LIBS)
if USE_X11_COND
  libcommon_la_LIBADD += $(LIBX11_LIBS) $(XEXT_LIBS) $(XRANDR_LIBS)
endif
if USE_DBUS_COND
  libcommon_la_LIBADD += $(DBUS_LIBS)
endif
if USE_SYSTEMD_COND
  libcommon_la_LIBADD += $(SYSTEMD_LIBS)
endif
if USE_LIBDRM_COND
  libcommon_la_LIBADD += $(LIBDRM_LIBS)
endif

libapp_la_LIBADD = 

ddcutil_LDADD = libapp.la libcommon.la
ddcutil_LDFLAGS = -pie -export-dynamic
if ASAN_COND
   ddcutil_LDFLAGS += -fsanitize=address -fsanitize-address-use-after-scope -fno-omit-frame-pointer
   ddcutil_LDADD += -lasan
endif

if ENABLE_SHARED_LIB_COND
libddcutil_la_LIBADD = $(ZLIB_LIBS) libcommon.la
libddcutil_la_LDFLAGS = -export-symbols-regex '(^DDCA_|^ddc[ags]_[^_])' -version-info '@LT_CURRENT@:@LT_REVISION@:@LT_AGE@' -pie --disable-static
if ASAN_COND
   libddcutil_la_LDFLAGS += -fsanitize=address -fsanitize-address-use-after-scope -fno-omit-frame-pointer
   libddcutil_la_LIBADD += -lasan
endif
endif

dist-hook:
	@echo "(src/Makefile) Executing hook dist-hook. top_distdir=$(top_distdir) distdir=$(distdir).."
	find .  -type f | grep  \.h$ | xargs -i cp --parents "{}" $(distdir)
	find $(distdir) -name ".deps" -type d -prune -exec rm -rfv {} \;  
	find $(distdir) -name ".libs" -type d -prune -exec rm -rfv {} \;  
	find $(distdir) -name "*.lo"  -exec rm -v {} \;  
	find $(distdir) -name "*.o"   -exec rm -v {} \;  
	rm -rfv $(distdir)/swig/pyenv
	rm -rfv $(distdir)/swig/__pycache__
	rm -fv ${distdir}/public/ddcutil_macros.h
	find ${distdir} -name adl_archived -type d -prune -exec rm -rfv {} \;
	find ${distdir}  -name "*old"  -type d -prune -exec rm -rfv {} \;
	find ${distdir}  -name "*new"  -type d -prune -exec rm -rfv {} \;
	find ${distdir}  -name "*dbus"  -type d -prune -exec rm -rfv {} \;
	
all-local:
	@echo "(src/Makefile) all-local"

# debug-install-hook:
#  	ls -ld $(DESTDIR)$(libdir)
# 	ls -l $(DESTDIR)$(libdir)/*la
# 	@echo "  pythondir       = $(pythondir)"
# 	@echo "  pyexecdir       = $(pyexecdir)"
# 	@echo  $(DESTDIR)$(libdir)


install-exec-local:
	@echo "(src/Makefile) Executing install-exec-local ..." 
	@echo "(src/Makefile) install-exec-local done" 


install-exec-hook:
	@echo "(src/Makefile) Executing install-exec-hook ..." 
	rm -f $(DESTDIR)$(libdir)/libddcutil.la  

#	rm -f $(DESTDIR)$(libdir)/libddcutil.a  

#	@if [ -f $(DESTDIR)$(libdir)/libddcutil.la ] ; then \
#	  echo "(src/Makefile) install-exec-hook: Stripping dependency_libs from libddcutil.la" ; \
#	  sed -i "/dependency_libs/ s/'.*'/''/" $(DESTDIR)$(libdir)/libddcutil.la ; \
#	fi
if INSTALL_LIB_ONLY_COND
	rm -f $(DESTDIR)${bindir}/ddcutil
	rm -f ${DESTDIR}${libdir}/libddcutil.so
endif

# objdump -p $(DESTDIR)$(libdir)/libddcutil.so | sed -n -e's/^[[:space:]]*SONAME[[:space:]]*//p' |  sed -r -e's/([0-9])\.so\./\1-/; s/\.so(\.|$)//; y/_/-/; s/(.*)/\L&/'

	@echo "(src/Makefile) Completed install-exec-hook" 

install-data-local:
	@echo "(src/Makefile) Executing install-data-local ..." 
	@echo "(src/Makefile) install-data-local done" 


install-data-hook:
	@echo "(src/Makefile) Executing install-data-hook ..." 
if INSTALL_LIB_ONLY_COND
	rm -f ${DESTDIR}${includedir}/ddcutil_macros.h
	rm -f ${DESTDIR}${includedir}/ddcutil_status_codes.h
	rm -f ${DESTDIR}${includedir}/ddcutil_types.h
	rm -f ${DESTDIR}${includedir}/ddcutil_c_api.h
endif
	@echo "(src/Makefile) install-data-hook done" 


uninstall-local:
	@echo "(src/Makefile:uninstall-local) Executing..."
	rm -f $(DESTDIR)$(libdir)/libddcutil*  
	
	
# Rename from all-local-disabled to  "all-local" for development 
