# src/dw/Makefile.am

AM_CPPFLAGS =         \
  $(LIBDRM_CFLAGS)    \
  $(GLIB_CFLAGS)      \
  $(GIO_CFLAGS)       \
  $(JANSSON_CFLAGS)   \
  -I$(top_srcdir)/src \
  -I$(top_srcdir)/src/public

AM_CFLAGS = $(AM_CFLAGS_STD)


CLEANFILES = \
*expand

# Intermediate Library
noinst_LTLIBRARIES = libdw.la

libdw_la_SOURCES =         \
dw_status_events.c

if ENABLE_UDEV_COND
libdw_la_SOURCES += \
  dw_common.c \
  dw_main.c \
  dw_poll.c \
  dw_watch_poll.c \
  dw_watch_udev.c \
  dw_dref.c \
  dw_udev2.c \
  dw_worker.c \
  dw_services.c
endif

if ENABLE_UDEV_COND
if USE_X11_COND
libdw_la_SOURCES += \
  dw_xevent.c \
  dw_watch_x11.c
endif
endif

# Rename to "all=local" for development 
all-local-disabled:
	@echo ""
	@echo "(src/Makefile:all-local) Variable values:"
	@echo "   CLEANFILES:       $(CLEANFILES)"
	@echo "   CFLAGS:           $(CFLAGS)"
	@echo "   AM_CFLAGS:        $(AM_CFLAGS)"
	@echo "   CPPFLAGS:         $(CPPFLAGS)"
	@echo "   AM_CPPFLAGS:      $(AM_CPPFLAGS)"
	@echo "   ddcutil_FLAGS:    $(ddcutil_CFLAGS)"
	@echo "   AUTOMAKE_OPTIONS: $(AUTOMAKE_OPTIONS)"
	@echo "   MAKELEVEL:        $(MAKELEVEL)"
	@echo "   MAKEFLAGS:        $(MAKEFLAGS)"
	@echo "   V:                $(V)"
	@echo "   AM_CFLAGS_STD:    $(AM_CFLAGS_STD)"
	@echo ""
