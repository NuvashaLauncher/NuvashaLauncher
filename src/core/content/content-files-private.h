/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_FILES_PRIVATE_H
#define NUVASHALAUNCHER_CONTENT_FILES_PRIVATE_H

#include "content-files.h"

void nuvashalauncher_content_apply_local_metadata (NuvashaLauncherContentFile *file,
                                       NuvashaLauncherContentType type);
void nuvashalauncher_content_read_archive_members (const char *path,
                                                   const char * const *members,
                                                   gsize count,
                                                   gboolean stop_on_first,
                                                   GByteArray **out_results);
char *nuvashalauncher_content_local_icon_cache_path (const char *key,
                                                     char **out_directory);
gboolean nuvashalauncher_content_write_cached_local_icon (const char *sha1,
                                                          const guint8 *data,
                                                          gsize len,
                                                          char **out_path,
                                                          GError **error);
NuvashaLauncherTaskScope *nuvashalauncher_content_load_local_icon_async (NuvashaLauncherContentFile *file,
                                                GAsyncReadyCallback callback,
                                                gpointer user_data);
char *nuvashalauncher_content_load_local_icon_finish (GAsyncResult *result,
                                          GError **error);
void nuvashalauncher_content_merge_dependencies (GPtrArray **destination,
                                     GPtrArray *source);
gboolean nuvashalauncher_content_version_satisfies (const char *version,
                                                    const char *range);

#endif
