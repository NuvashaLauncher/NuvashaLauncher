# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

schema_file = app_id + '.gschema.xml'

install_data(schema_file,
  install_dir: datadir / 'glib-2.0/schemas',
)

if get_option('launcher')
  compiled_schemas = gnome.compile_schemas(
    depend_files: files(schema_file),
  )
endif
