# Top level Makefile.am

# Copyright (C) 2014-2026 Sanford Rockowitz <rockowitz@minsoft.com>
# SPDX-License-Identifier: GPL-2.0-or-later

# To automatically update libtool script if it becomes out of date
LIBTOOL_DEPS = @LIBTOOL_DEPS@

# From autoconf manual: 
#   ... if you use aclocal from Automake to generate aclocal.m4, you must also 
#   set ACLOCAL_AMFLAGS = -I dir in your top-level Makefile.am. 
#   Due to a limitation in the Autoconf implementation of autoreconf, these 
#   include directives currently must be set on a single line in Makefile.am, 
#   without any backslash-newlines
# Introspection does this. 
ACLOCAL_AMFLAGS = -I m4 ${ACLOCAL_FLAGS}

DIST_SUBDIRS = src man data docs 
EXTRA_DIST = README.md NEWS.md CHANGELOG.md
EXTRA_DIST += m4/ax_prog_doxygen.m4 

if USE_DOXYGEN
DOXYDIR = docs
endif

SUBDIRS = src man data $(DOXYDIR)

#if ENABLE_GOBJECT_COND
DISTCHECK_CONFIGURE_FLAGS = --enable-introspection
#endif
EXTRA_DIST += m4/introspection.m4 

if ENABLE_SHARED_LIB_COND
libddcdocdir = $(datarootdir)/doc/libddcutil
endif

# Optimized file cleanup and permission enforcement during packaging
dist-hook:
	@echo "(Makefile) Executing optimized dist-hook..."
	chmod a-x $(distdir)/AUTHORS $(distdir)/COPYING $(distdir)/README.md
	find $(distdir) \( \
		-name "*~" -o \
		-name "*.ctl" -o \
		-name "*.lst" -o \
		-name "*.la" -o \
		-name "*.old" -o \
		-name "*.new" -o \
		-name "*.tmp" -o \
		-name ".gitignore" \
	\) -exec rm -v {} +
	find $(distdir) \( -name "*old" -o -name "*new" -o -name "*dbus" \) -type d -prune -exec rm -rfv {} +
	rm -rfv $(distdir)/.github

# Isolated static analysis target (Run ./configure before executing this rule)
clang:
	$(MAKE) clean
	rm -rf clang clang-report
	scan-build --use-analyzer=/usr/bin/clang -o clang-report $(MAKE)

# Comprehensive display of build system flags and environment configurations
show:
	@echo "---> Show variables"
	@echo ""
	@echo "Set by PKG_CHECK_MODULES:"
	@echo "  GLIB_CFLAGS       = $(GLIB_CFLAGS)"
	@echo "  GLIB_LIBS         = $(GLIB_LIBS)"
	@echo "  GIO_CFLAGS        = $(GIO_CFLAGS)"
	@echo "  GIO_LIBS          = $(GIO_LIBS)"
	@echo "  JANSSON_LIBS      = $(JANSSON_LIBS)"
	@echo "  JANSSON_CFLAGS    = $(JANSSON_CFLAGS)"
	@echo "  ACL_CFLAGS        = $(ACL_CFLAGS)"
	@echo "  ACL_LIBS          = $(ACL_LIBS)"
	@echo "  DBUS_CFLAGS       = $(DBUS_CFLAGS)" 
	@echo "  DBUS_LIBS         = $(DBUS_LIBS)" 
	@echo "  UDEV_CFLAGS       = $(UDEV_CFLAGS)"
	@echo "  UDEV_LIBS         = $(UDEV_LIBS)"
	@echo "  SYSTEMD_CFLAGS    = $(SYSTEMD_CFLAGS)"
	@echo "  SYSTEMD_LIBS      = $(SYSTEMD_LIBS)" 
	@echo "  LIBUSB_CFLAGS     = $(LIBUSB_CFLAGS)"
	@echo "  LIBUSB_LIBS       = $(LIBUSB_LIBS)"
	@echo ""
	@echo "Additional:"
	@echo "  prefix            = $(prefix)"
	@echo "  exec_prefix       = $(exec_prefix)"
	@echo "  libdir            = $(libdir)"
	@echo "  libexecdir        = $(libexecdir)"
	@echo "  top_srcdir        = $(top_srcdir)"
	@echo "  srcdir            = $(srcdir)"
	@echo "  pkgconfigdir:     = $(pkgconfigdir)"
	@echo ""
	@echo "  CFLAGS            = $(CFLAGS)"
	@echo "  CPPFLAGS          = $(CPPFLAGS)"
	@echo "  LDFLAGS           = $(LDFLAGS)"

.PHONY: clang show

# Rename to "all-local" for development purposes
all-local-disabled:
	@echo ""
	@echo "(Makefile:all-local) Variable values:"
	@echo "   CLEANFILES:       $(CLEANFILES)"
	@echo "   CFLAGS:           $(CFLAGS)"
	@echo "   AM_CFLAGS:        $(AM_CFLAGS)"
	@echo "   CPPFLAGS:         $(CPPFLAGS)"
	@echo "   AM_CPPFLAGS:      $(AM_CPPFLAGS)"
	@echo "   AUTOMAKE_OPTIONS: $(AUTOMAKE_OPTIONS)"
	@echo "   MAKELEVEL:        $(MAKELEVEL)"
	@echo "   MAKEFLAGS:        $(MAKEFLAGS)"
	@echo "   V:                $(V)"
	@echo "   AM_CFLAGS_STD:    $(AM_CFLAGS_STD)"
	@echo ""
