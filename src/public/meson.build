ddcutil_macros_h = configure_file(
  input: 'ddcutil_macros.h.in',
  output: 'ddcutil_macros.h',
  configuration: conf_data
)

# Install public headers if libddcutil is being built
if get_option('lib')
  install_headers(ddcutil_macros_h)
  install_headers('ddcutil_status_codes.h',
                  'ddcutil_types.h', 'ddcutil_c_api.h')
endif

