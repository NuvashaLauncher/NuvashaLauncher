# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

project('nuvashalauncher', 'c',
  version: '3.7',
  license: 'GPL-3.0-only',
  meson_version: '>= 1.1.0',
  default_options: [
    'c_std=c17',
    'warning_level=2',
    'werror=true',
    'b_pie=true',
    'buildtype=debugoptimized',
  ],
)

gnome = import('gnome')
i18n = import('i18n')
fs = import('fs')
cc = meson.get_compiler('c')

app_id = 'io.github.nuvashalauncher.nuvashalauncher'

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
conf.set_quoted('NUVASHALAUNCHER_APP_ID', app_id)
conf.set_quoted('NUVASHALAUNCHER_RESOURCE_PATH', '/' + app_id.replace('.', '/'))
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
if get_option('launcher') or not get_option('website')
  test('validate-translations', bash,
    args: [meson.project_source_root() / 'build-aux/check-translations.sh', '--check-po'],
    workdir: meson.project_source_root(),
    suite: 'validate',
  )
  subdir('po')
  subdir('data')
  subdir('help')
endif

if get_option('launcher')
  run_target('test-flatpak-runtime',
    command: [bash, meson.project_source_root() / 'build-aux/test-flatpak-runtime.sh'],
  )

  # Layer-isolated dependencies:
  # - core and cli link ONLY against core_deps (no GTK/libadwaita/epoxy).
  # - ui and main link against core_deps + ui_deps.
  math_dep = cc.find_library('m', required: false)

  core_deps = [
    dependency('gdk-pixbuf-2.0', include_type: 'system'),
    dependency('gio-2.0', version: '>= 2.80', include_type: 'system'),
    dependency('gio-unix-2.0', version: '>= 2.80', include_type: 'system'),
    dependency('json-glib-1.0', include_type: 'system'),
    dependency('libsoup-3.0', version: '>= 3.0', include_type: 'system'),
    dependency('libarchive', include_type: 'system'),
    dependency('libsecret-1', include_type: 'system'),
    math_dep,
  ]

  ui_deps = [
    dependency('gtk4', version: '>= 4.18', include_type: 'system'),
    dependency('libadwaita-1', version: '>= 1.8', include_type: 'system'),
    dependency('epoxy', include_type: 'system'),
    dependency('md4c-html', include_type: 'system'),
    dependency('libxml-2.0', include_type: 'system'),
  ]

  subdir('src')

  devenv = environment()
  devenv.set('NUVASHALAUNCHER_ART_DIR', meson.project_source_root() / 'data')
  devenv.set('GSETTINGS_SCHEMA_DIR', meson.project_build_root() / 'data/schemas')
  devenv.set('NUVASHALAUNCHER_LOCALE_DIR', meson.project_build_root() / 'po')
  devenv.set('NUVASHALAUNCHER_HELP_DIR',
             meson.project_build_root() / 'help' + ':' + meson.project_source_root() / 'help')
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
  subdir('website')
endif

summary({
  'prefix': prefix,
  'launcher': get_option('launcher'),
  'flatpak': get_option('flatpak'),
  'tests': get_option('tests'),
  'website': get_option('website'),
  'static_analysis': get_option('static_analysis'),
  'curseforge_api_key': cf_key != '',
}, bool_yn: true)
