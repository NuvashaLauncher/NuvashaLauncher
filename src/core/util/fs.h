/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_FS_H
#define NUVASHALAUNCHER_FS_H

#include <gio/gio.h>
#include <glib/gstdio.h>
#include "task.h"

G_BEGIN_DECLS

/* Bounded local-document policies. These prevent malformed/corrupt local
 * metadata from forcing unbounded parser allocations.
 *
 * The arithmetic is done in a 64-bit type on purpose: a limit written as
 * plain `1024 * 1024` is an `int` product, which silently overflows as soon
 * as a limit grows past 2 GiB instead of failing loudly. */
#define NUVASHALAUNCHER_FS_MAX_CONTENT_INDEX_SIZE G_GINT64_CONSTANT (64 * 1024 * 1024)
#define NUVASHALAUNCHER_FS_MAX_INSTANCE_METADATA_SIZE G_GINT64_CONSTANT (16 * 1024 * 1024)
#define NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE G_GINT64_CONSTANT (64 * 1024 * 1024)
#define NUVASHALAUNCHER_FS_MAX_ASSET_INDEX_SIZE NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE
#define NUVASHALAUNCHER_FS_MAX_JSON_DOCUMENT_SIZE NUVASHALAUNCHER_FS_MAX_REMOTE_JSON_SIZE

/* Java and world archive names allow a final directory slash. */
gboolean nuvashalauncher_fs_archive_path_is_safe (const char *path);
gboolean nuvashalauncher_fs_relative_path_is_safe (const char *path);
gboolean nuvashalauncher_fs_replace_contents (const char *path, const void *contents,
                                  gssize length, int mode, GError **error);
gboolean nuvashalauncher_fs_make_directory (const char *path, int mode, GError **error);
gboolean nuvashalauncher_fs_get_contents_within (const char *path, goffset maximum,
                                      char **contents, gsize *length,
                                      GError **error);
/* Optional mtime is in seconds, obtained from the same descriptor as the data. */
gboolean nuvashalauncher_fs_get_contents_within_full (const char *path, goffset maximum,
                                                      char **contents, gsize *length,
                                                      gint64 *mtime, GCancellable *cancellable,
                                                      GError **error);
gboolean nuvashalauncher_fs_unlink (const char *path, GError **error);
gboolean nuvashalauncher_fs_rename (const char *source, const char *destination,
                        GError **error);
gboolean nuvashalauncher_fs_rename_new (const char *source, const char *destination,
                                        GError **error);
int nuvashalauncher_fs_open_temporary_file (const char *directory, const char *prefix,
                                char **path, GError **error);
char *nuvashalauncher_fs_make_temporary_directory (const char *parent, const char *prefix,
                                       GError **error);
gboolean nuvashalauncher_fs_move_file (GFile *source, GFile *destination,
                           GFileCopyFlags flags, GCancellable *cancellable,
                           GError **error);
gboolean nuvashalauncher_fs_copy_file (GFile *source, GFile *destination,
                            GFileCopyFlags flags, GCancellable *cancellable,
                            GError **error);
gboolean nuvashalauncher_fs_write_all_fd (int fd, const void *data, gsize length,
                                          const char *path, GError **error);
int nuvashalauncher_str_ptr_compare (gconstpointer a, gconstpointer b);
gboolean nuvashalauncher_fs_try_clone_fd (int src_fd, int dst_fd);
gboolean nuvashalauncher_fs_try_clone_path (const char *source_path,
                                            const char *target_path,
                                            gboolean    exclusive);
void nuvashalauncher_fs_replace_contents_async (GFile *file, const char *contents,
                                    gsize length, const char *etag,
                                    gboolean make_backup, GFileCreateFlags flags,
                                    GCancellable *cancellable,
                                    GAsyncReadyCallback callback,
                                    gpointer user_data);
gboolean nuvashalauncher_fs_replace_contents_finish (GFile *file, GAsyncResult *result,
                                          char **new_etag, GError **error);
void nuvashalauncher_fs_copy_async (GFile *source, GFile *destination, GFileCopyFlags flags,
                        int io_priority, GCancellable *cancellable,
                        GFileProgressCallback progress_callback,
                        gpointer progress_data, GAsyncReadyCallback callback,
                        gpointer user_data);
gboolean nuvashalauncher_fs_copy_finish (GFile *file, GAsyncResult *result,
                             GError **error);
void nuvashalauncher_fs_delete_async (GFile *file, int io_priority,
                          GCancellable *cancellable,
                          GAsyncReadyCallback callback, gpointer user_data);
gboolean nuvashalauncher_fs_delete_finish (GFile *file, GAsyncResult *result,
                               GError **error);

/* TRUE when every existing component of an absolute directory path can be
 * opened without following a symlink. Missing trailing components are
 * accepted so callers can create them securely afterwards. */
gboolean nuvashalauncher_fs_directory_is_real (const char *path);
int nuvashalauncher_fs_open_directory_nofollow (const char *path, GError **error);
int nuvashalauncher_fs_open_temporary_file_nofollow (const char *directory, char **name,
                                         char **path, int *parent_fd,
                                         GError **error);
gboolean nuvashalauncher_fs_unlink_at (int directory_fd, const char *name, GError **error);
gboolean nuvashalauncher_fs_rename_at (int directory_fd, const char *source,
                           const char *destination, GError **error);
gboolean nuvashalauncher_fs_make_directory_tree_nofollow (const char *directory,
                                              const char *relative, int mode,
                                              GError **error);
int nuvashalauncher_fs_open_file_nofollow (const char *directory, const char *relative,
                               int flags, int directory_mode, int mode,
                               GError **error);

/* Best-effort recursive removal that never follows symlinks. Used for
 * cleanup of private temporary trees; callers report the operation that
 * originally failed rather than replacing it with cleanup failure. */
void nuvashalauncher_fs_remove_tree (const char *path);

NuvashaLauncherTaskScope *nuvashalauncher_fs_remove_tree_async (const char *path,
                                        GAsyncReadyCallback callback,
                                        gpointer user_data);
gboolean nuvashalauncher_fs_remove_tree_finish (GAsyncResult *result, GError **error);

typedef gboolean (*NuvashaLauncherFsCopyFilter) (const char *name,
                                                 guint       depth,
                                                 gpointer    user_data);

gboolean nuvashalauncher_fs_merge_owned_files (GFile *source, GFile *destination,
                                              GPtrArray *owned_paths, GError **error);

gboolean nuvashalauncher_fs_copy_tree (GFile *source, GFile *destination,
                                      GCancellable *cancellable, GError **error);

NuvashaLauncherTaskScope *nuvashalauncher_fs_copy_tree_async (GFile *source, GFile *destination,
                                      GAsyncReadyCallback callback,
                                      gpointer user_data);
NuvashaLauncherTaskScope *nuvashalauncher_fs_copy_tree_filtered_async (
                                      GFile *source, GFile *destination,
                                      NuvashaLauncherFsCopyFilter filter,
                                      gpointer filter_data,
                                      GDestroyNotify filter_destroy,
                                      GAsyncReadyCallback callback,
                                      gpointer user_data);
gboolean nuvashalauncher_fs_copy_tree_finish (GAsyncResult *result, GError **error);

char    *nuvashalauncher_fs_safe_name (const char *id);
/* Reuses a SHA-1 checksum. A negative size skips the size check. */
gboolean nuvashalauncher_fs_verify_sha1 (const char *path, const char *expected_sha1,
                                        gint64 expected_size, GChecksum *checksum,
                                        GStatBuf *out_stat);
gboolean nuvashalauncher_fs_file_matches_sha1 (const char *path,
                                               const char *expected_sha1);

/* Centralized XDG user-data paths under <user data>/nuvashalauncher/. */
char *nuvashalauncher_data_get_root_directory (void);
char *nuvashalauncher_data_get_instances_directory (void);
char *nuvashalauncher_data_get_skins_directory (void);
char *nuvashalauncher_data_get_java_directory (void);
char *nuvashalauncher_data_get_minecraft_directory (void);
char *nuvashalauncher_data_get_portal_shortcuts_file (void);

gint64 nuvashalauncher_fs_directory_created_timestamp (const char *directory);

guint64 nuvashalauncher_fs_directory_size_recursive (const char *path, GCancellable *cancellable);

G_END_DECLS

#endif /* NUVASHALAUNCHER_FS_H */
