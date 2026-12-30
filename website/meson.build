# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

website_deps = [
  dependency('gio-2.0', version: '>= 2.80', include_type: 'system'),
  dependency('libxml-2.0', include_type: 'system'),
  dependency('md4c-html', include_type: 'system'),
]

website_inc = [config_inc, include_directories('src', '../src/core')]
website_support = static_library('website-support',
  'src/help.c',
  '../src/core/util/fs.c',
  '../src/core/util/fs-tree.c',
  '../src/core/util/task.c',
  include_directories: website_inc,
  dependencies: website_deps,
)
website_dep = declare_dependency(
  link_with: website_support,
  include_directories: website_inc,
  dependencies: website_deps,
)
website_exe = executable('nuvasha-website',
  'src/build.c',
  'src/render.c',
  'src/man.c',
  c_args: ['-DWEBSITE_SOURCE_ROOT="@0@"'.format(meson.project_source_root())],
  dependencies: website_dep,
)

if get_option('tests')
  website_test = executable('test-website', '../tests/website/test-website.c',
    dependencies: website_dep,
    build_by_default: false,
  )
  test('test-website', website_test, suite: 'website')
endif

run_target('website',
  command: [website_exe],
)

libsoup_dep = dependency('libsoup-3.0', include_type: 'system', required: false)
if libsoup_dep.found()
  website_server_exe = executable('nuvasha-website-server',
    'src/serve.c',
    dependencies: [libsoup_dep],
  )
  run_target('website-serve',
    command: [website_server_exe, meson.project_source_root() / 'website/build'],
    depends: [website_exe],
  )
endif

if get_option('launcher')
  capture_media_exe = executable('nuvasha-capture-media',
    'tools/capture-media.c',
    'tools/capture-art.c',
    dependencies: nuvasha_ui_test_dep,
    build_by_default: false,
  )
  capture_media_env = environment()
  capture_media_env.set('CAPTURE_VERSION', meson.project_version())
  capture_media_env.set('CAPTURE_MEDIA_BIN', capture_media_exe.full_path())
  run_target('screenshots',
    command: [bash, meson.project_source_root() / 'website/tools/capture-media.sh', 'screenshots'],
    depends: [capture_media_exe, compiled_schemas],
    env: capture_media_env,
  )
  run_target('showcase',
    command: [bash, meson.project_source_root() / 'website/tools/capture-media.sh', 'showcase'],
    depends: [capture_media_exe, compiled_schemas],
    env: capture_media_env,
  )
  run_target('website-media',
    command: [bash, meson.project_source_root() / 'website/tools/capture-media.sh', 'all'],
    depends: [capture_media_exe, compiled_schemas],
    env: capture_media_env,
  )
endif
