/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <gio/gio.h>

char *nuvashalauncher_world_unique_folder (const char *parent, const char *base_name);
GPtrArray *nuvashalauncher_world_folders (const char *zip_path, GError **error);
gboolean nuvashalauncher_world_import_folder (const char *zip_path, const char *saves_dir,
                                              GPtrArray *folders, guint index, GError **error);
gboolean nuvashalauncher_world_import (const char *zip_path, const char *saves_dir, GError **error);
