/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_INDEX_H
#define NUVASHALAUNCHER_CONTENT_INDEX_H

#include <gio/gio.h>

#include "content/content-catalog.h"
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_CONTENT_INDEX_FILENAME ".index.json"
#define NUVASHALAUNCHER_CONTENT_INDEX_CORRUPT_FILENAME NUVASHALAUNCHER_CONTENT_INDEX_FILENAME ".corrupt"

#define NUVASHALAUNCHER_CONTENT_INDEX_ERROR (nuvashalauncher_content_index_error_quark ())

typedef enum {
  NUVASHALAUNCHER_CONTENT_INDEX_ERROR_INVALID
} NuvashaLauncherContentIndexError;

typedef struct {
  gboolean needs_rescan;
  char *filename;
  guint64 size;
  gint64 mtime_usec;
  guint32 murmur2;
  char *hash;
  char *hash512;
  char *download_url;
  char *env_client;
  char *env_server;
  char *provider;
  char *project_id;
  char *local_id;
  char *local_version;
  char *project_name;
  char *description;
  char *authors;
  char *homepage;
  char *license;
  gboolean update_locked;
  char *icon_url;
  gboolean metadata_checked;
  char *local_icon_member;
  char *local_icon_path;
  char *version_id;
  char *version_name;
  GPtrArray *provided_ids;
  GPtrArray *required_dependencies;
  GPtrArray *optional_dependencies;
  GPtrArray *incompatible_dependencies;
} NuvashaLauncherContentIndexEntry;

void nuvashalauncher_content_index_entry_free (NuvashaLauncherContentIndexEntry *entry);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherContentIndexEntry,
                               nuvashalauncher_content_index_entry_free)

GQuark nuvashalauncher_content_index_error_quark (void);

char *nuvashalauncher_content_index_path (const char *instance_directory,
                                          NuvashaLauncherContentType type);
GPtrArray *nuvashalauncher_content_index_load_sync (const char *instance_directory,
                                        NuvashaLauncherContentType type,
                                        GError **error);

/* (transfer full) the operation. The callback never runs before the call
 * that starts it returns, so the handle can be stored here and released
 * from the callback. */
NuvashaLauncherTaskScope *nuvashalauncher_content_index_load_async (const char *instance_directory,
                                           NuvashaLauncherContentType type,
                                           GAsyncReadyCallback callback,
                                           gpointer user_data);
GPtrArray *nuvashalauncher_content_index_load_finish (GAsyncResult *result,
                                          GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_content_index_update_async (const char *instance_directory,
                                              NuvashaLauncherContentType type,
                                              NuvashaLauncherContentIndexEntry *entry,
                                              GAsyncReadyCallback callback,
                                              gpointer user_data);

NuvashaLauncherTaskScope *nuvashalauncher_content_index_remove_async (const char *instance_directory,
                                              NuvashaLauncherContentType type,
                                              const char *filename,
                                              GAsyncReadyCallback callback,
                                              gpointer user_data);

gboolean nuvashalauncher_content_index_apply_batch_sync (const char *instance_directory,
                                                         NuvashaLauncherContentType type,
                                                         GPtrArray *remove_filenames,
                                                         GPtrArray *upsert_entries,
                                                         GError **error);

gboolean nuvashalauncher_content_index_update_batch_sync (const char *instance_directory,
                                                          NuvashaLauncherContentType type,
                                                          GPtrArray *entries,
                                                          GError **error);

/* Completes update_async() and remove_async(). */
gboolean nuvashalauncher_content_index_modify_finish (GAsyncResult *result,
                                          GError **error);

gint64 nuvashalauncher_content_index_numeric_id (const char *text);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTENT_INDEX_H */
