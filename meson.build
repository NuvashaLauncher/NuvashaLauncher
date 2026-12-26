# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

project('nuvashalauncher', 'c',
  version: files('VERSION'),
  license: 'GPL-3.0-only',
  meson_version: '>= 1.1.0',
  default_options: [
    'c_std=c17',
    'warning_level=2',
    'b_pie=true',
    'buildtype=debugoptimized',
  ],
)

gnome = import('gnome')
i18n = import('i18n')
fs = import('fs')
cc = meson.get_compiler('c')

prefix = get_option('prefix')
bindir = prefix / get_option('bindir')
datadir = prefix / get_option('datadir')
localedir = prefix / get_option('localedir')
app_datadir = datadir / 'nuvashalauncher'

common_c_args = cc.get_supported_arguments([
  '-Wpedantic',
  '-Wshadow',
  '-Wformat=2',
  '-Wstrict-prototypes',
  '-Wmissing-prototypes',
  '-Wundef',
  '-Wnull-dereference',
  '-Wimplicit-fallthrough',
  '-Wno-overlength-strings',
  '-fstack-protector-strong',
  '-DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_80',
  '-DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_80',
  '-DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_18',
  '-DGDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_18',
  '-DADW_VERSION_MIN_REQUIRED=ADW_VERSION_1_8',
  '-DADW_VERSION_MAX_ALLOWED=ADW_VERSION_1_8',
])

common_link_args = cc.get_supported_link_arguments([
  '-Wl,-z,relro',
  '-Wl,-z,now',
])

if get_option('optimization') != '0' and get_option('b_sanitize') == 'none'
  # Respect the toolchain's stronger fortification (including GNOME SDK).
  if cc.get_define('_FORTIFY_SOURCE') not in ['2', '3']
    common_c_args += cc.get_supported_arguments(['-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=2'])
  endif
  common_c_args += cc.get_supported_arguments([
    '-ffunction-sections',
    '-fdata-sections',
  ])
  common_link_args += cc.get_supported_link_arguments([
    '-Wl,--gc-sections',
  ])
endif

if get_option('static_analysis')
  common_c_args += cc.get_supported_arguments(['-fanalyzer'])
endif

conf = configuration_data()
conf.set_quoted('NUVASHALAUNCHER_LOCALE_DIR', localedir)
conf.set_quoted('NUVASHALAUNCHER_DATA_DIR', app_datadir)
conf.set_quoted('NUVASHALAUNCHER_VERSION', meson.project_version())

if get_option('flatpak')
  conf.set10('NUVASHALAUNCHER_FLATPAK', true)
endif

cf_key = get_option('curseforge_api_key').strip()
if cf_key != ''
  conf.set_quoted('NUVASHALAUNCHER_CURSEFORGE_API_KEY', cf_key)
endif

configure_file(output: 'config.h', configuration: conf)
config_inc = include_directories('.')

add_project_arguments(common_c_args, language: 'c')
add_project_link_arguments(common_link_args, language: 'c')

bash = find_program('bash')
run_target('check-potfiles',
  command: [bash, meson.project_source_root() / 'build-aux/check-translations.sh'],
)
run_target('check-translations',
  command: [bash, meson.project_source_root() / 'build-aux/check-translations.sh', '--check-po'],
)
test('validate-translations', bash,
  args: [meson.project_source_root() / 'build-aux/check-translations.sh', '--check-po'],
  workdir: meson.project_source_root(),
  suite: 'validate',
)
run_target('test-flatpak-runtime',
  command: [bash, meson.project_source_root() / 'build-aux/test-flatpak-runtime.sh'],
)

subdir('po')
subdir('data')

if get_option('launcher')
  # Layer-isolated dependencies:
  # - core and cli link ONLY against core_deps (no GTK/libadwaita/epoxy).
  # - ui and main link against core_deps + ui_deps.
  math_dep = cc.find_library('m', required: false)

  core_deps = [
    dependency('gio-2.0', include_type: 'system'),
    dependency('gio-unix-2.0', include_type: 'system'),
    dependency('json-glib-1.0', include_type: 'system'),
    dependency('libsoup-3.0', include_type: 'system'),
    dependency('libarchive', include_type: 'system'),
    dependency('libsecret-1', include_type: 'system'),
    math_dep,
  ]

  ui_deps = [
    dependency('gtk4', include_type: 'system'),
    dependency('libadwaita-1', version: '>= 1.8', include_type: 'system'),
    dependency('epoxy', include_type: 'system'),
    dependency('md4c-html', include_type: 'system'),
    dependency('libxml-2.0', include_type: 'system'),
  ]

  resources_src = gnome.compile_resources(
    'nuvashalauncher-resources',
    'data/resources/nuvashalauncher.gresource.xml',
    source_dir: ['data/resources', 'data'],
  )

  install_data('data/resources/fallback.png',
    install_dir: app_datadir,
  )

  subdir('src')

  devenv = environment()
  devenv.set('GSETTINGS_SCHEMA_DIR', meson.project_build_root() / 'data/schemas')
  devenv.prepend('PATH', meson.project_build_root() / 'src')
  meson.add_devenv(devenv)

  if get_option('tests')
    subdir('tests')
  endif

  gnome.post_install(
    glib_compile_schemas: true,
    gtk_update_icon_cache: true,
    update_desktop_database: true,
    update_mime_database: true,
  )
endif

if get_option('website')
  website_deps = [
    dependency('gio-2.0', include_type: 'system'),
    dependency('libxml-2.0', include_type: 'system'),
    dependency('md4c-html', include_type: 'system'),
  ]
  website_exe = executable('nuvasha-website',
    [
      'website/src/build.c',
      'website/src/render.c',
      'website/src/man.c',
      'src/core/util/fs.c',
      'src/core/util/fs-tree.c',
      'src/core/util/task.c',
    ],
    include_directories: include_directories('src/core'),
    c_args: ['-DWEBSITE_SOURCE_ROOT="@0@"'.format(meson.project_source_root())],
    dependencies: website_deps,
  )
  run_target('website',
    command: [website_exe],
  )
  libsoup_dep = dependency('libsoup-3.0', include_type: 'system', required: false)
  if libsoup_dep.found()
    website_server_exe = executable('nuvasha-website-server',
      'website/src/serve.c',
      dependencies: [libsoup_dep],
    )
    run_target('website-serve',
      command: [website_server_exe, meson.project_source_root() / 'website/build'],
      depends: [website_exe],
    )
  endif
  if get_option('launcher')
    capture_media_exe = executable('nuvasha-capture-media',
      'website/tools/capture-media.c',
      include_directories: [config_inc, ui_inc],
      link_whole: libnuvasha_resources,
      link_with: [libnuvasha_ui, libnuvasha_cli, libnuvasha_core, libnuvasha_util, libnuvasha_test_secret_store],
      dependencies: ui_deps + core_deps,
      build_by_default: false,
    )
    capture_media_env = environment()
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
endif
