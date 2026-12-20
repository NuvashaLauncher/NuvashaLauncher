/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MODPACK_PRIVATE_H
#define NUVASHALAUNCHER_MODPACK_PRIVATE_H

#include "modpack.h"

#define NUVASHALAUNCHER_MODPACK_FORMAT_VERSION 1
#define NUVASHALAUNCHER_MODPACK_INVENTORY_FILE ".nuvasha-modpack"
#define NUVASHALAUNCHER_MODPACK_RECOVERY_FILE ".nuvasha-modpack-pending"

NuvashaLauncherTaskScope *extract_overrides_async (const char *archive_path,
                                       const char *directory,
                                       guint64 max_size,
                                       GAsyncReadyCallback callback,
                                       gpointer user_data);
gboolean extract_overrides_finish (GAsyncResult *result, GError **error);
gboolean nuvashalauncher_modpack_extract_overrides (const char *archive_path,
                                                   const char *directory,
                                                   GError **error);
gboolean nuvashalauncher_modpack_archive_entry_is_safe (const char *name, guint32 type,
                                            const char *hardlink,
                                            GError **error);

#endif /* NUVASHALAUNCHER_MODPACK_PRIVATE_H */
