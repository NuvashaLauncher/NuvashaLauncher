/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "java-download-private.h"
#include "java-private.h"
#include "util/fs.h"
#include "util/json.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <unistd.h>

typedef struct {
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherDownloadService *service;
  NuvashaLauncherDownloadProgressFunc progress;
  gpointer data;
  char *manifest;
  char *root;
  JsonParser *parser;
  GPtrArray *files;
  GHashTable *links;
  guint next;
  guint active;
  goffset total;
  goffset received;
  GError *error;
} Runtime;

typedef struct {
  Runtime *runtime;
  const char *path;
  const char *url;
  const char *hash;
  goffset size;
  goffset received;
  gboolean executable;
} RuntimeFile;

static void dispatch_files (Runtime *runtime);

/* Only allow leading parent steps, bounded by the link's own depth.
 * All parent directories are created before any links are installed. */
static gboolean
valid_target (const char *path, const char *target)
{
  if (!target)
    return FALSE;
  while (g_str_has_prefix (target, "../"))
    {
      path = strchr (path, '/');
      if (!path)
        return FALSE;
      path++;
      target += 3;
    }
  return nuvashalauncher_fs_relative_path_is_safe (target);
}

static gboolean
prepare_files (Runtime *runtime)
{
  JsonObject *root = nuvashalauncher_json_object_of (json_parser_get_root (runtime->parser));
  JsonObject *files = nuvashalauncher_json_object_get_object (root, "files");
  if (!files || json_object_get_size (files) > JAVA_DOWNLOAD_MAX_ENTRIES)
    return FALSE;

  JsonObjectIter iter;
  const char *path;
  JsonNode *node;
  gboolean has_java = FALSE;
  json_object_iter_init (&iter, files);
  while (json_object_iter_next (&iter, &path, &node))
    {
      JsonObject *item = nuvashalauncher_json_object_of (node);
      const char *type = nuvashalauncher_json_object_get_string (item, "type");
      if (!type || !nuvashalauncher_fs_relative_path_is_safe (path))
        return FALSE;

      g_autofree char *dest = g_build_filename (runtime->root, path, NULL);
      g_autofree char *parent = g_path_get_dirname (dest);
      if (!nuvashalauncher_fs_make_directory (
            g_str_equal (type, "directory") ? dest : parent, 0755, &runtime->error))
        return FALSE;

      if (g_str_equal (type, "directory"))
        continue;
      if (g_str_equal (type, "link"))
        {
          const char *target = nuvashalauncher_json_object_get_string (item, "target");
          if (!valid_target (path, target))
            return FALSE;
          g_hash_table_insert (runtime->links, g_steal_pointer (&dest), (gpointer) target);
          continue;
        }
      if (!g_str_equal (type, "file"))
        return FALSE;

      JsonObject *downloads = nuvashalauncher_json_object_get_object (item, "downloads");
      JsonObject *raw = nuvashalauncher_json_object_get_object (downloads, "raw");
      const char *url = nuvashalauncher_json_object_get_string (raw, "url");
      const char *hash = nuvashalauncher_json_object_get_string (raw, "sha1");
      gint64 size = nuvashalauncher_json_object_get_int (raw, "size", -1);
      if (!url || !g_str_has_prefix (url, "https://piston-data.mojang.com/v1/objects/") ||
          !java_mojang_valid_sha1 (hash) || size < 0 ||
          (guint64) size > JAVA_DOWNLOAD_MAX_UNPACKED_SIZE - runtime->total)
        return FALSE;

      RuntimeFile *file = g_new0 (RuntimeFile, 1);
      file->runtime = runtime;
      file->path = path;
      file->url = url;
      file->hash = hash;
      file->size = size;
      file->executable = nuvashalauncher_json_object_get_boolean (item, "executable", FALSE);
      if (file->executable && g_str_equal (path, JAVA_EXECUTABLE_PATH))
        has_java = TRUE;
      runtime->total += size;
      g_ptr_array_add (runtime->files, file);
    }
  return has_java;
}

static void
report_progress (goffset bytes, goffset total G_GNUC_UNUSED, gpointer data)
{
  RuntimeFile *file = data;
  Runtime *runtime = file->runtime;
  runtime->received += bytes - file->received;
  file->received = bytes;
  if (runtime->progress && !runtime->error)
    runtime->progress (runtime->received, runtime->total, runtime->data);
}

static void
file_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  RuntimeFile *file = data;
  Runtime *runtime = file->runtime;
  g_autoptr (GError) error = NULL;
  if (nuvashalauncher_download_file_finish (result, &error))
    {
      g_autofree char *dest = g_build_filename (runtime->root, file->path, NULL);
      GStatBuf st;
      if (g_stat (dest, &st) != 0 || st.st_size != file->size)
        g_set_error (&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Invalid size for %s", file->path);
      else if (g_chmod (dest, file->executable ? 0755 : 0644) != 0)
        g_set_error (&error, G_IO_ERROR, g_io_error_from_errno (errno),
                     "Cannot set permissions for %s: %s", file->path, g_strerror (errno));
      else
        report_progress (file->size, file->size, file);
    }
  if (!runtime->error)
    runtime->error = g_steal_pointer (&error);
  runtime->active--;
  dispatch_files (runtime);
}

static void
dispatch_files (Runtime *runtime)
{
  GCancellable *cancel = nuvashalauncher_task_scope_get_cancellable (runtime->scope);
  while (!runtime->error && !g_cancellable_is_cancelled (cancel) &&
         runtime->active < 8 && runtime->next < runtime->files->len)
    {
      RuntimeFile *file = g_ptr_array_index (runtime->files, runtime->next++);
      g_autofree char *dest = g_build_filename (runtime->root, file->path, NULL);
      runtime->active++;
      NuvashaLauncherTaskScope *child = nuvashalauncher_download_file_limited_async (
        runtime->service, file->url, dest, file->hash, G_CHECKSUM_SHA1, file->size,
        report_progress, file_ready, file);
      nuvashalauncher_task_scope_release_when_done (child, cancel);
    }
  if (runtime->active)
    return;

  /* No more file writes after this point, even on partial failure. */
  GHashTableIter iter;
  gpointer dest, target;
  g_hash_table_iter_init (&iter, runtime->links);
  while (!runtime->error && !g_cancellable_is_cancelled (cancel) &&
         g_hash_table_iter_next (&iter, &dest, &target))
    if (symlink (target, dest) != 0)
      g_set_error (&runtime->error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "Cannot create Java runtime link: %s", g_strerror (errno));

  if (runtime->error)
    nuvashalauncher_task_scope_return_error (runtime->scope, runtime->error);
  else if (!nuvashalauncher_task_scope_return_error_if_cancelled (runtime->scope))
    nuvashalauncher_task_scope_return_boolean (runtime->scope, TRUE);
  nuvashalauncher_task_scope_unref (runtime->scope);
  nuvashalauncher_download_service_unref (runtime->service);
  g_hash_table_unref (runtime->links);
  g_ptr_array_unref (runtime->files);
  g_object_unref (runtime->parser);
  g_free (runtime->root);
  g_free (runtime->manifest);
  g_free (runtime);
}

static void
manifest_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  Runtime *runtime = data;
  if (nuvashalauncher_download_file_finish (result, &runtime->error) &&
      json_parser_load_from_file (runtime->parser, runtime->manifest, &runtime->error) &&
      !prepare_files (runtime) && !runtime->error)
    g_set_error_literal (&runtime->error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                         NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT, "Invalid Mojang Java manifest");
  dispatch_files (runtime);
}

NuvashaLauncherTaskScope *
java_mojang_download_async (NuvashaLauncherDownloadService *service,
                            const NuvashaLauncherJavaRelease *release,
                            const char *dir, NuvashaLauncherDownloadProgressFunc progress,
                            GAsyncReadyCallback callback, gpointer user_data)
{
  NuvashaLauncherTaskScope *scope = nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  Runtime *runtime = g_new0 (Runtime, 1);
  runtime->scope = nuvashalauncher_task_scope_ref (scope);
  runtime->service = nuvashalauncher_download_service_ref (service);
  runtime->progress = progress;
  runtime->data = user_data;
  runtime->manifest = g_build_filename (dir, "manifest.json", NULL);
  runtime->root = g_build_filename (dir, "runtime", NULL);
  runtime->parser = json_parser_new ();
  runtime->files = g_ptr_array_new_with_free_func (g_free);
  runtime->links = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  NuvashaLauncherTaskScope *child = nuvashalauncher_download_file_limited_async (
    service, release->download_url, runtime->manifest, release->manifest_sha1,
    G_CHECKSUM_SHA1, 16 * 1024 * 1024, NULL, manifest_ready, runtime);
  nuvashalauncher_task_scope_release_when_done (
    child, nuvashalauncher_task_scope_get_cancellable (scope));
  return scope;
}
