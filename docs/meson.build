if get_option('doxygen').allowed()
  subdir('doxygen')

  if get_option('docbase')
    # Equivalent to docbase_DATA = ddcutil-c-api
    # This also handles EXTRA_DIST as Meson includes installed data in dist
    install_data('ddcutil-c-api',
      install_dir: get_option('datadir') / 'doc-base'
    )

    install_docs = find_program('install-docs', required: false)
    if install_docs.found()
      # Equivalent to install-data-hook and uninstall-hook logic.
      # Note: This script runs during the installation phase.
      meson.add_install_script(install_docs, '--install-changed')

      # Since Meson has no native uninstall-hook, we provide a run_target
      # to allow manual execution of the registry update after uninstallation.
      run_target('uninstall-docs',
        command: [install_docs, '--install-changed']
      )
    endif
  endif
endif
