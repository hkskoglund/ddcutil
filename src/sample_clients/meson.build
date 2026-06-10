if get_option('lib')
  sample_programs = {
    'laclient': files('clmain.c'),
    'demo_capabilities': files('demo_capabilities.c'),
    'demo_display_selection': files('demo_display_selection.c'),
    'demo_feature_list': files('demo_feature_list.c'),
    'demo_get_set_vcp': files('demo_get_set_vcp.c'),
    'demo_global_settings': files('demo_global_settings.c'),
    'demo_profile_features': files('demo_profile_features.c'),
    'demo_redirection': files('demo_redirection.c'),
    'demo_vcpinfo': files('demo_vcpinfo.c'),
  }

  # Sample clients should only use public headers and the root (for config.h)
  sample_inc = [inc_root, include_directories('..')]

  foreach name, src : sample_programs
    executable(name, src,
      include_directories: sample_inc,
      # Assuming libddcutil is defined in src/libmain/meson.build 
      # and assigned to a variable named libddcutil.
      link_with: libddcutil,
      dependencies: glib_dep,
      c_args: ['-Wall'],
      pie: true,
      install: false
    )
  endforeach
endif