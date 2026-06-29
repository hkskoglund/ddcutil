EXTRA_DIST = ddcutil-c-api
SUBDIRS =

if USE_DOXYGEN
SUBDIRS += doxygen

if HAVE_DOCBASE
docbasedir = $(datadir)/doc-base
docbase_DATA = ddcutil-c-api

install-data-hook:
	install-docs --install-changed

uninstall-hook:
	install-docs --remove ddcutil-c-api
endif

endif