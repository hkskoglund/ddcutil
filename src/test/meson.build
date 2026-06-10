if use_testcases
  testcases_sources = files([
    'i2c/i2c_testutil.c',
    'testcase_table.c',
    'testcases.c'
  ])
else
  testcases_sources = files([
    'testcase_mock_table.c'
  ])
endif

test_inc = project_inc

libtestcases = static_library('testcases',
  testcases_sources,
  include_directories: test_inc,
  dependencies: [glib_dep],
  c_args: ['-Wall', '-Werror'],
  install: false
)

testcases_dep = declare_dependency(
  link_with: libtestcases,
  include_directories: test_inc,
  dependencies: [glib_dep]
)
