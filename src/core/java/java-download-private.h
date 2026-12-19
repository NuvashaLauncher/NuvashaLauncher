/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H
#define NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H

#include "java-download.h"

G_BEGIN_DECLS

#define JAVA_DOWNLOAD_MAX_ARCHIVE_SIZE (G_GINT64_CONSTANT (1024) * 1024 * 1024)
#define JAVA_DOWNLOAD_MAX_UNPACKED_SIZE (G_GUINT64_CONSTANT (2) * 1024 * 1024 * 1024)
#define JAVA_DOWNLOAD_MAX_ENTRIES 65536U

char *java_download_find_executable_in_dir (const char *root);
gboolean java_download_is_valid_sha256_hex (const char *hex);

gboolean java_mojang_valid_sha1 (const char *hash);
gboolean java_mojang_parse_index (JsonObject *root, GPtrArray *releases);
NuvashaLauncherTaskScope *java_mojang_download_async (
  NuvashaLauncherDownloadService *service, const NuvashaLauncherJavaRelease *release,
  const char *dir, NuvashaLauncherDownloadProgressFunc progress,
  GAsyncReadyCallback callback, gpointer user_data);

G_END_DECLS

#endif /* NUVASHALAUNCHER_JAVA_DOWNLOAD_PRIVATE_H */
