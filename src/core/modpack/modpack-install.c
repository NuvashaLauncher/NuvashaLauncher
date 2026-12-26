/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "modpack-install-private.h"
#include "app/errors.h"
#include "util/i18n.h"
#include "util/fs.h"
#include "loaders/loaders.h"
#include "download/downloads.h"
#include "util/settings.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static gboolean
has_space_for_listed_downloads (const char *directory, const GPtrArray *files)
{
  struct statvfs fs;
  guint64 bytes = 0;

  if (files->len == 0 || statvfs (directory, &fs) != 0 || fs.f_frsize == 0)
    return TRUE;

  for (guint i = 0; i < files->len; i++)
    {
      const NuvashaLauncherModpackFile *file = g_ptr_array_index (files, i);
      if (file->file_size > 0)
        {
          if ((guint64) file->file_size > G_MAXUINT64 - bytes)
            return FALSE;
          bytes += (guint64) file->file_size;
        }
    }

  /* Divide before comparing to avoid multiplying a large volume's block count. */
  return bytes / fs.f_frsize + (bytes % fs.f_frsize != 0) <= fs.f_bavail;
}

char *
nuvashalauncher_modpack_create_temp_archive (GError **error)
{
  g_autofree char *path = NULL;
  int fd = g_file_open_tmp ("nuvasha-pack-XXXXXX", &path, error);
  if (fd < 0)
    return NULL;

  close (fd);
  return g_steal_pointer (&path);
}

char *
nuvashalauncher_modpack_create_staging_dir (const char *tag, GError **error)
{
  g_return_val_if_fail (tag != NULL && *tag != '\0', NULL);

  g_autofree char *tmpl = g_strdup_printf ("nuvasha-%s-XXXXXX", tag);
  return g_dir_make_tmp (tmpl, error);
}

static gboolean
is_abandoned_staging_dir_name (const char *name)
{
  return g_str_has_prefix (name, "nuvasha-prism-") ||
         g_str_has_prefix (name, "nuvasha-cfpack-") ||
         g_str_has_prefix (name, "nuvasha-cfupdate-");
}

guint
nuvashalauncher_modpack_cleanup_abandoned_staging_in_dir (const char *tmp_dir,
                                                          gint64      max_age_seconds)
{
  if (tmp_dir == NULL || *tmp_dir == '\0')
    return 0;

  GDir *dir = g_dir_open (tmp_dir, 0, NULL);
  if (dir == NULL)
    return 0;

  gint64 threshold = max_age_seconds >= 0 ? max_age_seconds : 3600;
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  uid_t uid = getuid ();
  const char *name = NULL;
  guint removed = 0;

  while ((name = g_dir_read_name (dir)) != NULL)
    {
      gboolean is_pack_file = g_str_has_prefix (name, "nuvasha-pack-");
      gboolean is_staging_dir = !is_pack_file && is_abandoned_staging_dir_name (name);

      if (!is_pack_file && !is_staging_dir)
        continue;

      g_autofree char *path = g_build_filename (tmp_dir, name, NULL);
      GStatBuf st;

      if (g_lstat (path, &st) != 0 || st.st_uid != uid)
        continue;

      if (threshold > 0 && now - (gint64) st.st_mtime < threshold)
        continue;

      if (is_pack_file && S_ISREG (st.st_mode))
        {
          if (g_unlink (path) == 0)
            removed++;
        }
      else if (is_staging_dir && S_ISDIR (st.st_mode))
        {
          nuvashalauncher_fs_remove_tree (path);
          if (!g_file_test (path, G_FILE_TEST_EXISTS))
            removed++;
        }
    }

  g_dir_close (dir);
  return removed;
}

guint
nuvashalauncher_modpack_cleanup_abandoned_staging (gint64 max_age_seconds)
{
  return nuvashalauncher_modpack_cleanup_abandoned_staging_in_dir (
    g_get_tmp_dir (), max_age_seconds);
}

typedef struct {
  gint64 max_age_seconds;
  NuvashaLauncherTaskScope *scope;
} StagingCleanupData;

static void
staging_cleanup_data_free (StagingCleanupData *data)
{
  if (data == NULL)
    return;
  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
  g_free (data);
}

static void
staging_cleanup_thread (GTask        *task G_GNUC_UNUSED,
                        gpointer      source_object G_GNUC_UNUSED,
                        gpointer      task_data,
                        GCancellable *cancellable G_GNUC_UNUSED)
{
  StagingCleanupData *data = task_data;

  nuvashalauncher_modpack_cleanup_abandoned_staging (data->max_age_seconds);
  if (!nuvashalauncher_task_scope_return_error_if_cancelled (data->scope))
    nuvashalauncher_task_scope_return_boolean (data->scope, TRUE);

  g_clear_pointer (&data->scope, nuvashalauncher_task_scope_unref);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modpack_cleanup_abandoned_staging_async (gint64              max_age_seconds,
                                                         GAsyncReadyCallback callback,
                                                         gpointer            user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  StagingCleanupData *data = g_new0 (StagingCleanupData, 1);

  data->max_age_seconds = max_age_seconds;
  data->scope = nuvashalauncher_task_scope_ref (scope);
  g_task_set_task_data (task, data, (GDestroyNotify) staging_cleanup_data_free);
  g_task_run_in_thread (task, staging_cleanup_thread);
  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_modpack_remove_archive (const char *path, GError **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  return nuvashalauncher_fs_unlink (path, error);
}

gboolean
nuvashalauncher_modpack_install_icon (NuvashaLauncherInstanceManager *manager, NuvashaLauncherInstance *instance,
                          const char *source_path, GError **error)
{
  g_autofree char *directory = NULL;
  g_autofree char *target = NULL;
  g_autoptr (GFile) source = NULL;
  g_autoptr (GFile) destination = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (source_path != NULL, FALSE);

  g_object_get (instance, "directory", &directory, NULL);
  target = g_build_filename (directory, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
  source = g_file_new_for_path (source_path);
  destination = g_file_new_for_path (target);

  if (!nuvashalauncher_fs_copy_file (source, destination, G_FILE_COPY_OVERWRITE, NULL,
                         error) ||
      !nuvashalauncher_instance_set_string (instance, "icon", target, error))
    return FALSE;
  return nuvashalauncher_instance_manager_save (manager, error);
}

gboolean
nuvashalauncher_modpack_icon_is_regular (const char *path)
{
  return path != NULL && g_file_test (path, G_FILE_TEST_IS_REGULAR);
}

/* ---------------------------------------------------------- *
 * The tree one install makes, to leave nothing of on failure
 * ---------------------------------------------------------- */

/* ---------------------------------------------------------- *
 * One loader version against what the pack asks for
 * ---------------------------------------------------------- */

/* The names a loader publishes for its installer carry the game first
 * ("1.20.1-47.2.0"), and a pack names the own part only ("47.2.0").
 * Fabric and Quilt publish no installer, and their versions are bare
 * numbers either way. The two spellings are the same version. */
static gboolean
loader_version_matches (NuvashaLauncherLoader loader,
                        const char *have,
                        const char *want,
                        const char *game_version)
{
  if (g_strcmp0 (have, want) == 0)
    return TRUE;

  if (game_version != NULL && nuvashalauncher_loader_publishes_an_installer (loader))
    {
      gboolean use_dash = loader == NUVASHALAUNCHER_LOADER_FORGE ||
                          (loader == NUVASHALAUNCHER_LOADER_NEOFORGE &&
                           g_strcmp0 (game_version, "1.20.1") == 0);
      const char separator = use_dash ? '-' : '.';
      g_autofree char *prefix =
        g_strdup_printf ("%s%c", game_version, separator);

      if (g_str_has_prefix (have, prefix) &&
          g_strcmp0 (have + strlen (prefix), want) == 0)
        return TRUE;

      if (g_str_has_prefix (want, prefix) &&
          g_strcmp0 (want + strlen (prefix), have) == 0)
        return TRUE;
    }

  return FALSE;
}

/* ---------------------------------------------------------- *
 * The flow of one install
 * ---------------------------------------------------------- */

static void install_loader_versions (GObject *, GAsyncResult *, gpointer);
static void install_register (InstallRun *run);
static void overrides_extracted (GObject *, GAsyncResult *, gpointer);

InstallRun *
modpack_install_run_ref (InstallRun *run)
{
  g_atomic_ref_count_inc (&run->refs);
  return run;
}

static void
install_run_free (InstallRun *run)
{
  if (run == NULL)
    return;

  if (run->temp != NULL)
    nuvashalauncher_fs_remove_tree (run->temp);

  g_ptr_array_unref (run->files); /* elements stay with the pack */
  g_clear_pointer (&run->used_urls, g_ptr_array_unref);
  g_clear_error (&run->fail_error);
  if (run->cancel_handler != 0 && run->cancellable != NULL)
    g_cancellable_disconnect (run->cancellable, run->cancel_handler);
  run->cancel_handler = 0;
  g_clear_object (&run->children_cancellable);
  g_clear_error (&run->index_error);
  g_clear_object (&run->manager);
  g_clear_object (&run->cancellable);
  g_clear_object (&run->task);
  nuvashalauncher_task_scope_unref (run->scope);
  g_free (run->name);
  g_free (run->target);
  g_free (run->temp);
  g_free (run);
}

void
modpack_install_run_unref (InstallRun *run)
{
  if (run == NULL)
    return;

  if (g_atomic_ref_count_dec (&run->refs))
    install_run_free (run);
}

typedef struct
{
  InstallRun *run;
  GError *error;
  char *temp;
  char *target;
} InstallFailCleanup;

static void
install_fail_cleanup_free (InstallFailCleanup *cleanup)
{
  g_clear_error (&cleanup->error);
  g_free (cleanup->temp);
  g_free (cleanup->target);
  modpack_install_run_unref (cleanup->run);
  g_free (cleanup);
}

static void
install_fail_cleanup_thread (GTask *task,
                             gpointer source_object G_GNUC_UNUSED,
                             gpointer task_data,
                             GCancellable *cancellable G_GNUC_UNUSED)
{
  InstallFailCleanup *cleanup = task_data;

  if (cleanup->temp != NULL)
    nuvashalauncher_fs_remove_tree (cleanup->temp);

  if (cleanup->target != NULL)
    nuvashalauncher_fs_remove_tree (cleanup->target);

  g_task_return_boolean (task, TRUE);
}

static void
install_fail_cleanup_done (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result G_GNUC_UNUSED,
                           gpointer user_data)
{
  InstallFailCleanup *cleanup = user_data;

  nuvashalauncher_task_scope_return_error (cleanup->run->scope,
                                           g_steal_pointer (&cleanup->error));
}

void
modpack_install_maybe_finish_fail (InstallRun *run)
{
  char *temp = NULL;
  char *target = NULL;
  GError *error = NULL;

  if (!run->failed || run->fail_dispatched || run->in_flight > 0)
    return;

  run->fail_dispatched = TRUE;
  error = g_steal_pointer (&run->fail_error);
  if (error == NULL)
    error = g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                                 NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED, "cancelled");

  temp = g_steal_pointer (&run->temp);
  if (run->moved)
    {
      target = g_strdup (run->target);
      run->moved = FALSE;
    }

  if (temp != NULL || target != NULL)
    {
      InstallFailCleanup *cleanup = g_new0 (InstallFailCleanup, 1);
      GTask *worker = NULL;

      cleanup->run = run;
      cleanup->error = error;
      cleanup->temp = temp;
      cleanup->target = target;

      worker = g_task_new (NULL, NULL, install_fail_cleanup_done, cleanup);
      g_task_set_task_data (worker, cleanup,
                            (GDestroyNotify) install_fail_cleanup_free);
      g_task_run_in_thread (worker, install_fail_cleanup_thread);
      g_object_unref (worker);
      return;
    }

  nuvashalauncher_task_scope_return_error (run->scope, error);
  modpack_install_run_unref (run);
}

/* Everything of ours goes away; anything that was on disk before the
 * install is never touched. Wait for any in-flight downloads to unwind
 * before deleting the temp tree or returning the error to the caller. */
void
modpack_install_fail (InstallRun *run, GError *error)
{
  if (run->failed)
    {
      g_error_free (error);
      modpack_install_maybe_finish_fail (run);
      return;
    }

  run->failed = TRUE;
  run->fail_error = error;
  g_cancellable_cancel (run->children_cancellable);

  modpack_install_maybe_finish_fail (run);
}

/* One of our temp validation went wrong, in front of any transfer: the
 * only message is a mistake of the caller, and nothing of a tree is
 * touched because none of it is made. */
static void
install_refuse (InstallRun *run, GError *error)
{
  nuvashalauncher_task_scope_return_error_deferred (run->scope, error);
  modpack_install_run_unref (run);
}

static void
install_validate_loader (InstallRun *run)
{
  NuvashaLauncherModpack *pack = run->pack;

  if (pack->loader == NUVASHALAUNCHER_LOADER_VANILLA)
    {
      modpack_install_next (run);
      return;
    }

  {
    NuvashaLauncherTaskScope *listing = nuvashalauncher_loaders_versions_async (pack->loader,
                                                        pack->minecraft_version,
                                                        install_loader_versions,
                                                        run);

    nuvashalauncher_task_scope_follow_cancellable (listing, run->cancellable);
    nuvashalauncher_task_scope_unref_when_done (listing);
  }
}

static void
install_loader_versions (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  InstallRun *run = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) versions = NULL;
  NuvashaLauncherModpack *pack = run->pack;
  gboolean found = FALSE;

  versions = nuvashalauncher_loaders_versions_finish (result, &error);

  if (versions == NULL)
    {
      if (nuvashalauncher_error_is_cancelled (error))
        {
          g_clear_error (&error);
          error = g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                                       NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED,
                                       "cancelled");
        }
      else
        {
          g_autofree char *message =
             g_strdup_printf (_("the loader cannot be resolved: %s"),
                             error->message);

          g_clear_error (&error);
          error = g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                                       NUVASHALAUNCHER_MODPACK_ERROR_LOADER, message);
        }

      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  for (guint i = 0; i < versions->len && !found; i++)
    {
      NuvashaLauncherLoaderVersion *version = g_ptr_array_index (versions, i);

      if (loader_version_matches (pack->loader, version->version,
                                  pack->loader_version, pack->minecraft_version))
        found = TRUE;
    }

  if (!found)
    {
      g_autofree char *message = g_strdup_printf (
        "\"%s\" names \"%s\", and no such version of it runs Minecraft %s",
        pack->name != NULL ? pack->name : "the pack", pack->loader_version,
        pack->minecraft_version != NULL ? pack->minecraft_version : "?");

      g_set_error_literal (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_LOADER, message);
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  modpack_install_next (run);
}

static void
install_register (InstallRun *run)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *temp = NULL;

  /* Everything of the pack is in its temp directory: rename is the
   * atomic set-in-place, and there is nothing of ours next to the
   * target but that same tree it just became. The temp directory is
   * no longer ours to clean up on a failure once the move is done, so
   * run->temp is emptied as the move starts. */
  temp = g_steal_pointer (&run->temp);

  if (!nuvashalauncher_fs_rename_new (temp, run->target, &error))
    {
      run->temp = g_steal_pointer (&temp);
      g_prefix_error (&error, "the unpacked pack cannot be moved: ");
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  run->moved = TRUE;

  modpack_install_seed_manifest_indexes (run);
}

void
modpack_install_finish_registration (InstallRun *run)
{
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModpack *pack = run->pack;

  instance = nuvashalauncher_instance_manager_create (run->manager, run->name,
                                          run->target, pack->minecraft_version,
                                          pack->loader, pack->loader_version,
                                          &error);

  if (instance == NULL)
    {
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  if (pack->icon != NULL)
    {
      g_autofree char *icon = g_build_filename (run->target, pack->icon, NULL);

      if (g_file_test (icon, G_FILE_TEST_IS_REGULAR))
        {
          if (!nuvashalauncher_instance_set_string (instance, "icon", icon, &error))
            {
              GListStore *store = nuvashalauncher_instance_manager_get_instances (run->manager);
              guint pos = 0;
              if (g_list_store_find (store, instance, &pos))
                g_list_store_remove (store, pos);
              modpack_install_fail (run, g_steal_pointer (&error));
              return;
            }
        }
    }

  if (!nuvashalauncher_instance_manager_save (run->manager, &error))
    {
      GListStore *store = nuvashalauncher_instance_manager_get_instances (run->manager);
      guint pos = 0;
      if (g_list_store_find (store, instance, &pos))
        g_list_store_remove (store, pos);
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_task_scope_return_pointer (run->scope, g_object_ref (instance),
                                 g_object_unref);
  modpack_install_run_unref (run);
}

/* Fill up to MODPACK_DOWNLOAD_CONCURRENCY in-flight file downloads, or
 * extract overrides once every file has completed. */
void
modpack_install_next (InstallRun *run)
{
  modpack_install_run_ref (run);

  if (run->failed)
    {
      modpack_install_run_unref (run);
      return;
    }

  if (run->current >= run->total)
    {
      if (run->progress != NULL)
        run->progress (run->current, run->total, NULL, run->progress_data);
      nuvashalauncher_task_scope_release_when_done (
        extract_overrides_async (run->pack->archive_path, run->temp,
                                 run->max_extracted_size, overrides_extracted, run),
        run->cancellable);
      modpack_install_run_unref (run);
      return;
    }

  while (!run->failed &&
         run->next_index < run->total &&
         run->in_flight < MODPACK_DOWNLOAD_CONCURRENCY)
    {
      goffset available = MODPACK_DOWNLOAD_MAX_TOTAL_SIZE -
                          run->download_bytes - run->reserved_download_bytes;
      if (available <= 0)
        {
          modpack_install_fail (
            run,
            g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                                 NUVASHALAUNCHER_MODPACK_ERROR_SIZE_LIMIT,
                                 "modpack download exceeds total size limit"));
          break;
        }
      if (run->in_flight > 0 && available < run->max_file_size)
        break;

      InstallFileOp *op = g_new0 (InstallFileOp, 1);

      op->run = modpack_install_run_ref (run);
      op->file_index = run->next_index++;
      op->max_size = MIN (available, run->max_file_size);
      run->reserved_download_bytes += op->max_size;
      run->in_flight++;
      modpack_install_dispatch_download (op);
    }

  modpack_install_run_unref (run);
}

static void
inventory_written (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                   gpointer user_data)
{
  InstallRun *run = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  if (run->manager == NULL)
    {
      nuvashalauncher_task_scope_set_check_cancellable (run->scope, FALSE);
      nuvashalauncher_task_scope_return_pointer (
        run->scope, g_steal_pointer (&run->temp), g_free);
      modpack_install_run_unref (run);
      return;
    }

  install_register (run);
}

static void
write_inventory (GTask *task, gpointer source G_GNUC_UNUSED,
                 gpointer data, GCancellable *cancellable)
{
  InstallRun *run = data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_modpack_write_inventory (run->pack, run->temp,
                                                cancellable, &error))
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
overrides_extracted (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  InstallRun *run = user_data;
  g_autoptr (GError) error = NULL;

  if (!extract_overrides_finish (result, &error))
    {
      modpack_install_fail (run, g_steal_pointer (&error));
      return;
    }

  g_autoptr (GTask) task = g_task_new (NULL, run->cancellable, inventory_written, run);
  g_task_set_task_data (task, run, NULL);
  g_task_run_in_thread (task, write_inventory);
}


static void
on_outer_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                    gpointer user_data)
{
  GCancellable *children = user_data;

  g_cancellable_cancel (children);
}

static NuvashaLauncherTaskScope *
install_async (gboolean staging, NuvashaLauncherModpack *modpack,
                           NuvashaLauncherInstanceManager *manager,
                           const char *name,
                           const char *directory,
                           const GPtrArray *optional_files,
                           NuvashaLauncherModpackProgressFunc progress,
                           GAsyncReadyCallback callback,
                           gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  NuvashaLauncherTaskScope *task_scope = scope;
  InstallRun *run = NULL;
  g_autofree char *parent = NULL;

  if (modpack == NULL || (staging ? directory == NULL : manager == NULL) || name == NULL || name[0] == '\0')
    {
      nuvashalauncher_task_scope_return_error_deferred (
        task_scope,
        g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                             NUVASHALAUNCHER_MODPACK_ERROR_FORMAT,
                             "the install is missing its modpack, its "
                             "manager or its name"));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  if (modpack->minecraft_version == NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (
        task_scope,
        g_error_new_literal (NUVASHALAUNCHER_MODPACK_ERROR,
                             NUVASHALAUNCHER_MODPACK_ERROR_LOADER,
                             "the dependencies were never read: call "
                             "nuvashalauncher_modpack_resolve() first"));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  run = g_new0 (InstallRun, 1);
  g_atomic_ref_count_init (&run->refs);

  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_modpack_downloads ();
  guint file_limit = settings != NULL
    ? g_settings_get_uint (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY)
    : NUVASHALAUNCHER_SETTINGS_DEFAULT_MODPACK_FILE_LIMIT_GIB;
  run->max_file_size = (goffset) file_limit * 1024 * 1024 * 1024;
  run->max_extracted_size = nuvashalauncher_modpack_get_content_limit ();

  run->pack = modpack;
  run->manager = manager != NULL ? g_object_ref (manager) : NULL;
  run->name = g_strdup (name);
  run->cancellable = g_object_ref (nuvashalauncher_task_scope_get_cancellable (task_scope));
  run->children_cancellable = g_cancellable_new ();
  run->cancel_handler = g_cancellable_connect (
    run->cancellable, G_CALLBACK (on_outer_cancelled),
    g_object_ref (run->children_cancellable), g_object_unref);
  run->progress = progress;
  run->progress_data = user_data;
  run->files = g_ptr_array_new ();
  run->used_urls = g_ptr_array_new_with_free_func (g_free);
  run->task = g_object_ref (task);
  run->scope = nuvashalauncher_task_scope_ref (task_scope);

  /* The target is what the manager would choose for the name, unless
   * the caller says where the instance is to go. */
  if (directory != NULL)
    run->target = g_strdup (directory);
  else
    run->target = nuvashalauncher_instance_manager_default_directory (manager, name);

  if (run->target == NULL || !g_path_is_absolute (run->target))
    {
      g_autoptr (GError) error = NULL;

      g_set_error_literal (&error, NUVASHALAUNCHER_MODPACK_ERROR,
                           NUVASHALAUNCHER_MODPACK_ERROR_IO,
                           "the directory of the instance is not usable");
      install_refuse (run, g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  /* What already runs in the chosen place is user data: never touch it. */
  if (manager != NULL && g_file_test (run->target, G_FILE_TEST_EXISTS))
    {
      g_autoptr (GError) error = NULL;

      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "a directory already exists at \"%s\"", run->target);
      install_refuse (run, g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  {
    g_autoptr (GPtrArray) required =
      nuvashalauncher_modpack_required_client_files (modpack);
    g_autoptr (GHashTable) seen_paths =
      g_hash_table_new (g_str_hash, g_str_equal);

    for (guint i = 0; i < required->len; i++)
      {
        NuvashaLauncherModpackFile *file = g_ptr_array_index (required, i);
        g_ptr_array_add (run->files, file);
        if (file->path != NULL)
          g_hash_table_add (seen_paths, file->path);
      }

    if (optional_files != NULL)
      {
        for (guint i = 0; i < optional_files->len; i++)
          {
            NuvashaLauncherModpackFile *file = g_ptr_array_index (optional_files, i);
            if (file->path != NULL && g_hash_table_contains (seen_paths, file->path))
              continue;
            g_ptr_array_add (run->files, file);
            if (file->path != NULL)
              g_hash_table_add (seen_paths, file->path);
          }
      }
  }

  run->total = run->files->len;
  run->current = 0;
  g_ptr_array_set_size (run->used_urls, run->files->len);

  /* Room for the tree the install is built in, next to where it ends
   * up: the final move is one rename on one filesystem. The parent is
   * made if it has to be; what is made stays. */
  parent = g_path_get_dirname (run->target);

  g_autoptr (GError) parent_error = NULL;
  if (!nuvashalauncher_fs_make_directory (parent, 0755, &parent_error))
    {
      g_autoptr (GError) error = NULL;

      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "a directory under the instance cannot be made: %s",
                   parent_error->message);
      install_refuse (run, g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  if (!has_space_for_listed_downloads (parent, run->files))
    {
      install_refuse (run, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NO_SPACE,
        _("There is not enough space for the modpack downloads on the destination drive.")));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  g_autoptr (GError) temp_error = NULL;
  run->temp = nuvashalauncher_fs_make_temporary_directory (parent, ".nuvashalauncher-modpack-XXXXXX",
                                               &temp_error);

  if (run->temp == NULL)
    {
      g_autoptr (GError) error = NULL;

      g_set_error (&error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO,
                   "the temporary directory cannot be made: %s",
                   temp_error->message);
      install_refuse (run, g_steal_pointer (&error));
      return nuvashalauncher_task_scope_ref (task_scope);
    }

  /* Validate the pack's loader before downloading files so an unknown or
   * unsupported loader fails fast. */
  install_validate_loader (run);
  return nuvashalauncher_task_scope_ref (task_scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modpack_install_async (NuvashaLauncherModpack *modpack,
                                      NuvashaLauncherInstanceManager *manager,
                                      const char *name, const char *directory,
                                      const GPtrArray *optional_files,
                                      NuvashaLauncherModpackProgressFunc progress,
                                      GAsyncReadyCallback callback, gpointer user_data)
{
  return install_async (FALSE, modpack, manager, name, directory, optional_files,
                        progress, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_modpack_stage_async (NuvashaLauncherModpack *modpack,
                                    const char *directory, const GPtrArray *optional_files,
                                    GAsyncReadyCallback callback, gpointer user_data)
{
  return install_async (TRUE, modpack, NULL, modpack != NULL ? modpack->name : NULL, directory, optional_files,
                        NULL, callback, user_data);
}

NuvashaLauncherInstance *
nuvashalauncher_modpack_install_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
