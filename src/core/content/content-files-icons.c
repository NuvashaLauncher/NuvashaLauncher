/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Local icon extraction, image-signature validation, and caching for
 * installed mods, resource packs, and datapacks. */

#include "content-files-private.h"
#include "util/fs.h"
#include "util/task-private.h"

#include <string.h>

char *
nuvashalauncher_content_local_icon_cache_path (const char *key, char **out_directory)
{
  g_autofree char *directory = g_build_filename (
    g_get_user_cache_dir (), "nuvashalauncher", "icons", "local", NULL);
  g_autofree char *digest = g_compute_checksum_for_string (
    G_CHECKSUM_SHA256, key != NULL ? key : "", -1);
  g_autofree char *name = g_strconcat (digest, ".png", NULL);
  char *path = g_build_filename (directory, name, NULL);

  if (out_directory != NULL)
    *out_directory = g_steal_pointer (&directory);
  return path;
}

static gboolean
looks_like_image_data (const guint8 *data, gsize len)
{
  if (data == NULL || len < 8)
    return FALSE;

  /* PNG */
  if (memcmp (data, "\x89PNG\r\n\x1a\n", 8) == 0)
    return TRUE;
  /* JPEG */
  if (data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff)
    return TRUE;
  /* GIF */
  if (memcmp (data, "GIF87a", 6) == 0 || memcmp (data, "GIF89a", 6) == 0)
    return TRUE;
  /* WebP */
  if (len >= 12 && memcmp (data, "RIFF", 4) == 0 && memcmp (data + 8, "WEBP", 4) == 0)
    return TRUE;

  return FALSE;
}

gboolean
nuvashalauncher_content_write_cached_local_icon (const char   *sha1,
                                                 const guint8 *data,
                                                 gsize         len,
                                                 char        **out_path,
                                                 GError      **error)
{
  g_autofree char *directory = NULL;
  g_autofree char *path = nuvashalauncher_content_local_icon_cache_path (sha1, &directory);

  if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
    {
      *out_path = g_steal_pointer (&path);
      return TRUE;
    }

  if (!looks_like_image_data (data, len))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the local icon is not a recognized image");
      return FALSE;
    }

  if (!nuvashalauncher_fs_make_directory (directory, 0755, error))
    return FALSE;

  if (!g_file_set_contents_full (path, (const char *) data, (gssize) len,
                                 G_FILE_SET_CONTENTS_NONE, 0644, error))
    return FALSE;

  *out_path = g_steal_pointer (&path);
  return TRUE;
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  char *archive_path;
  char *member;
  char *sha1;
} LocalIconExtract;

static void
local_icon_extract_free (LocalIconExtract *extract)
{
  if (extract->scope != NULL)
    nuvashalauncher_task_scope_unref (extract->scope);
  g_free (extract->archive_path);
  g_free (extract->member);
  g_free (extract->sha1);
  g_free (extract);
}

static void
local_icon_extract_thread (GTask *task G_GNUC_UNUSED,
                           gpointer source_object G_GNUC_UNUSED,
                           gpointer task_data,
                           GCancellable *cancellable)
{
  LocalIconExtract *extract = task_data;
  g_autoptr (NuvashaLauncherTaskScope) scope = g_steal_pointer (&extract->scope);
  g_autoptr (GByteArray) icon = NULL;
  g_autofree char *cached_path = NULL;
  g_autofree char *path = NULL;
  g_autoptr (GError) error = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      nuvashalauncher_task_scope_return_error (scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled"));
      return;
    }

  cached_path = nuvashalauncher_content_local_icon_cache_path (extract->sha1, NULL);
  if (g_file_test (cached_path, G_FILE_TEST_IS_REGULAR))
    {
      nuvashalauncher_task_scope_return_pointer (scope, g_steal_pointer (&cached_path), g_free);
      return;
    }

  nuvashalauncher_content_read_archive_members (
    extract->archive_path, (const char * const *) &extract->member,
    1, TRUE, &icon);
  if (icon == NULL)
    {
      nuvashalauncher_task_scope_return_error (scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                             "the local icon was not found"));
      return;
    }

  if (!nuvashalauncher_content_write_cached_local_icon (
        extract->sha1, icon->data, icon->len, &path, &error))
    {
      if (error == NULL)
        error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                     "the local icon could not be scaled");
      nuvashalauncher_task_scope_return_error (scope, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_task_scope_return_pointer (scope, g_steal_pointer (&path), g_free);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_load_local_icon_async (NuvashaLauncherContentFile *file,
                                               GAsyncReadyCallback         callback,
                                               gpointer                    user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  LocalIconExtract *extract = NULL;

  g_return_val_if_fail (file != NULL, NULL);

  if (file->local_icon_member == NULL || file->sha1 == NULL)
    {
      nuvashalauncher_task_scope_return_pointer_deferred (scope, NULL, NULL);
      return g_steal_pointer (&scope);
    }

  extract = g_new0 (LocalIconExtract, 1);
  extract->scope = nuvashalauncher_task_scope_ref (scope);
  extract->archive_path = g_strdup (file->path);
  extract->member = g_strdup (file->local_icon_member);
  extract->sha1 = g_strdup (file->sha1);
  g_task_set_task_data (nuvashalauncher_task_scope_task (scope), extract,
                        (GDestroyNotify) local_icon_extract_free);
  g_task_run_in_thread (nuvashalauncher_task_scope_task (scope), local_icon_extract_thread);

  return g_steal_pointer (&scope);
}

char *
nuvashalauncher_content_load_local_icon_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}
