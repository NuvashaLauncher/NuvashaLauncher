/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <gio/gio.h>

char *nuvashalauncher_world_unique_folder (const char *parent, const char *base_name);
gboolean nuvashalauncher_world_import (const char *zip_path, const char *saves_dir, GError **error);
