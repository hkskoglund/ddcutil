if use_testcases
  testcases_sources = [
    'i2c/i2c_testutil.c',
    'testcase_table.c',
    'testcases.c'
  ]
else
  testcases_sources = [
    'testcase_mock_table.c'
  ]
endif

test_inc = project_inc

testcases_dep = declare_dependency(
  sources: testcases_sources,
  include_directories: test_inc,
  dependencies: [glib_dep],
  compile_args: ['-Wall', '-Werror']
)
