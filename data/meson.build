# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

desktop_file = i18n.merge_file(
  input: 'desktop/io.github.nuvashalauncher.nuvashalauncher.desktop.in',
  output: 'io.github.nuvashalauncher.nuvashalauncher.desktop',
  type: 'desktop',
  po_dir: meson.project_source_root() / 'po',
  install: true,
  install_dir: datadir / 'applications',
)

metainfo_conf = configuration_data()
metainfo_conf.set('VERSION', meson.project_version())

metainfo_in = configure_file(
  input: 'desktop/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml.in',
  output: 'io.github.nuvashalauncher.nuvashalauncher.metainfo.xml.in',
  configuration: metainfo_conf,
)

metainfo_file = i18n.merge_file(
  input: metainfo_in,
  output: 'io.github.nuvashalauncher.nuvashalauncher.metainfo.xml',
  po_dir: meson.project_source_root() / 'po',
  install: true,
  install_dir: datadir / 'metainfo',
)

service_conf = configuration_data()
service_conf.set('BINDIR', bindir)

configure_file(
  input: 'desktop/io.github.nuvashalauncher.nuvashalauncher.service.in',
  output: 'io.github.nuvashalauncher.nuvashalauncher.service',
  configuration: service_conf,
  install: true,
  install_dir: datadir / 'dbus-1/services',
)

subdir('schemas')

install_data('desktop/io.github.nuvashalauncher.nuvashalauncher.mime.xml',
  rename: 'io.github.nuvashalauncher.nuvashalauncher.xml',
  install_dir: datadir / 'mime/packages',
)

install_data('icons/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg',
  install_dir: datadir / 'icons/hicolor/scalable/apps',
)

install_data('icons/symbolic/apps/io.github.nuvashalauncher.nuvashalauncher-symbolic.svg',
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
