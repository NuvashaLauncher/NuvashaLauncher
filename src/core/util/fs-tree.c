/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Recursive tree operations. */
#define _GNU_SOURCE

#include "fs.h"
#include "task.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

/* Remove a tree relative to an already-open parent directory. All directory
 * traversal is descriptor-relative and uses O_NOFOLLOW, so a pathname race
 * cannot turn cleanup into a walk through a symlink. Errors are
 * best-effort here: callers use this helper for cleanup and do not expect a
 * missing path to make the original operation fail. */
#define REMOVE_TREE_MAX_DEPTH 128

static gboolean remove_tree_at (int parent_fd, const char *name, guint depth,
                                GCancellable *cancellable, GError **error);

static gboolean
unlink_tree_entry (int parent_fd, const char *name, int flags, GError **error)
{
  if (unlinkat (parent_fd, name, flags) == 0 || errno == ENOENT)
    return TRUE;
  int saved_errno = errno;
  g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
               flags == AT_REMOVEDIR ? "cannot remove directory \"%s\": %s" : "cannot remove \"%s\": %s",
               name, g_strerror (saved_errno));
  return FALSE;
}

static gboolean
remove_children (DIR *directory, const char *name, guint depth,
                 GCancellable *cancellable, GError **error)
{
  for (;;)
    {
      errno = 0;
      struct dirent *entry = readdir (directory);
      if (entry == NULL)
        break;

      if (g_str_equal (entry->d_name, ".") ||
          g_str_equal (entry->d_name, ".."))
        continue;

      if (!remove_tree_at (dirfd (directory), entry->d_name, depth + 1, cancellable, error))
        return FALSE;
    }
  if (errno == 0)
    return TRUE;
  int saved_errno = errno;
  g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
               "cannot read \"%s\": %s", name, g_strerror (saved_errno));
  return FALSE;
}

static gboolean
remove_tree_at (int parent_fd, const char *name, guint depth,
                GCancellable *cancellable, GError **error)
{
  struct stat info;
  int fd = -1;

  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return FALSE;

  if (depth > REMOVE_TREE_MAX_DEPTH)
    {
      g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_LOOP,
                           "directory tree exceeds maximum removal depth");
      return FALSE;
    }

  if (fstatat (parent_fd, name, &info, AT_SYMLINK_NOFOLLOW) != 0)
    {
      if (errno == ENOENT)
        return TRUE;
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot inspect \"%s\": %s", name, g_strerror (saved_errno));
      return FALSE;
    }

  if (!S_ISDIR (info.st_mode))
    return unlink_tree_entry (parent_fd, name, 0, error);

  fd = openat (parent_fd, name,
               O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      if (errno == ENOENT)
        return TRUE;
      int saved_errno = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot open \"%s\": %s", name, g_strerror (saved_errno));
      return FALSE;
    }

  DIR *directory = fdopendir (fd);
  if (!directory)
    {
      int saved_errno = errno;
      close (fd);
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                   "cannot read \"%s\": %s", name, g_strerror (saved_errno));
      return FALSE;
    }
  gboolean success = remove_children (directory, name, depth, cancellable, error);
  closedir (directory);
  if (!success)
    return FALSE;

  /* AT_REMOVEDIR never follows a symlink. If the directory name was replaced
   * while it was being cleaned, this fails rather than deleting a new tree. */
  return unlink_tree_entry (parent_fd, name, AT_REMOVEDIR, error);
}

static gboolean
remove_name_is_safe (const char *name)
{
  return name != NULL && *name != '\0' &&
         !g_str_equal (name, "/") &&
         !g_str_equal (name, ".") &&
         !g_str_equal (name, "..") &&
         strchr (name, '/') == NULL;
}

static gboolean
remove_tree_strict (const char *path, GCancellable *cancellable, GError **error)
{
  g_autofree char *parent = NULL;
  g_autofree char *name = NULL;
  int parent_fd = -1;
  gboolean result;

  if (path == NULL || !g_path_is_absolute (path))
    {
      g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                           "cannot remove a non-absolute path");
      return FALSE;
    }

  parent = g_path_get_dirname (path);
  name = g_path_get_basename (path);
  if (!remove_name_is_safe (name))
    {
      g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                           "cannot remove root or invalid directory path");
      return FALSE;
    }
  parent_fd = nuvashalauncher_fs_open_directory_nofollow (parent, error);
  if (parent_fd < 0)
    return FALSE;

  result = remove_tree_at (parent_fd, name, 0, cancellable, error);
  close (parent_fd);
  return result;
}

void
nuvashalauncher_fs_remove_tree (const char *path)
{
  g_autofree char *parent = NULL;
  g_autofree char *name = NULL;
  int parent_fd = -1;

  if (path == NULL || !g_path_is_absolute (path))
    return;

  parent = g_path_get_dirname (path);
  name = g_path_get_basename (path);
  if (!remove_name_is_safe (name))
    return;
  parent_fd = nuvashalauncher_fs_open_directory_nofollow (parent, NULL);
  if (parent_fd >= 0)
    {
      (void) remove_tree_at (parent_fd, name, 0, NULL, NULL);
      close (parent_fd);
    }
}

typedef struct {
  char *path;
  NuvashaLauncherTaskScope *scope;
} RemoveTreeData;

static void
remove_tree_data_free (RemoveTreeData *data)
{
  if (data->scope != NULL)
    nuvashalauncher_task_scope_unref (data->scope);
  g_free (data->path);
  g_free (data);
}

static void
remove_tree_thread (GTask *task G_GNUC_UNUSED,
                    gpointer source_object G_GNUC_UNUSED,
                    gpointer task_data, GCancellable *cancellable)
{
  RemoveTreeData *data = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&data->scope);

  if (nuvashalauncher_task_scope_return_error_if_cancelled (scope))
    return;

  g_autoptr (GError) error = NULL;

  if (!remove_tree_strict (data->path, cancellable, &error))
    {
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  if (!nuvashalauncher_task_scope_return_error_if_cancelled (scope))
    nuvashalauncher_task_scope_return_boolean (scope, TRUE);
}

NuvashaLauncherTaskScope *
nuvashalauncher_fs_remove_tree_async (const char *path, GAsyncReadyCallback callback,
                          gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  RemoveTreeData *data = g_new0 (RemoveTreeData, 1);

  data->path = g_strdup (path);
  data->scope = nuvashalauncher_task_scope_ref (scope);
  g_task_set_task_data (task, data,
                        (GDestroyNotify) remove_tree_data_free);
  nuvashalauncher_task_run_in_thread (task, remove_tree_thread);
  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_fs_remove_tree_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

typedef struct {
  GFile *source;
  GFile *destination;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherFsCopyFilter filter;
  gpointer filter_data;
  GDestroyNotify filter_destroy;
} CopyTreeData;

static void
copy_tree_data_free (CopyTreeData *data)
{
  if (data->scope != NULL)
    nuvashalauncher_task_scope_unref (data->scope);
  if (data->filter_destroy != NULL && data->filter_data != NULL)
    data->filter_destroy (data->filter_data);
  g_clear_object (&data->source);
  g_clear_object (&data->destination);
  g_free (data);
}

static gboolean
symlink_target_is_safe (const char *target)
{
  g_auto (GStrv) parts = NULL;

  if (target == NULL || *target == '\0' || g_path_is_absolute (target) ||
      strchr (target, '\\') != NULL)
    return FALSE;

  parts = g_strsplit (target, "/", -1);
  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (g_str_equal (parts[i], ".."))
        return FALSE;
    }

  return TRUE;
}

#define COPY_TREE_MAX_DEPTH 128

static gboolean
ensure_copy_directory (GFile *destination, GCancellable *cancellable, GError **error)
{
  g_autoptr (GError) local_error = NULL;
  if (!g_file_make_directory (destination, cancellable, &local_error))
    {
      if (!g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_EXISTS))
        {
          g_propagate_error (error, g_steal_pointer (&local_error));
          return FALSE;
        }
      g_clear_error (&local_error);
      if (g_file_query_file_type (destination,
                                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                  cancellable) != G_FILE_TYPE_DIRECTORY)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                               "destination exists and is not a directory");
          return FALSE;
        }
    }
  return TRUE;
}

static gboolean
copy_leaf (GFile *source, GFile *destination, GFileInfo *info, GHashTable *replaceable,
           GCancellable *cancellable, GError **error)
{
  GFileType type = g_file_info_get_file_type (info);
  if (type == G_FILE_TYPE_SYMBOLIC_LINK)
    {
      const char *target = g_file_info_get_symlink_target (info);
      g_autofree char *destination_path = g_file_get_path (destination);

      if (!symlink_target_is_safe (target) || destination_path == NULL)
        {
          g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                               "cannot copy unsafe symlink target");
          return FALSE;
        }
      if (symlink (target, destination_path) != 0)
        {
          int saved_errno = errno;
          g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                       "cannot copy symlink: %s", g_strerror (saved_errno));
          return FALSE;
        }
      return TRUE;
    }

  if (type != G_FILE_TYPE_REGULAR)
    {
      g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                           "cannot copy special file");
      return FALSE;
    }

  const char *src_path = g_file_peek_path (source);
  const char *dst_path = g_file_peek_path (destination);
  if (src_path != NULL && dst_path != NULL
      && nuvashalauncher_fs_try_clone_path (src_path, dst_path, TRUE))
    return TRUE;

  GFileCopyFlags flags = G_FILE_COPY_NOFOLLOW_SYMLINKS;
  if (replaceable != NULL && g_hash_table_contains (replaceable, destination) &&
      g_file_query_file_type (destination, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                              cancellable) == G_FILE_TYPE_REGULAR)
    flags |= G_FILE_COPY_OVERWRITE;
  return nuvashalauncher_fs_copy_file (source, destination, flags, cancellable, error);
}

static gboolean
copy_tree_depth (GFile *source, GFile *destination, GFileInfo *known_info,
                 guint depth, GHashTable *replaceable, NuvashaLauncherFsCopyFilter filter,
                 gpointer filter_data, GCancellable *cancellable, GError **error)
{
  g_autoptr (GFileInfo) info = NULL;
  GFileType type;

  if (depth > COPY_TREE_MAX_DEPTH)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS,
                           "directory copy exceeded maximum depth");
      return FALSE;
    }

  if (g_cancellable_set_error_if_cancelled (cancellable, error))
    return FALSE;

  if (g_file_equal (source, destination) || g_file_has_prefix (destination, source))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                           "cannot copy a directory into itself");
      return FALSE;
    }

  if (known_info != NULL)
    info = g_object_ref (known_info);
  else
    info = g_file_query_info (source,
                              G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                              G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET,
                              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                              cancellable, error);
  if (info == NULL)
    return FALSE;

  type = g_file_info_get_file_type (info);
  if (type == G_FILE_TYPE_DIRECTORY)
    {
      g_autoptr (GFileEnumerator) enumerator = NULL;
      GFileInfo *child_info = NULL;

      if (!ensure_copy_directory (destination, cancellable, error))
        return FALSE;

      enumerator = g_file_enumerate_children (
        source, G_FILE_ATTRIBUTE_STANDARD_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, error);
      if (enumerator == NULL)
        return FALSE;

      while (g_file_enumerator_iterate (enumerator, &child_info, NULL, cancellable, error))
        {
          if (child_info == NULL)
            return TRUE;
          const char *child_name = g_file_info_get_name (child_info);
          if (filter != NULL && !filter (child_name, depth, filter_data))
            continue;
          g_autoptr (GFile) child_source = g_file_get_child (source, child_name);
          g_autoptr (GFile) child_destination = g_file_get_child (destination, child_name);

          if (!copy_tree_depth (child_source, child_destination, child_info,
                                depth + 1, replaceable, filter, filter_data, cancellable, error))
            return FALSE;
        }
      return FALSE;
    }

  return copy_leaf (source, destination, info, replaceable, cancellable, error);
}

gboolean
nuvashalauncher_fs_merge_owned_files (GFile *source, GFile *destination,
                                              GPtrArray *owned_paths, GError **error)
{
  g_autoptr (GHashTable) owned = g_hash_table_new_full (g_file_hash, (GEqualFunc) g_file_equal,
                                                       g_object_unref, NULL);
  for (guint i = 0; owned_paths != NULL && i < owned_paths->len; i++)
    g_hash_table_add (owned, g_file_resolve_relative_path (destination,
                                                          g_ptr_array_index (owned_paths, i)));
  return copy_tree_depth (source, destination, NULL, 0, owned, NULL, NULL, NULL, error);
}

gboolean
nuvashalauncher_fs_copy_tree (GFile *source, GFile *destination, GCancellable *cancellable,
                              GError **error)
{
  g_return_val_if_fail (G_IS_FILE (source), FALSE);
  g_return_val_if_fail (G_IS_FILE (destination), FALSE);

  return copy_tree_depth (source, destination, NULL, 0, NULL, NULL, NULL, cancellable, error);
}

static void
copy_tree_thread (GTask *task G_GNUC_UNUSED,
                   gpointer source_object G_GNUC_UNUSED,
                  gpointer task_data, GCancellable *cancellable)
{
  CopyTreeData *data = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&data->scope);
  g_autoptr (GError) error = NULL;

  if (copy_tree_depth (data->source, data->destination, NULL, 0, NULL,
                       data->filter, data->filter_data, cancellable, &error))
    nuvashalauncher_task_scope_return_boolean (scope, TRUE);
  else
    nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
}

NuvashaLauncherTaskScope *
nuvashalauncher_fs_copy_tree_filtered_async (GFile *source, GFile *destination,
                                             NuvashaLauncherFsCopyFilter filter,
                                             gpointer filter_data,
                                             GDestroyNotify filter_destroy,
                                             GAsyncReadyCallback callback,
                                             gpointer user_data)
{
  g_return_val_if_fail (G_IS_FILE (source), NULL);
  g_return_val_if_fail (G_IS_FILE (destination), NULL);

  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  CopyTreeData *data = g_new0 (CopyTreeData, 1);

  data->source = g_object_ref (source);
  data->destination = g_object_ref (destination);
  data->scope = nuvashalauncher_task_scope_ref (scope);
  data->filter = filter;
  data->filter_data = filter_data;
  data->filter_destroy = filter_destroy;
  g_task_set_task_data (task, data, (GDestroyNotify) copy_tree_data_free);
  nuvashalauncher_task_run_in_thread (task, copy_tree_thread);
  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_fs_copy_tree_async (GFile *source, GFile *destination,
                        GAsyncReadyCallback callback, gpointer user_data)
{
  return nuvashalauncher_fs_copy_tree_filtered_async (
    source, destination, NULL, NULL, NULL, callback, user_data);
}

gboolean
nuvashalauncher_fs_copy_tree_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

gint64
nuvashalauncher_fs_directory_created_timestamp (const char *directory)
{
  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GFileInfo) info = g_file_query_info (
    file, G_FILE_ATTRIBUTE_TIME_CREATED "," G_FILE_ATTRIBUTE_TIME_MODIFIED,
    G_FILE_QUERY_INFO_NONE, NULL, NULL);
  guint64 ts = 0;

  if (info == NULL)
    return 0;

  if (g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_TIME_CREATED))
    ts = g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_CREATED);
  if (ts == 0 && g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_TIME_MODIFIED))
    ts = g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED);

  return (gint64) ts;
}

guint64
nuvashalauncher_fs_directory_size_recursive (const char *path, GCancellable *cancellable)
{
  g_autoptr (GDir) dir = NULL;
  const char *entry = NULL;
  guint64 total = 0;

  if (g_cancellable_is_cancelled (cancellable))
    return 0;

  dir = g_dir_open (path, 0, NULL);
  if (dir == NULL)
    return 0;

  while ((entry = g_dir_read_name (dir)) != NULL)
    {
      GStatBuf st;

      if (g_cancellable_is_cancelled (cancellable))
        return total;

      g_autofree char *full = g_build_filename (path, entry, NULL);
      if (g_lstat (full, &st) != 0)
        continue;

      if (S_ISDIR (st.st_mode))
        total += nuvashalauncher_fs_directory_size_recursive (full, cancellable);
      else if (st.st_size > 0)
        total += (guint64) st.st_size;
    }

  return total;
}
