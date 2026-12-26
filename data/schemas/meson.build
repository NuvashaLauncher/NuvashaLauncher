# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

install_data('io.github.nuvashalauncher.nuvashalauncher.gschema.xml',
  install_dir: datadir / 'glib-2.0/schemas',
)

if get_option('launcher')
  compiled_schemas = gnome.compile_schemas(
    depend_files: files('io.github.nuvashalauncher.nuvashalauncher.gschema.xml'),
  )
endif
