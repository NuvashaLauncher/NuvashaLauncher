/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Core content-file model and filesystem operations (mods, resource packs,
 * shader packs, and datapacks). Free of any GTK/UI dependencies. */

#ifndef NUVASHALAUNCHER_CONTENT_FILES_H
#define NUVASHALAUNCHER_CONTENT_FILES_H

#include "content/content-catalog.h"
#include "util/task.h"

G_BEGIN_DECLS

/* What the loaders and the game ignore: a file whose name ends with
 * this is not loaded, and taking it off the name loads it again. */
#define NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX ".disabled"

/* One file of the instance folder of this content, and what Modrinth
 * knows about it. */
typedef struct {
  char *path;      /* the file as it is now, suffix included */
  char *filename;  /* without the suffix, which is what a row shows */
  guint64 size;    /* size used by the content-index fingerprint */
  gint64 mtime_usec; /* modification time used by the fingerprint */
  guint32 murmur2; /* CurseForge Murmur2 fingerprint when cached */
  char *sha1;      /* the hash of the bytes, or NULL while unknown */
  char *sha512;    /* Modrinth hash when the index knows it */
  char *download_url; /* Modrinth source URL when the index knows it */
  gboolean enabled;
  gboolean is_directory;

  /* What a hash lookup answered, all NULL for a file Modrinth does not
   * know or while the network is not there. */
  char *provider;
  char *project_id;
  char *local_id;
  char *local_version;
  GPtrArray *provided_ids; /* alias/bundled mod IDs provided by this file */
  char *project_name;
  char *search_key;  /* casefolded title and filename for installed search */
  char *description;
  char *authors;
  char *homepage;
  char *license;
  gboolean update_locked;
  gboolean local_metadata;
  gboolean metadata_checked;
  gboolean metadata_dirty;
  gboolean index_dirty;
  char *icon_url;
  char *local_icon_member;
  char *local_icon_path;
  char *version_id;
  char *version_name;
  char *version_number;
  GPtrArray *required_dependencies; /* project ids this file requires */
  GPtrArray *optional_dependencies;
  GPtrArray *incompatible_dependencies;
} NuvashaLauncherContentFile;

void nuvashalauncher_content_file_free (NuvashaLauncherContentFile *file);
void nuvashalauncher_content_file_refresh_search_key (NuvashaLauncherContentFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (NuvashaLauncherContentFile, nuvashalauncher_content_file_free)

/* The folder of @instance_directory that @type lives in. (transfer full) */
char *nuvashalauncher_content_folder_path (const char                *instance_directory,
                                           NuvashaLauncherContentType type);

/* The name @filename has when the content is enabled or disabled.
 * @enabled is TRUE to remove the ".disabled" suffix, or FALSE to add it.
 * (transfer full) */
char *nuvashalauncher_content_disabled_name (const char *filename, gboolean enabled);

/* Renames the file at @path so that it is disabled or enabled again.
 * @disabled is TRUE to add the ".disabled" suffix, or FALSE to remove it.
 * Returns the file's new path. (transfer full) */
char *nuvashalauncher_content_set_disabled (const char  *path,
                                            gboolean     disabled,
                                            GError     **error);
gboolean nuvashalauncher_content_remove_file (const char *path, GError **error);
gboolean nuvashalauncher_content_ensure_folder (const char *path, GError **error);
void nuvashalauncher_content_delete_async (GFile               *file,
                                           int                  io_priority,
                                           GCancellable        *cancellable,
                                           GAsyncReadyCallback  callback,
                                           gpointer             user_data);
gboolean nuvashalauncher_content_delete_finish (GFile         *file,
                                                GAsyncResult  *result,
                                                GError       **error);

/* The files of @instance_directory for @type, sorted by name, each one
 * hashed. (transfer full) the NuvashaLauncherContentFile*. */
NuvashaLauncherTaskScope *nuvashalauncher_content_scan_async (const char                *instance_directory,
                                                              NuvashaLauncherContentType type,
                                                              GAsyncReadyCallback        callback,
                                                              gpointer                   user_data);

/* (transfer full) the NuvashaLauncherContentFile*. NULL on error. */
GPtrArray *nuvashalauncher_content_scan_finish (GAsyncResult  *result,
                                                GError       **error);

/* Completes local archive metadata extraction after the file list is shown. */
NuvashaLauncherTaskScope *nuvashalauncher_content_metadata_async (GPtrArray                 *files,
                                                                  NuvashaLauncherContentType type,
                                                                  GAsyncReadyCallback        callback,
                                                                  gpointer                   user_data);
gboolean nuvashalauncher_content_metadata_finish (GAsyncResult *result, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_content_load_local_icon_async (
  NuvashaLauncherContentFile *file,
  GAsyncReadyCallback         callback,
  gpointer                    user_data);
char *nuvashalauncher_content_load_local_icon_finish (GAsyncResult *result,
                                                      GError      **error);

/* Synchronous, for worker threads. */
guint nuvashalauncher_content_count (const char                *instance_directory,
                               NuvashaLauncherContentType type,
                               GCancellable              *cancellable);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTENT_FILES_H */
