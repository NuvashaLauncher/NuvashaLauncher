/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "modpack-install-private.h"
#include "content-index.h"
#include "download.h"
#include "downloads.h"
#include "fs.h"
#include "i18n.h"

#include <glib/gstdio.h>
#include <string.h>

static void install_file_op_free (InstallFileOp *op);
static void install_file_done (GObject *, GAsyncResult *, gpointer);
static void install_file_verified (GObject *, GAsyncResult *, gpointer);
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

void
modpack_install_seed_manifest_indexes (InstallRun *run)
{
  for (guint i = 0; i < run->files->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, i);
      NuvashaLauncherContentType type;
      const char *url = file->downloads != NULL && file->downloads->len > 0
                          ? g_ptr_array_index (file->downloads, 0) : NULL;
      g_autofree char *filename = NULL;
      g_autofree char *project_id = NULL;
      g_autofree char *version_id = NULL;
      NuvashaLauncherContentIndexEntry entry = { 0 };

      if (g_str_has_prefix (file->path, "mods/"))
        {
          type = NUVASHALAUNCHER_CONTENT_MOD;
        }
      else if (g_str_has_prefix (file->path, "resourcepacks/"))
        {
          type = NUVASHALAUNCHER_CONTENT_RESOURCE_PACK;
        }
      else if (g_str_has_prefix (file->path, "shaderpacks/"))
        {
          type = NUVASHALAUNCHER_CONTENT_SHADER_PACK;
        }
      else
        continue;

      filename = g_path_get_basename (file->path);
      if (url != NULL)
        {
          g_autoptr (GUri) uri = g_uri_parse (url, G_URI_FLAGS_NONE, NULL);
          const char *uri_path = uri != NULL ? g_uri_get_path (uri) : NULL;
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

      {
        g_autofree char *path =
          g_build_filename (run->target, file->path, NULL);
        GStatBuf info;

        if (g_stat (path, &info) == 0)
          {
            entry.size = (guint64) info.st_size;
            entry.mtime_usec = (gint64) info.st_mtime * G_USEC_PER_SEC +
                               info.st_mtim.tv_nsec / 1000;
          }
      }

      run->pending_index_writes++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_content_index_update_async (run->target, type, &entry,
                                             install_index_written, run),
        run->cancellable);
    }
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

void
modpack_install_dispatch_download (InstallFileOp *op)
{
  InstallRun *run = op->run;
  NuvashaLauncherModpackFile *file = g_ptr_array_index (run->files, op->file_index);
  const char *url = NULL;

  if (run->failed)
    {
      run->in_flight--;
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

      if (op->saw_hash_error)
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
      g_str_equal (file->path, ".index") ||
      g_str_has_prefix (file->path, ".index/") ||
      strstr (file->path, "/.index/") != NULL ||
      g_str_has_suffix (file->path, "/.index"))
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
    g_autofree char *dest = g_build_filename (run->temp, file->path, NULL);
    g_autofree char *parent = g_path_get_dirname (dest);

    g_autoptr (GError) directory_error = NULL;
    if (!nuvashalauncher_fs_make_directory (parent, 0755, &directory_error))
      {
        g_autoptr (GError) error = NULL;

        g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                     "a directory under the instance cannot be made: %s",
                     directory_error->message);
        run->in_flight--;
        modpack_install_fail (run, g_steal_pointer (&error));
        install_file_op_free (op);
        return;
      }

       /* fileSize is advisory metadata and can become stale when a CDN
        * republishes a file. The manifest hashes are authoritative, so do
        * not reject a valid file before its checksum can be verified. */
       nuvashalauncher_task_scope_release_when_done (
       nuvashalauncher_download_file_limited_async (nuvashalauncher_downloads_get_service (), url, dest, NULL, 0,
                                                     -1, NULL, install_file_done,
                                 op),
      run->children_cancellable);
  }
}

static void
install_file_done (GObject *source G_GNUC_UNUSED,
                   GAsyncResult *result,
                   gpointer user_data)
{
  InstallFileOp *op = user_data;
  InstallRun *run = op->run;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModpackFile *file =
    g_ptr_array_index (run->files, op->file_index);
  const char *failed_url = file->downloads != NULL && op->attempt < file->downloads->len
                             ? g_ptr_array_index (file->downloads, op->attempt)
                             : NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (run->failed ||
          g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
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

      op->saw_download_error = TRUE;
      g_free (op->last_download_url);
      op->last_download_url = g_strdup (failed_url);
      g_free (op->last_download_error);
      op->last_download_error = g_strdup (error->message);

      /* The next URL of the same file may work where the last did not. */
      op->attempt++;
      modpack_install_dispatch_download (op);
      return;
    }

  if (run->failed)
    {
      run->in_flight--;
      install_file_op_free (op);
      return;
    }

  {
    g_autofree char *dest = g_build_filename (run->temp, file->path, NULL);

    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_modpack_verify_file_async (file, dest, install_file_verified, op),
      run->children_cancellable);
  }
}

static void
install_file_verified (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  InstallFileOp *op = user_data;
  InstallRun *run = op->run;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModpackFile *file = NULL;
  g_autofree char *dest = NULL;

  if (!nuvashalauncher_modpack_verify_file_finish (result, &error))
    {
      /* A hash that does not match is no good download: wrong in a way
       * a try of the next URL may put right. */
      if (run->failed ||
          g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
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

      file = g_ptr_array_index (run->files, op->file_index);
      dest = g_build_filename (run->temp, file->path, NULL);

      nuvashalauncher_fs_unlink (dest, NULL);

      op->saw_hash_error = TRUE;
      op->attempt++;

      modpack_install_dispatch_download (op);
      return;
    }

  file = g_ptr_array_index (run->files, op->file_index);
  run->in_flight--;

  if (run->failed)
    {
      install_file_op_free (op);
      return;
    }

  /* The file that arrived has the two hashes: update progress and keep
   * the pipeline full. */
  run->current++;

  if (run->progress != NULL)
    run->progress (run->current, run->total, file->path, run->progress_data);

  install_file_op_free (op);
  modpack_install_next (run);
}

