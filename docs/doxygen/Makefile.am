docpkg = $(PACKAGE_TARNAME)-doxy-$(PACKAGE_VERSION).tar.gz

doc_DATA = $(docpkg)

$(docpkg): doxygen.stamp
	tar chof - $(DX_DOCDIR)/html | gzip -9 -c >$@

doxygen.stamp: doxyfile
	$(DX_DOXYGEN) $(DOXYFLAGS) $<
	echo Timestamp > $@
				
install-data-hook:
	cd $(DESTDIR)$(docdir) && tar xf $(docpkg)

uninstall-hook:
	cd $(DESTDIR)$(docdir) && rm -rf html

CLEANFILES = doxywarn.txt doxygen.stamp $(docpkg)

@DX_RULES@

MOSTLYCLEANFILES = $(DX_CLEANFILES)

clean-local:
	rm -rf $(DX_DOCDIR) html latex
							

