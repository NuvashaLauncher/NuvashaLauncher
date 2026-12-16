/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Loader artifact queueing and transfer execution. */
#define _GNU_SOURCE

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
  file->sha1 = g_strdup (sha1);
  file->optional = optional;

  g_ptr_array_add (request->pending, file);
}

/* Where the artifact @coordinate of the maven of the loader belongs. NULL
 * when the coordinates make no path, which the caller refuses. */
char *
artifact_path (InstallRequest *request, const char *coordinate)
{
  g_autofree char *relative = NULL;

  relative = nuvashalauncher_resolve_maven_path (coordinate);

  if (relative == NULL || !nuvashalauncher_resolve_entry_name_is_safe (relative))
    return NULL;

  return g_build_filename (request->libraries_dir, relative, NULL);
}

static gboolean
find_profile_library_artifact (InstallRequest *request,
                               const char     *coordinate,
                               const char    **out_url,
                               const char    **out_sha1,
                               gboolean       *out_found)
{
  JsonObject *profile = install_profile (request);
  JsonNode *libs_node = NULL;
  JsonArray *libs = NULL;

  *out_url = NULL;
  *out_sha1 = NULL;
  *out_found = FALSE;

  if (profile == NULL || !json_object_has_member (profile, "libraries"))
    return FALSE;

  libs_node = json_object_get_member (profile, "libraries");
  if (libs_node == NULL || !JSON_NODE_HOLDS_ARRAY (libs_node))
    return FALSE;

  if (request->profile_libraries == NULL)
    {
      request->profile_libraries = g_hash_table_new (g_str_hash, g_str_equal);
      libs = json_node_get_array (libs_node);
      for (guint i = 0; i < json_array_get_length (libs); i++)
        {
          JsonNode *item = json_array_get_element (libs, i);
          if (item == NULL || !JSON_NODE_HOLDS_OBJECT (item))
            continue;
          JsonObject *obj = json_node_get_object (item);
          if (!json_object_has_member (obj, "name"))
            continue;
          JsonNode *name_node = json_object_get_member (obj, "name");
          if (name_node == NULL || !JSON_NODE_HOLDS_VALUE (name_node) ||
              json_node_get_value_type (name_node) != G_TYPE_STRING)
            continue;
          const char *lib_name = json_node_get_string (name_node);
          if (lib_name != NULL && !g_hash_table_contains (request->profile_libraries, lib_name))
            g_hash_table_insert (request->profile_libraries, (gpointer) lib_name, obj);
        }
    }

  JsonObject *obj = g_hash_table_lookup (request->profile_libraries, coordinate);
  if (obj == NULL)
    return FALSE;

  *out_found = TRUE;
  JsonNode *dl_node = json_object_get_member (obj, "downloads");
  if (dl_node != NULL && JSON_NODE_HOLDS_OBJECT (dl_node))
    {
      JsonObject *dl = json_node_get_object (dl_node);
      JsonNode *art_node = json_object_get_member (dl, "artifact");
      if (art_node != NULL && JSON_NODE_HOLDS_OBJECT (art_node))
        {
          JsonObject *art = json_node_get_object (art_node);
          JsonNode *url_node = json_object_get_member (art, "url");
          JsonNode *sha1_node = json_object_get_member (art, "sha1");
          if (url_node != NULL && JSON_NODE_HOLDS_VALUE (url_node) &&
              json_node_get_value_type (url_node) == G_TYPE_STRING)
            *out_url = json_node_get_string (url_node);
          if (sha1_node != NULL && JSON_NODE_HOLDS_VALUE (sha1_node) &&
              json_node_get_value_type (sha1_node) == G_TYPE_STRING)
            *out_sha1 = json_node_get_string (sha1_node);
        }
    }
  return TRUE;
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
  const char *name = NULL;
  const char *profile_url = NULL;
  const char *profile_sha1 = NULL;
  gboolean in_profile = FALSE;
  g_autofree char *relative = NULL;
  g_autofree char *path = NULL;
  g_autofree char *url = NULL;

  maven = loader_maven (request->loader, &name);

  if (maven == NULL)
    return;

  relative = nuvashalauncher_resolve_maven_path (coordinate);

  if (relative == NULL || !nuvashalauncher_resolve_entry_name_is_safe (relative))
    return;

  path = g_build_filename (request->libraries_dir, relative, NULL);

  find_profile_library_artifact (request, coordinate, &profile_url, &profile_sha1, &in_profile);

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

  if (request->pending != NULL)
    {
      for (guint i = 0; i < request->pending->len; i++)
        {
          InstallFile *existing = g_ptr_array_index (request->pending, i);
          if (g_strcmp0 (existing->path, path) == 0)
            return;
        }
    }

  if (in_profile && profile_url != NULL && *profile_url == '\0')
    {
      g_autofree char *maven_entry = g_strconcat ("maven/", relative, NULL);
      queue_file (request, FILE_UNPACK, NULL, maven_entry, path, profile_sha1, optional);
      return;
    }

  if (in_profile && profile_url != NULL && *profile_url != '\0')
    url = g_strdup (profile_url);
  else
    url = g_strconcat (maven, "/", relative, NULL);

  queue_file (request, FILE_FETCH, url, NULL, path,
              (profile_sha1 != NULL && *profile_sha1 != '\0') ? profile_sha1 : NULL,
              optional);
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
  char *installer;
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
complete_artifact_op (ArtifactOp *op, gboolean ok, GError *error)
{
  ArtifactBatch *batch = op->batch;
  InstallRequest *request = batch->request;
  g_autoptr (GError) owned_error = error;

  batch->in_flight--;

  if (!ok)
    {
      /* A maven that does not hold an artifact a name of the profile says
         nothing about: only the processors know, and they are run next. */
      if (op->file->optional &&
          g_error_matches (owned_error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP))
        {
          g_clear_error (&owned_error);
        }
      else if (batch->error == NULL)
        {
          batch->error = g_steal_pointer (&owned_error);
          g_cancellable_cancel (batch->children_cancellable);
        }
    }

  g_free (op->file->url);
  g_free (op->file->entry);
  g_free (op->file->path);
  g_free (op->file->sha1);
  g_free (op->file);
  g_free (op->installer);
  g_free (op);

  if (batch->error == NULL)
    {
      request->done++;
      report_progress (request);
      batch_dispatch (batch);
    }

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
file_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
            gpointer user_data)
{
  ArtifactOp *op = user_data;
  GError *error = NULL;
  gboolean ok = nuvashalauncher_download_file_finish (result, &error);

  complete_artifact_op (op, ok, error);
}

static void
unpack_worker_thread (GTask        *task,
                      gpointer      source_object G_GNUC_UNUSED,
                      gpointer      task_data,
                      GCancellable *cancellable)
{
  ArtifactOp *op = task_data;
  GError *error = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  g_autoptr (GBytes) bytes =
    nuvashalauncher_loader_read_zip_entry (op->installer, op->file->entry, &error);
  if (bytes == NULL)
    {
      g_task_return_error (task, error);
      return;
    }

  gsize size = 0;
  const char *data = g_bytes_get_data (bytes, &size);
  if (op->file->sha1 != NULL)
    {
      g_autofree char *actual =
        g_compute_checksum_for_data (G_CHECKSUM_SHA1, (const guchar *) data, size);
      if (g_ascii_strcasecmp (actual, op->file->sha1) != 0)
        {
          g_task_return_new_error (task, NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
                                   "bundled artifact '%s' failed SHA-1 verification",
                                   op->file->entry);
          return;
        }
    }
  if (!nuvashalauncher_loader_write_install_file (op->file->path, data, size, &error))
    {
      g_task_return_error (task, error);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
unpack_ready (GObject      *source G_GNUC_UNUSED,
              GAsyncResult *result,
              gpointer      user_data)
{
  ArtifactOp *op = user_data;
  GError *error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  complete_artifact_op (op, ok, error);
}

typedef struct {
  ArtifactBatch *batch;
  char *installer;
  GPtrArray *files; /* InstallFile * */
} UnpackBatchOp;

static void
unpack_batch_op_free (gpointer data)
{
  UnpackBatchOp *op = data;
  if (op == NULL)
    return;
  g_free (op->installer);
  if (op->files != NULL)
    {
      for (guint i = 0; i < op->files->len; i++)
        {
          InstallFile *file = g_ptr_array_index (op->files, i);
          g_free (file->url);
          g_free (file->entry);
          g_free (file->path);
          g_free (file->sha1);
          g_free (file);
        }
      g_ptr_array_unref (op->files);
    }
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

  entries = nuvashalauncher_loader_read_zip_entries (op->installer, entry_names, &error);
  if (entries == NULL)
    {
      g_task_return_error (task, error);
      return;
    }

  for (guint i = 0; i < op->files->len; i++)
    {
      InstallFile *file = g_ptr_array_index (op->files, i);
      GBytes *bytes = g_hash_table_lookup (entries, file->entry);
      gsize size = 0;
      const char *data = bytes != NULL ? g_bytes_get_data (bytes, &size) : NULL;

      if (g_cancellable_is_cancelled (cancellable))
        {
          g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                   "cancelled");
          return;
        }

      if (bytes == NULL)
        {
          g_task_return_new_error (task, NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                                   "the installer at \"%s\" has no \"%s\"",
                                   op->installer, file->entry);
          return;
        }

      if (file->sha1 != NULL)
        {
          g_autofree char *actual =
            g_compute_checksum_for_data (G_CHECKSUM_SHA1, (const guchar *) data, size);
          if (g_ascii_strcasecmp (actual, file->sha1) != 0)
            {
              g_task_return_new_error (task, NUVASHALAUNCHER_LOADERS_ERROR,
                                       NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
                                       "bundled artifact '%s' failed SHA-1 verification",
                                       file->entry);
              return;
            }
        }

      if (!nuvashalauncher_loader_write_install_file (file->path, data, size, &error))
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
  ArtifactBatch *batch = op->batch;
  GError *error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  batch->in_flight--;

  if (!ok && batch->error == NULL)
    {
      batch->error = error;
      g_cancellable_cancel (batch->children_cancellable);
    }
  else
    {
      g_clear_error (&error);
      if (ok)
        {
          batch->request->done += op->files->len;
          report_progress (batch->request);
        }
    }

  unpack_batch_op_free (op);
  batch_dispatch (batch);
}

static void
batch_dispatch (ArtifactBatch *batch)
{
  InstallRequest *request = batch->request;

  if (batch->error == NULL && batch->in_flight == 0 &&
      request->pending->len > 1 && request->installer != NULL)
    {
      g_autoptr (GPtrArray) unpack_files = g_ptr_array_new ();

      for (guint i = request->pending->len; i > 0; i--)
        {
          InstallFile *file = g_ptr_array_index (request->pending, i - 1);
          if (file->kind == FILE_UNPACK)
            {
              g_autofree char *directory = g_path_get_dirname (file->path);
              g_autoptr (GError) error = NULL;

              if (!nuvashalauncher_loader_ensure_directory (directory, &error))
                {
                  batch->error = g_steal_pointer (&error);
                  g_cancellable_cancel (batch->children_cancellable);
                  break;
                }
              g_ptr_array_steal_index (request->pending, i - 1);
              g_ptr_array_add (unpack_files, file);
            }
        }

      if (batch->error == NULL && unpack_files->len > 1)
        {
          UnpackBatchOp *op = g_new0 (UnpackBatchOp, 1);
          op->batch = batch;
          op->installer = g_strdup (request->installer);
          op->files = g_steal_pointer (&unpack_files);
          batch->in_flight++;
          g_autoptr (GTask) task =
            g_task_new (NULL, batch->children_cancellable, unpack_batch_ready, op);
          g_task_set_task_data (task, op, NULL);
          g_task_run_in_thread (task, unpack_batch_worker_thread);
          return;
        }
      else if (unpack_files != NULL && unpack_files->len > 0)
        {
          for (guint i = 0; i < unpack_files->len; i++)
            g_ptr_array_add (request->pending, g_ptr_array_index (unpack_files, i));
        }
    }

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
          g_free (file->url);
          g_free (file->entry);
          g_free (file->path);
          g_free (file->sha1);
          g_free (file);
          batch->error = g_steal_pointer (&error);
          g_cancellable_cancel (batch->children_cancellable);
          break;
        }

      ArtifactOp *op = g_new0 (ArtifactOp, 1);
      op->batch = batch;
      op->file = file;
      batch->in_flight++;

      if (file->kind == FILE_UNPACK)
        {
          op->installer = g_strdup (request->installer);
          g_autoptr (GTask) worker =
            g_task_new (NULL, batch->children_cancellable, unpack_ready, op);
          g_task_set_task_data (worker, op, NULL);
          g_task_run_in_thread (worker, unpack_worker_thread);
          continue;
        }

      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (), file->url, file->path,
          file->sha1, file->sha1 != NULL ? G_CHECKSUM_SHA1 : G_CHECKSUM_MD5,
          NULL, file_ready, op),
        batch->children_cancellable);
    }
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
  batch->outer_cancellable = g_object_ref (g_task_get_cancellable (request->task));
  batch->children_cancellable = g_cancellable_new ();
  batch->cancel_handler = g_cancellable_connect (
    batch->outer_cancellable, G_CALLBACK (on_batch_outer_cancelled),
    g_object_ref (batch->children_cancellable), g_object_unref);

  batch_dispatch (batch);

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
