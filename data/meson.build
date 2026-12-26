# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

desktop_file = i18n.merge_file(
  input: 'desktop' / (app_id + '.desktop.in'),
  output: app_id + '.desktop',
  type: 'desktop',
  po_dir: meson.project_source_root() / 'po',
  install: true,
  install_dir: datadir / 'applications',
)

metainfo_conf = configuration_data()
metainfo_conf.set('VERSION', meson.project_version())

metainfo_in = configure_file(
  input: 'desktop' / (app_id + '.metainfo.xml.in'),
  output: app_id + '.metainfo.xml.in',
  configuration: metainfo_conf,
)

metainfo_file = i18n.merge_file(
  input: metainfo_in,
  output: app_id + '.metainfo.xml',
  po_dir: meson.project_source_root() / 'po',
  install: true,
  install_dir: datadir / 'metainfo',
)

service_conf = configuration_data()
service_conf.set('BINDIR', bindir)

configure_file(
  input: 'desktop' / (app_id + '.service.in'),
  output: app_id + '.service',
  configuration: service_conf,
  install: true,
  install_dir: datadir / 'dbus-1/services',
)

subdir('schemas')

if get_option('launcher')
  resources_src = gnome.compile_resources(
    'nuvashalauncher-resources',
    'resources/nuvashalauncher.gresource.xml',
    source_dir: ['resources', '.'],
  )

  install_data('resources/fallback.png',
    install_dir: app_datadir,
  )
endif

install_data('desktop' / (app_id + '.mime.xml'),
  rename: app_id + '.xml',
  install_dir: datadir / 'mime/packages',
)

install_data('icons/scalable/apps' / (app_id + '.svg'),
  install_dir: datadir / 'icons/hicolor/scalable/apps',
)

install_data('icons/symbolic/apps' / (app_id + '-symbolic.svg'),
  install_dir: datadir / 'icons/hicolor/symbolic/apps',
)

install_data('completions/nuvashalauncher.bash',
  rename: 'nuvashalauncher',
  install_dir: datadir / 'bash-completion/completions',
)

install_man('man/nuvashalauncher.1')

desktop_validate = find_program('desktop-file-validate', required: false)
if desktop_validate.found()
  test('validate-desktop', desktop_validate,
    args: [desktop_file],
    suite: 'validate',
  )
endif

appstreamcli = find_program('appstreamcli', required: false)
if appstreamcli.found()
  test('validate-metainfo', appstreamcli,
    args: ['validate', '--no-net', metainfo_file],
    suite: 'validate',
  )
endif
