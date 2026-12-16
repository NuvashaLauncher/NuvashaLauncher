/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "modpack-install-private.h"
#include "content/content-index.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/fs.h"
#include "util/i18n.h"

#include <glib/gstdio.h>
#include <string.h>

static void install_file_op_free (InstallFileOp *op);
static void install_file_done (GObject *, GAsyncResult *, gpointer);
static void install_index_written (GObject *, GAsyncResult *, gpointer);

static char *
modpack_environment (NuvashaLauncherModpackEnv environment)
{
  switch (environment)
    {
    case NUVASHALAUNCHER_MODPACK_ENV_OPTIONAL:
      return (char *) "optional";
    case NUVASHALAUNCHER_MODPACK_ENV_UNSUPPORTED:
      return (char *) "unsupported";
    case NUVASHALAUNCHER_MODPACK_ENV_REQUIRED:
    case NUVASHALAUNCHER_MODPACK_ENV_UNSPECIFIED:
    default:
      return (char *) "required";
    }
}

typedef struct {
  char *path;
  guint64 size;
  gint64 mtime_usec;
  gboolean valid;
} IndexStatEntry;

static void
index_stat_entry_free (IndexStatEntry *entry)
{
  g_free (entry->path);
  g_free (entry);
}

static void
modpack_stat_indexes_thread (GTask *task,
                             gpointer source_object G_GNUC_UNUSED,
                             gpointer task_data,
                             GCancellable *cancellable G_GNUC_UNUSED)
{
  GPtrArray *entries = task_data;

  for (guint i = 0; i < entries->len; i++)
    {
      IndexStatEntry *e = g_ptr_array_index (entries, i);
      GStatBuf info;

      if (e->path != NULL && g_stat (e->path, &info) == 0)
        {
          e->size = (guint64) info.st_size;
          e->mtime_usec = (gint64) info.st_mtime * G_USEC_PER_SEC +
                          info.st_mtim.tv_nsec / 1000;
          e->valid = TRUE;
        }
    }

  g_task_return_boolean (task, TRUE);
}

typedef struct {
  InstallRun *run;
  GPtrArray *stat_entries;
} IndexStatTaskData;

static void
index_stat_task_data_free (IndexStatTaskData *data)
{
  g_clear_pointer (&data->stat_entries, g_ptr_array_unref);
  g_free (data);
}

static void
modpack_stat_indexes_ready (GObject *source G_GNUC_UNUSED,
                            GAsyncResult *result,
                            gpointer user_data)
{
  IndexStatTaskData *data = user_data;
  InstallRun *run = data->run;
  GPtrArray *stat_entries = data->stat_entries;

  (void) g_task_propagate_boolean (G_TASK (result), NULL);

  if (run->failed || g_cancellable_is_cancelled (run->cancellable))
    {
      index_stat_task_data_free (data);
      if (!run->failed)
        modpack_install_fail (
          run,
          g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED,
                               "cancelled"));
      return;
    }

  for (guint i = 0; i < run->files->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, i);
      NuvashaLauncherContentType type;
      const char *url = (run->used_urls != NULL && i < run->used_urls->len &&
                         g_ptr_array_index (run->used_urls, i) != NULL)
                          ? g_ptr_array_index (run->used_urls, i)
                          : (file->downloads != NULL && file->downloads->len > 0
                               ? g_ptr_array_index (file->downloads, 0) : NULL);
      const char *after_folder = NULL;
      g_autofree char *filename = NULL;
      g_autofree char *project_id = NULL;
      g_autofree char *version_id = NULL;
      NuvashaLauncherContentIndexEntry entry = { 0 };

      if (g_str_has_prefix (file->path, "mods/"))
        {
          type = NUVASHALAUNCHER_CONTENT_MOD;
          after_folder = file->path + strlen ("mods/");
        }
      else if (g_str_has_prefix (file->path, "resourcepacks/"))
        {
          type = NUVASHALAUNCHER_CONTENT_RESOURCE_PACK;
          after_folder = file->path + strlen ("resourcepacks/");
        }
      else if (g_str_has_prefix (file->path, "shaderpacks/"))
        {
          type = NUVASHALAUNCHER_CONTENT_SHADER_PACK;
          after_folder = file->path + strlen ("shaderpacks/");
        }
      else if (g_str_has_prefix (file->path, "datapacks/"))
        {
          type = NUVASHALAUNCHER_CONTENT_DATAPACK;
          after_folder = file->path + strlen ("datapacks/");
        }
      else
        continue;

      /* .index.json only tracks top-level entries inside its content folder. */
      if (after_folder == NULL || *after_folder == '\0' ||
          strchr (after_folder, '/') != NULL)
        continue;

      filename = g_strdup (after_folder);
      if (url != NULL)
        {
          g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
          const char *host = uri != NULL ? g_uri_get_host (uri) : NULL;
          gboolean is_modrinth_cdn =
            host != NULL &&
            (g_ascii_strcasecmp (host, "cdn.modrinth.com") == 0 ||
             g_ascii_strcasecmp (host, "cdn-raw.modrinth.com") == 0);

          if (is_modrinth_cdn)
            {
              const char *uri_path = g_uri_get_path (uri);
              g_auto (GStrv) parts = uri_path != NULL
                                       ? g_strsplit (uri_path, "/", -1) : NULL;

              for (guint part = 0; parts != NULL && parts[part] != NULL; part++)
                {
                  if (g_strcmp0 (parts[part], "data") == 0 &&
                      parts[part + 1] != NULL)
                    g_set_str (&project_id, parts[part + 1]);
                  if (g_strcmp0 (parts[part], "versions") == 0 &&
                      parts[part + 1] != NULL)
                    g_set_str (&version_id, parts[part + 1]);
                }
            }
        }
      entry.filename = filename;
      entry.size = (guint64) file->file_size;
      entry.hash = file->sha1;
      entry.hash512 = file->sha512;
      entry.download_url = (char *) url;
      entry.env_client = modpack_environment (file->env_client);
      entry.env_server = modpack_environment (file->env_server);
      entry.provider = (char *) "Modrinth";
      entry.project_id = project_id;
      entry.version_id = version_id;

      if (i < stat_entries->len)
        {
          IndexStatEntry *st = g_ptr_array_index (stat_entries, i);
          if (st->valid)
            {
              entry.size = st->size;
              entry.mtime_usec = st->mtime_usec;
            }
        }

      run->pending_index_writes++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_content_index_update_async (run->target, type, &entry,
                                             install_index_written, run),
        run->cancellable);
    }

  index_stat_task_data_free (data);
  if (run->pending_index_writes == 0)
    modpack_install_finish_registration (run);
}

void
modpack_install_seed_manifest_indexes (InstallRun *run)
{
  GPtrArray *stat_entries =
    g_ptr_array_new_with_free_func ((GDestroyNotify) index_stat_entry_free);
  IndexStatTaskData *data = g_new0 (IndexStatTaskData, 1);
  g_autoptr (GTask) task = NULL;

  for (guint i = 0; i < run->files->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, i);
      IndexStatEntry *e = g_new0 (IndexStatEntry, 1);

      e->path = g_build_filename (run->target, file->path, NULL);
      g_ptr_array_add (stat_entries, e);
    }

  data->run = run;
  data->stat_entries = stat_entries;

  task = g_task_new (NULL, run->cancellable, modpack_stat_indexes_ready, data);
  g_task_set_task_data (task, g_ptr_array_ref (stat_entries),
                        (GDestroyNotify) g_ptr_array_unref);
  g_task_run_in_thread (task, modpack_stat_indexes_thread);
}

static void
install_index_written (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                       gpointer user_data)
{
  InstallRun *run = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_content_index_modify_finish (result, &error) &&
      run->index_error == NULL)
    run->index_error = g_steal_pointer (&error);

  g_assert (run->pending_index_writes > 0);
  run->pending_index_writes--;

  if (run->pending_index_writes == 0)
    {
      if (run->index_error != NULL)
        modpack_install_fail (run, g_steal_pointer (&run->index_error));
      else
        modpack_install_finish_registration (run);
    }
}

static void
install_file_op_free (InstallFileOp *op)
{
  if (op == NULL)
    return;

  g_free (op->last_download_url);
  g_free (op->last_download_error);
  modpack_install_run_unref (op->run);
  g_free (op);
}

typedef struct {
  char *parent;
  char *dest;
  char *url;
  InstallFileOp *op;
} DispatchMkdirData;

static void
dispatch_mkdir_data_free (DispatchMkdirData *data)
{
  g_free (data->parent);
  g_free (data->dest);
  g_free (data->url);
  g_free (data);
}

static void
dispatch_mkdir_thread (GTask *task,
                       gpointer source_object G_GNUC_UNUSED,
                       gpointer task_data,
                       GCancellable *cancellable G_GNUC_UNUSED)
{
  DispatchMkdirData *data = task_data;
  g_autoptr (GError) directory_error = NULL;

  if (!nuvashalauncher_fs_make_directory (data->parent, 0755, &directory_error))
    {
      g_task_return_new_error (task, NUVASHALAUNCHER_MODPACK_ERROR,
                               NUVASHALAUNCHER_MODPACK_ERROR_IO,
                               "a directory under the instance cannot be made: %s",
                               directory_error->message);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
dispatch_mkdir_ready (GObject *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer user_data)
{
  DispatchMkdirData *data = user_data;
  InstallFileOp *op = data->op;
  InstallRun *run = op->run;
  NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, op->file_index);
  g_autoptr (GError) error = NULL;

  if (run->failed || !g_task_propagate_boolean (G_TASK (result), &error))
    {
      run->in_flight--;
      if (run->failed)
        modpack_install_maybe_finish_fail (run);
      else
        modpack_install_fail (run, g_steal_pointer (&error));
      install_file_op_free (op);
      dispatch_mkdir_data_free (data);
      return;
    }

  /* Enforce the reserved size independently of advisory manifest metadata. */
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_dual_hash_async (
      nuvashalauncher_downloads_get_service (), data->url, data->dest,
      file->sha1, G_CHECKSUM_SHA1,
      file->sha512, G_CHECKSUM_SHA512,
      op->max_size, NULL, install_file_done, op),
    run->children_cancellable);
  dispatch_mkdir_data_free (data);
}

void
modpack_install_dispatch_download (InstallFileOp *op)
{
  InstallRun *run = op->run;
  NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, op->file_index);
  const char *url = NULL;

  if (run->failed)
    {
      run->in_flight--;
      modpack_install_maybe_finish_fail (run);
      install_file_op_free (op);
      return;
    }

  if (file->downloads == NULL || file->downloads->len == 0)
    {
      g_autoptr (GError) error = NULL;
      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                   NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD,
                   "\"%s\" has no download URL", file->path);
      run->in_flight--;
      modpack_install_fail (run, g_steal_pointer (&error));
      install_file_op_free (op);
      return;
    }

  while (op->attempt < file->downloads->len)
    {
      url = g_ptr_array_index (file->downloads, op->attempt);

      if (nuvashalauncher_modpack_download_url_allowed (url))
        break;

      op->saw_disallowed = TRUE;
      op->attempt++;
    }

  if (op->attempt >= file->downloads->len)
    {
      g_autoptr (GError) error = NULL;

      if (op->saw_size_limit)
        {
          g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                       op->max_size < run->max_file_size
                         ? NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD
                         : NUVASHALAUNCHER_MODPACK_ERROR_SIZE_LIMIT,
                       "the download for \"%s\" exceeds the remaining size limit", file->path);
        }
      else if (op->saw_hash_error)
        {
          g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_HASH,
                       "what arrived for \"%s\" did not match the hashes of "
                       "the manifest",
                       file->path);
        }
      else if (op->saw_download_error)
        {
          g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                       NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD,
                       "\"%s\" could not be downloaded from %s: %s",
                       file->path,
                       op->last_download_url != NULL ? op->last_download_url : "an available URL",
                       op->last_download_error != NULL ? op->last_download_error : "unknown download error");
        }
      else if (op->saw_disallowed)
        {
          g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_URL,
                       "every URL the manifest gives for \"%s\" is from a "
                       "host this launcher cannot ask",
                       file->path);
        }
      else
        {
          g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD,
                       "\"%s\" has no download URL", file->path);
        }

      run->in_flight--;
      modpack_install_fail (run, g_steal_pointer (&error));
      install_file_op_free (op);
      return;
    }

  if (!nuvashalauncher_modpack_path_is_safe (file->path) ||
      g_str_equal (file->path, ".index.json") ||
      g_str_has_suffix (file->path, "/.index.json"))
    {
      g_autoptr (GError) error = NULL;

      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_PATH,
                   "the manifest wants \"%s\", which is not a path the "
                   "instance can hold",
                   file->path);
      run->in_flight--;
      modpack_install_fail (run, g_steal_pointer (&error));
      install_file_op_free (op);
      return;
    }

  {
    DispatchMkdirData *mkdir_data = g_new0 (DispatchMkdirData, 1);
    g_autoptr (GTask) task = NULL;

    mkdir_data->dest = g_build_filename (run->temp, file->path, NULL);
    mkdir_data->parent = g_path_get_dirname (mkdir_data->dest);
    mkdir_data->url = g_strdup (url);
    mkdir_data->op = op;

    task = g_task_new (NULL, run->children_cancellable,
                       dispatch_mkdir_ready, mkdir_data);
    g_task_set_task_data (task, mkdir_data, NULL);
    g_task_run_in_thread (task, dispatch_mkdir_thread);
  }
}

typedef struct {
  char *dest;
  goffset max_size;
  goffset actual_size;
  InstallFileOp *op;
} InstallFileStatData;

static void
install_file_stat_data_free (InstallFileStatData *data)
{
  g_free (data->dest);
  g_free (data);
}

static void
install_file_stat_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable G_GNUC_UNUSED)
{
  InstallFileStatData *data = task_data;
  GStatBuf info;

  if (g_lstat (data->dest, &info) != 0 || !S_ISREG (info.st_mode) ||
      info.st_size > data->max_size)
    {
      g_task_return_new_error (
        task, NUVASHALAUNCHER_MODPACK_ERROR,
        NUVASHALAUNCHER_MODPACK_ERROR_DOWNLOAD,
        "a downloaded modpack file is missing or exceeds the size limit");
      return;
    }

  data->actual_size = info.st_size;
  g_task_return_boolean (task, TRUE);
}

static void
install_file_stat_ready (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  InstallFileStatData *data = user_data;
  InstallFileOp *op = data->op;
  InstallRun *run = op->run;
  NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, op->file_index);
  g_autoptr (GError) error = NULL;

  if (run->failed || !g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (run->failed)
        modpack_install_maybe_finish_fail (run);
      else
        modpack_install_fail (run, g_steal_pointer (&error));
      install_file_op_free (op);
      install_file_stat_data_free (data);
      return;
    }

  run->reserved_download_bytes -= op->max_size;
  run->download_bytes += data->actual_size;
  run->current++;

  if (run->progress != NULL)
    run->progress (run->current, run->total, file->path, run->progress_data);

  install_file_op_free (op);
  install_file_stat_data_free (data);
  modpack_install_next (run);
}

static void
install_file_done (GObject *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer user_data)
{
  InstallFileOp *op = user_data;
  InstallRun *run = op->run;
  g_autoptr (GError) error = NULL;
  gboolean ok = nuvashalauncher_download_file_finish (result, &error);

  if (run->failed)
    {
      run->in_flight--;
      modpack_install_maybe_finish_fail (run);
      install_file_op_free (op);
      return;
    }

  NuvashaLauncherModpackFile *file =
    g_ptr_array_index (run->files, op->file_index);
  const char *attempted_url = file->downloads != NULL && op->attempt < file->downloads->len
                                ? g_ptr_array_index (file->downloads, op->attempt)
                                : NULL;

  if (!ok)
    {
      if (g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED) ||
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          run->in_flight--;
          modpack_install_fail (
            run,
            g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                                 NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled"));
          install_file_op_free (op);
          return;
        }

      if (g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                           NUVASHALAUNCHER_DOWNLOAD_ERROR_SIZE_LIMIT))
        op->saw_size_limit = TRUE;
      else if (g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM))
        {
          g_autofree char *dest = g_build_filename (run->temp, file->path, NULL);
          nuvashalauncher_fs_unlink (dest, NULL);
          op->saw_hash_error = TRUE;
        }
      else
        {
          op->saw_download_error = TRUE;
          g_free (op->last_download_url);
          op->last_download_url = g_strdup (attempted_url);
          g_free (op->last_download_error);
          op->last_download_error = g_strdup (error->message);
        }

      /* The next URL of the same file may work where the last did not. */
      op->attempt++;
      modpack_install_dispatch_download (op);
      return;
    }

  run->in_flight--;

  if (run->used_urls != NULL && op->file_index < run->used_urls->len &&
      attempted_url != NULL)
    {
      g_free (g_ptr_array_index (run->used_urls, op->file_index));
      g_ptr_array_index (run->used_urls, op->file_index) = g_strdup (attempted_url);
    }

  {
    InstallFileStatData *stat_data = g_new0 (InstallFileStatData, 1);
    g_autoptr (GTask) task = NULL;

    stat_data->dest = g_build_filename (run->temp, file->path, NULL);
    stat_data->max_size = op->max_size;
    stat_data->op = op;

    task = g_task_new (NULL, run->children_cancellable,
                       install_file_stat_ready, stat_data);
    g_task_set_task_data (task, stat_data, NULL);
    g_task_run_in_thread (task, install_file_stat_thread);
  }
}

