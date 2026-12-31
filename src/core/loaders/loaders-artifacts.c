/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Loader artifact queueing and transfer execution. */
#define _GNU_SOURCE

#include "util/json.h"
#include "util/task.h"
#include "loaders-private.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/fs.h"
#include "minecraft/minecraft-resolve.h"

#include <json-glib/json-glib.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------- *
 * The files an install needs
 * ---------------------------------------------------------- */

void
queue_file (InstallRequest *request, InstallFileKind kind, const char *url,
            const char *entry, const char *path, const char *sha1,
            gboolean optional)
{
  InstallFile *file = g_new0 (InstallFile, 1);

  file->kind = kind;
  file->url = g_strdup (url);
  file->entry = g_strdup (entry);
  file->path = g_strdup (path);
  file->sha1 = sha1 && *sha1 ? g_strdup (sha1) : NULL;
  file->optional = optional;

  g_ptr_array_add (request->pending, file);
  request->total++;
}

/* Where the artifact @coordinate of the maven of the loader belongs. NULL
 * when the coordinates make no path, which the caller refuses. */
char *
artifact_path (InstallRequest *request, const char *coordinate)
{
  g_autofree char *relative = NULL;

  relative = nuvashalauncher_resolve_maven_path (coordinate);

  if (relative == NULL)
    return NULL;

  return g_build_filename (request->libraries_dir, relative, NULL);
}

static JsonObject *
find_profile_library_artifact (InstallRequest *request, const char *coordinate)
{
  if (request->profile_libraries == NULL)
    {
      JsonArray *libs = nuvashalauncher_json_object_get_array (install_profile (request), "libraries");
      if (!libs)
        return NULL;

      request->profile_libraries = g_hash_table_new (g_str_hash, g_str_equal);
      for (guint i = 0; i < json_array_get_length (libs); i++)
        {
          JsonObject *obj = nuvashalauncher_json_object_of (json_array_get_element (libs, i));
          const char *lib_name = nuvashalauncher_json_object_get_string (obj, "name");
          if (lib_name != NULL && !g_hash_table_contains (request->profile_libraries, lib_name))
            g_hash_table_insert (request->profile_libraries, (gpointer) lib_name, obj);
        }
    }

  JsonObject *obj = g_hash_table_lookup (request->profile_libraries, coordinate);
  JsonObject *downloads = nuvashalauncher_json_object_get_object (obj, "downloads");
  return nuvashalauncher_json_object_get_object (downloads, "artifact");
}

/* Queue the artifact named by @coordinate from install_profile.json's
 * libraries metadata (with SHA-1 verification or bundled maven/ unpack),
 * falling back to the loader's Maven repository.
 *
 * @optional marks processor outputs that may not exist in Maven. */
void
queue_artifact (InstallRequest *request, const char *coordinate,
                gboolean optional)
{
  const char *maven = NULL;
  g_autofree char *relative = NULL;
  g_autofree char *path = NULL;
  g_autofree char *url = NULL;

  maven = loader_maven (request->loader);

  if (maven == NULL)
    return;

  relative = nuvashalauncher_resolve_maven_path (coordinate);

  if (relative == NULL)
    return;

  path = g_build_filename (request->libraries_dir, relative, NULL);

  JsonObject *artifact = find_profile_library_artifact (request, coordinate);
  const char *profile_url = nuvashalauncher_json_object_get_string (artifact, "url");
  const char *profile_sha1 = nuvashalauncher_json_object_get_string (artifact, "sha1");

  if (profile_sha1 == NULL || *profile_sha1 == '\0')
    {
      GStatBuf info;

      /* This pathname becomes a Java classpath entry. Do not treat a planted
       * symlink as an already fetched artifact. */
      if (g_lstat (path, &info) == 0 && S_ISREG (info.st_mode))
        {
          int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
          if (fd >= 0)
            {
              close (fd);
              return;
            }
        }
    }

  for (guint i = 0; i < request->pending->len; i++)
    {
      InstallFile *existing = g_ptr_array_index (request->pending, i);
      if (g_str_equal (existing->path, path))
        {
          /* A required classpath entry overrides an optional processor output. */
          existing->optional = existing->optional && optional;
          return;
        }
    }

  if (profile_url != NULL && *profile_url == '\0')
    {
      g_autofree char *maven_entry = g_strconcat ("maven/", relative, NULL);
      queue_file (request, FILE_UNPACK, NULL, maven_entry, path, profile_sha1, optional);
      return;
    }

  if (profile_url != NULL)
    url = g_strdup (profile_url);
  else
    url = g_strconcat (maven, "/", relative, NULL);

  queue_file (request, FILE_FETCH, url, NULL, path, profile_sha1, optional);
}

/* The file @entry of the installer jar, such as the patch the processors
 * apply, written out where the processors can find it. */
void
queue_unpacked (InstallRequest *request, const char *entry)
{
  g_autofree char *path = NULL;

  if (entry == NULL || *entry == '\0')
    return;

  /* The profile writes the paths inside its own jar with a leading
     slash, and this is what an entry has to look like to be one. */
  while (*entry == '/')
    entry++;

  if (*entry == '\0' || strstr (entry, "..") != NULL ||
      !nuvashalauncher_resolve_entry_name_is_safe (entry))
    return;

  path = g_build_filename (request->root, entry, NULL);

  {
    GStatBuf info;
    if (g_lstat (path, &info) == 0 && S_ISREG (info.st_mode))
      return;
  }

  queue_file (request, FILE_UNPACK, NULL, entry, path, NULL, FALSE);
}


#define LOADER_ARTIFACT_CONCURRENCY 16

typedef struct
{
  InstallRequest *request;
  GCancellable *outer_cancellable;
  GCancellable *children_cancellable;
  gulong cancel_handler;
  guint in_flight;
  GError *error;
} ArtifactBatch;

typedef struct
{
  ArtifactBatch *batch;
  InstallFile *file;
} ArtifactOp;

static void batch_dispatch (ArtifactBatch *batch);

static void
artifact_batch_free (ArtifactBatch *batch)
{
  if (batch == NULL)
    return;

  if (batch->cancel_handler != 0 && batch->outer_cancellable != NULL)
    g_cancellable_disconnect (batch->outer_cancellable, batch->cancel_handler);
  g_clear_object (&batch->outer_cancellable);
  g_clear_object (&batch->children_cancellable);
  g_clear_error (&batch->error);
  g_free (batch);
}

static void
on_batch_outer_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                          gpointer user_data)
{
  GCancellable *children = user_data;

  g_cancellable_cancel (children);
}

static void
finish_artifact_batch_if_idle (ArtifactBatch *batch)
{
  InstallRequest *request = batch->request;
  if (batch->in_flight == 0 &&
      (batch->error != NULL || request->pending->len == 0))
    {
      GError *err = g_steal_pointer (&batch->error);

      artifact_batch_free (batch);
      if (err != NULL)
        install_failed (request, err);
      else
        install_step_done (request);
    }
}

static void
complete_artifacts (ArtifactBatch *batch, guint count, GError *error)
{
  batch->in_flight--;
  if (error && !batch->error)
    {
      batch->error = g_steal_pointer (&error);
      g_cancellable_cancel (batch->children_cancellable);
    }
  g_clear_error (&error);
  if (!batch->error)
    {
      batch->request->done += count;
      report_progress (batch->request);
    }
  batch_dispatch (batch);
}

static void
file_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autofree ArtifactOp *op = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error) && op->file->optional &&
      g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR, NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP))
    g_clear_error (&error);

  install_file_free (op->file);
  complete_artifacts (op->batch, 1, g_steal_pointer (&error));
}

static gboolean
write_bundled_artifact (InstallFile *file, GBytes *bytes, GError **error)
{
  if (file->sha1 != NULL)
    {
      g_autofree char *actual = g_compute_checksum_for_bytes (G_CHECKSUM_SHA1, bytes);
      if (g_ascii_strcasecmp (actual, file->sha1) != 0)
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                       NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
                       "bundled artifact '%s' failed SHA-1 verification",
                       file->entry);
          return FALSE;
        }
    }
  gsize size;
  const void *data = g_bytes_get_data (bytes, &size);
  return nuvashalauncher_loader_write_install_file (file->path, data, size, error);
}

typedef struct {
  ArtifactBatch *batch;
  GPtrArray *files;
} UnpackBatchOp;

static void
unpack_batch_op_free (gpointer data)
{
  UnpackBatchOp *op = data;
  g_ptr_array_unref (op->files);
  g_free (op);
}

static void
unpack_batch_worker_thread (GTask        *task,
                            gpointer      source_object G_GNUC_UNUSED,
                            gpointer      task_data,
                            GCancellable *cancellable)
{
  UnpackBatchOp *op = task_data;
  g_autoptr (GPtrArray) entry_names = g_ptr_array_new ();
  g_autoptr (GHashTable) entries = NULL;
  GError *error = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  for (guint i = 0; i < op->files->len; i++)
    {
      InstallFile *file = g_ptr_array_index (op->files, i);
      g_ptr_array_add (entry_names, file->entry);
    }

  entries = nuvashalauncher_loader_read_zip_entries (op->batch->request->installer, entry_names, &error);
  if (entries == NULL)
    {
      g_task_return_error (task, error);
      return;
    }

  for (guint i = 0; i < op->files->len; i++)
    {
      InstallFile *file = g_ptr_array_index (op->files, i);
      GBytes *bytes = g_hash_table_lookup (entries, file->entry);
      if (g_cancellable_is_cancelled (cancellable))
        {
          g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                   "cancelled");
          return;
        }

      if (!write_bundled_artifact (file, bytes, &error))
        {
          g_task_return_error (task, error);
          return;
        }
    }

  g_task_return_boolean (task, TRUE);
}

static void
unpack_batch_ready (GObject      *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  UnpackBatchOp *op = user_data;
  g_autoptr (GError) error = NULL;
  g_task_propagate_boolean (G_TASK (result), &error);
  complete_artifacts (op->batch, op->files->len, g_steal_pointer (&error));
}

static void
batch_dispatch (ArtifactBatch *batch)
{
  InstallRequest *request = batch->request;

  while (batch->error == NULL &&
         request->pending->len > 0 &&
         batch->in_flight < LOADER_ARTIFACT_CONCURRENCY)
    {
      InstallFile *file = g_ptr_array_steal_index (request->pending,
                                                   request->pending->len - 1);
      g_autofree char *directory = g_path_get_dirname (file->path);
      g_autoptr (GError) error = NULL;

      if (!nuvashalauncher_loader_ensure_directory (directory, &error))
        {
          install_file_free (file);
          batch->error = g_steal_pointer (&error);
          g_cancellable_cancel (batch->children_cancellable);
          break;
        }

      ArtifactOp *op = g_new0 (ArtifactOp, 1);
      op->batch = batch;
      op->file = file;
      batch->in_flight++;

      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (), file->url, file->path,
          file->sha1, file->sha1 != NULL ? G_CHECKSUM_SHA1 : G_CHECKSUM_MD5,
          NULL, file_ready, op),
        batch->children_cancellable);
    }

  finish_artifact_batch_if_idle (batch);
}

void
drain_pending (InstallRequest *request)
{
  ArtifactBatch *batch;

  if (request->pending->len == 0)
    {
      install_step_done (request);
      return;
    }

  batch = g_new0 (ArtifactBatch, 1);
  batch->request = request;
  batch->outer_cancellable = g_object_ref (nuvashalauncher_task_scope_get_cancellable (request->scope));
  batch->children_cancellable = g_cancellable_new ();
  batch->cancel_handler = g_cancellable_connect (
    batch->outer_cancellable, G_CALLBACK (on_batch_outer_cancelled),
    g_object_ref (batch->children_cancellable), g_object_unref);

  /* Read all bundled entries in one archive pass, including a single entry. */
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (install_file_free);
  for (guint i = request->pending->len; i > 0; i--)
    {
      InstallFile *file = g_ptr_array_index (request->pending, i - 1);
      if (file->kind != FILE_UNPACK)
        continue;

      g_autofree char *directory = g_path_get_dirname (file->path);
      if (!nuvashalauncher_loader_ensure_directory (directory, &batch->error))
        {
          finish_artifact_batch_if_idle (batch);
          return;
        }
      g_ptr_array_add (files, g_ptr_array_steal_index (request->pending, i - 1));
    }

  if (files->len)
    {
      gboolean multiple = files->len > 1;
      UnpackBatchOp *op = g_new0 (UnpackBatchOp, 1);
      op->batch = batch;
      op->files = g_steal_pointer (&files);
      batch->in_flight++;
      nuvashalauncher_task_scope_run_worker (
        nuvashalauncher_task_scope_new (NULL, batch->children_cancellable, unpack_batch_ready, op),
        unpack_batch_worker_thread, op, unpack_batch_op_free);
      if (multiple)
        return;
    }

  batch_dispatch (batch);
}
