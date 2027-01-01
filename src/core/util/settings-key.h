/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once

#include <gio/gio.h>

char *nuvashalauncher_load_curseforge_api_key_secret (GError **error);
gboolean nuvashalauncher_save_curseforge_api_key_secret (const char *value, GError **error);
