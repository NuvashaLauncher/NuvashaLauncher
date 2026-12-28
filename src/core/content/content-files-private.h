/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_FILES_PRIVATE_H
#define NUVASHALAUNCHER_CONTENT_FILES_PRIVATE_H

#include "content-files.h"
#include <json-glib/json-glib.h>

#define MAX_LOCAL_ARCHIVE_MEMBER_SIZE (1024 * 1024)
#define NUVASHALAUNCHER_PACK_METADATA_FILE "pack.mcmeta"

void nuvashalauncher_content_apply_local_metadata (NuvashaLauncherContentFile *file,
                                       NuvashaLauncherContentType type);
void nuvashalauncher_content_apply_pack_metadata (NuvashaLauncherContentFile *file,
                                                  NuvashaLauncherContentType  type);
void nuvashalauncher_content_apply_mcmod (NuvashaLauncherContentFile *file,
                                          const guint8               *data,
                                          gsize                       length,
                                          char                      **icon_member);
void nuvashalauncher_content_apply_litemod (NuvashaLauncherContentFile *file,
                                            const guint8               *data,
                                            gsize                       length);
void nuvashalauncher_content_apply_toml (NuvashaLauncherContentFile *file,
                                         const guint8               *data,
                                         gsize                       length,
                                         const GByteArray           *manifest_data,
                                         char                      **icon_member);
gboolean nuvashalauncher_content_is_builtin_mod_dependency (const char *name);
void nuvashalauncher_content_add_dependency_with_range (GPtrArray  *dependencies,
                                                        const char *id,
                                                        const char *range);
char *nuvashalauncher_content_json_authors_string (JsonObject *object,
                                                   const char *member);
void nuvashalauncher_content_local_provided_ids_from_json (JsonObject *object,
                                                           GPtrArray  *provided_ids);
char *nuvashalauncher_content_toml_string (const char *contents,
                                           const char *key);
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
void nuvashalauncher_content_merge_dependencies (GPtrArray **destination,
                                     GPtrArray *source);
gboolean nuvashalauncher_content_version_satisfies (const char *version,
                                                    const char *range);

#endif
