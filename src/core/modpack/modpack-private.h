/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MODPACK_PRIVATE_H
#define NUVASHALAUNCHER_MODPACK_PRIVATE_H

#include "modpack.h"
#include "content/content-catalog.h"

static const NuvashaLauncherContentType modpack_index_types[] = {
  NUVASHALAUNCHER_CONTENT_MOD, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
  NUVASHALAUNCHER_CONTENT_SHADER_PACK, NUVASHALAUNCHER_CONTENT_DATAPACK,
};

#define NUVASHALAUNCHER_MODPACK_FORMAT_VERSION 1
#define NUVASHALAUNCHER_MODRINTH_INDEX_FILE "modrinth.index.json"
#define NUVASHALAUNCHER_MODRINTH_CDN_HOST "cdn.modrinth.com"
#define NUVASHALAUNCHER_MODRINTH_CDN_RAW_HOST "cdn-raw.modrinth.com"

typedef struct {
  GTask *task; /* borrowed while the worker runs */
  NuvashaLauncherModpackExportProgressFunc callback;
  gpointer data;
} ModpackExportProgress;

void modpack_export_progress (guint64 done, guint64 total, const char *detail, gpointer user_data);

struct archive;
gboolean modpack_export_write_bytes (struct archive *archive, const char *name,
                                     const void *data, gsize length, GError **error);
/* The caller retains ownership of the open regular file. */
gboolean modpack_export_write_fd (struct archive *archive, int fd, gint64 size,
                                  const char *source, const char *target,
                                  GCancellable *cancellable, GError **error);

gboolean modpack_export_excludes_path (const char *relative, gboolean include_transient);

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
