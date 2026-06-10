doxygen = find_program('doxygen', required: get_option('doxygen'))

# File name for the documentation tarball, equivalent to $(PACKAGE_TARNAME)-doxy-$(PACKAGE_VERSION).tar.gz
docpkg_name = '@0@-doxy-@1@.tar.gz'.format(meson.project_name(), meson.project_version())

# Target to run doxygen and produce the stamp file.
# This replicates the "doxygen.stamp: doxyfile" rule from Makefile.am.
doxygen_stamp = custom_target('doxygen.stamp',
  input: 'doxyfile',
  output: 'doxygen.stamp',
  command: [
    'sh', '-c',
    '@0@ @INPUT@ && echo Timestamp > @OUTPUT@'.format(doxygen.full_path())
  ],
  build_by_default: true
)

# Target to create the compressed tarball of the generated HTML.
# This replicates the "$(docpkg): doxygen.stamp" rule and the tar command.
doxygen_tarball = custom_target('doxygen-tarball',
  input: doxygen_stamp,
  output: docpkg_name,
  command: [
    'sh', '-c',
    'tar chof - html | gzip -9 -c > @OUTPUT@'
  ],
  install: true,
  install_dir: get_option('datadir') / 'doc' / meson.project_name()
)