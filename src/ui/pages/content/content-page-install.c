/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-install-private.h"
#include "content/content-index.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

/* Internal install/download workflow for NuvashaLauncherContentPage. */

/* ---------------------------------------------------------- *
 * Writing files
 * ---------------------------------------------------------- */

void
content_install_file_free (InstallFile *file)
{
  if (file == NULL)
    return;

  g_free (file->url);
  g_free (file->filename);
  g_free (file->sha1);
  g_free (file->sha512);
  g_free (file->project_id);
  g_free (file->project_name);
  g_free (file->version_id);
  g_free (file->version_name);
  g_clear_pointer (&file->required_dependencies, g_ptr_array_unref);
  g_clear_pointer (&file->optional_dependencies, g_ptr_array_unref);
  g_clear_pointer (&file->incompatible_dependencies, g_ptr_array_unref);
  g_free (file->label);
  g_free (file->replaces);
  g_free (file);
}

/* The file of @version, named as it has to land in the folder. */
InstallFile *
content_install_file_of (NuvashaLauncherModrinthVersion *version, const char *replaces,
                 gboolean disabled, const char *project_name)
{
  NuvashaLauncherModrinthFile *file = nuvashalauncher_modrinth_version_primary_file (version);
  InstallFile *install = NULL;
  g_autofree char *name = NULL;
  g_autofree char *old_name = NULL;

  if (file == NULL)
    return NULL;

  install = g_new0 (InstallFile, 1);
  install->url = g_strdup (file->url);
  install->sha1 = g_strdup (file->sha1);
  install->sha512 = g_strdup (file->sha512);
  install->project_id = g_strdup (version->project_id);
  install->project_name = g_strdup (project_name);
  install->version_id = g_strdup (version->version_id);
  install->version_name = g_strdup (version->name);
  install->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  install->optional_dependencies = g_ptr_array_new_with_free_func (g_free);
  install->incompatible_dependencies = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; version->dependencies != NULL &&
                   i < version->dependencies->len; i++)
    {
      NuvashaLauncherModrinthDependency *dependency =
        g_ptr_array_index (version->dependencies, i);
      GPtrArray *target = dependency->type == NUVASHALAUNCHER_DEPENDENCY_REQUIRED
                            ? install->required_dependencies
                            : dependency->type == NUVASHALAUNCHER_DEPENDENCY_OPTIONAL
                                ? install->optional_dependencies
                                : dependency->type == NUVASHALAUNCHER_DEPENDENCY_INCOMPATIBLE
                                    ? install->incompatible_dependencies : NULL;
      if (target != NULL && dependency->project_id != NULL)
        g_ptr_array_add (target, g_strdup (dependency->project_id));
    }
  install->label = g_strdup (version->name);

  name = disabled ? nuvashalauncher_content_disabled_name (file->filename, FALSE)
                  : g_strdup (file->filename);
  install->filename = g_steal_pointer (&name);

  /* An update takes the place of the file it updates, unless it lands
   * under the very same name, in which case it has already replaced it
   * and there is nothing left to remove. */
  if (replaces != NULL)
    {
      old_name = g_path_get_basename (replaces);

      if (g_strcmp0 (old_name, install->filename) != 0)
        install->replaces = g_strdup (replaces);
    }

  return install;
}

 NuvashaLauncherContentFile *
installed_project_file (NuvashaLauncherContentPage *self, const char *project_id)
{
  if (self == NULL || project_id == NULL || self->installed.files == NULL)
    return NULL;

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);

      if (g_strcmp0 (file->project_id, project_id) == 0)
        return file;
    }

  return NULL;
}

void
remove_duplicate_project_files (NuvashaLauncherContentPage *self, const char *project_id,
                                const char *keep_path)
{
  if (self == NULL || project_id == NULL || self->installed.files == NULL)
    return;

  for (guint i = 0; i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *installed = g_ptr_array_index (self->installed.files, i);
      g_autoptr (GError) error = NULL;

      if (g_strcmp0 (installed->project_id, project_id) != 0 ||
          g_strcmp0 (installed->path, keep_path) == 0)
        continue;

       if (!nuvashalauncher_content_remove_file (installed->path, &error) &&
          !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
         {
           g_autofree char *message = g_strdup_printf (
             _("The duplicate file “%s” could not be removed: %s"),
             installed->path, nuvashalauncher_error_message (error));
           show_error (self, message, error);
         }
      else
        {
          g_autofree char *directory = content_page_base_directory (self);
          g_autofree char *filename = g_path_get_basename (installed->path);
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_content_index_remove_async (directory, self->type, filename,
                                            NULL, NULL), NULL);
        }
    }
}

/* A batch of files downloaded in parallel through the shared download
 * scheduler. The page is only weakly held: it can go away while files
 * are still on their way, and the folder is kept here so the download
 * finishes without it. */
typedef struct {
  NuvashaLauncherContentPage *page;
  gboolean owns_page;
  NuvashaLauncherInstance *instance;
  char *folder;           /* where the files go, kept for the whole run */
  GPtrArray *files;       /* InstallFile* */
  guint in_flight;
  guint completed;
  gboolean failed;
  gboolean cancelled;
  GError *first_error;
  GCancellable *outer_cancellable;
  GCancellable *update_cancellable;
  GCancellable *children_cancellable;
  GCancellable *picker_cancellable;
  gulong picker_cancel_handler;
  gulong cancel_handler;
  gulong update_cancel_handler;
  NuvashaLauncherDownload *download;  /* the manager's entry, held while the run lives */
  ContentInstallFinishedFunc on_finished;
  gpointer on_finished_data;
  GDestroyNotify on_finished_destroy;
} FetchRun;

typedef struct {
  FetchRun *run;
  InstallFile *file; /* borrowed from run->files */
} FetchFileOp;

static void
on_fetch_outer_cancelled (GCancellable *cancellable G_GNUC_UNUSED,
                          gpointer user_data)
{
  GCancellable *children = user_data;
  g_cancellable_cancel (children);
}

static void
fetch_notify (FetchRun *run, gboolean success)
{
  if (run->on_finished != NULL)
    {
      ContentInstallFinishedFunc cb = run->on_finished;
      gpointer data = run->on_finished_data;
      run->on_finished = NULL;
      cb (success, data);
    }
}

static void
fetch_free (FetchRun *run)
{
  if (run->instance != NULL)
    {
      nuvashalauncher_instance_track_file_change (run->instance, FALSE);
      g_clear_object (&run->instance);
    }
  fetch_notify (run, FALSE);

  if (run->on_finished_destroy != NULL)
    {
      GDestroyNotify destroy = run->on_finished_destroy;
      gpointer data = run->on_finished_data;
      run->on_finished_destroy = NULL;
      run->on_finished_data = NULL;
      destroy (data);
    }

  if (run->outer_cancellable != NULL && run->cancel_handler != 0)
    g_cancellable_disconnect (run->outer_cancellable, run->cancel_handler);
  run->cancel_handler = 0;

  if (run->update_cancellable != NULL && run->update_cancel_handler != 0)
    g_cancellable_disconnect (run->update_cancellable, run->update_cancel_handler);
  run->update_cancel_handler = 0;

  if (run->picker_cancel_handler != 0)
    g_cancellable_disconnect (run->picker_cancellable, run->picker_cancel_handler);
  g_clear_object (&run->picker_cancellable);

  if (run->owns_page)
    g_clear_object (&run->page);
  else if (run->page != NULL)
    g_object_remove_weak_pointer (G_OBJECT (run->page), (gpointer *) &run->page);

  if (run->download != NULL)
    nuvashalauncher_download_finish (run->download);

  g_clear_object (&run->outer_cancellable);
  g_clear_object (&run->update_cancellable);
  g_clear_object (&run->children_cancellable);
  g_clear_error (&run->first_error);
  g_clear_object (&run->download);
  g_free (run->folder);
  g_clear_pointer (&run->files, g_ptr_array_unref);
  g_free (run);
}

static void
fetch_finish_all (FetchRun *run)
{
  NuvashaLauncherContentPage *self = run->page;

  if (run->failed)
    {
      if (self != NULL)
        {
          if (run->update_cancellable != NULL &&
              run->update_cancellable == self->installed.update_cancellable)
            nuvashalauncher_content_page_update_failed (self, run->completed > 0);

          if (!run->cancelled && run->first_error != NULL)
            show_error (self, _("The file could not be installed"), run->first_error);
        }

      fetch_free (run);
      return;
    }

  fetch_notify (run, TRUE);

  if (self != NULL)
    {
      if (run->update_cancellable != NULL &&
          run->update_cancellable == self->installed.update_cancellable)
        update_batch_next (self);
      else
        reload_installed (self);
    }

  fetch_free (run);
}

static void
fetch_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  FetchFileOp *op = user_data;
  FetchRun *run = op->run;
  InstallFile *file = op->file;
  g_autoptr (GError) error = NULL;
  gboolean ok = nuvashalauncher_download_file_finish (result, &error);

  g_free (op);
  run->in_flight--;

  /* A download that fails or is cancelled wrote nothing: a file only
   * reaches the folder complete and verified. */
  if (!ok)
    {
      gboolean cancelled = g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                                            NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED) ||
                           g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);

      if (!run->failed)
        {
          run->failed = TRUE;
          run->cancelled = cancelled;
          if (!cancelled)
            run->first_error = g_steal_pointer (&error);
          if (run->children_cancellable != NULL)
            g_cancellable_cancel (run->children_cancellable);
        }
      else if (cancelled && run->first_error == NULL)
        {
          run->cancelled = TRUE;
        }

      if (run->in_flight == 0)
        fetch_finish_all (run);
      return;
    }

  run->completed++;

  /* Update the header progress after each file completes. */
  if (run->download != NULL)
    nuvashalauncher_download_set_progress (run->download, run->completed, run->files->len);
  /* The new version is in place, so the file it replaces can go. */
  if (file != NULL && file->replaces != NULL)
    {
       if (!nuvashalauncher_content_remove_file (file->replaces, NULL) && run->page != NULL)
         {
           g_autofree char *message = g_strdup_printf (
             _("The replaced file “%s” could not be removed"),
             file->replaces);
           show_toast (run->page, message);
         }
    }

  if (run->page != NULL && run->page->instance != NULL && file != NULL)
    {
      g_autofree char *keep = g_build_filename (run->folder, file->filename,
                                                 NULL);

      remove_duplicate_project_files (run->page, file->project_id, keep);

      {
        g_autofree char *instance_directory = content_page_base_directory (run->page);
        g_autofree char *plain_name = nuvashalauncher_content_disabled_name (file->filename, TRUE);
        NuvashaLauncherContentIndexEntry entry = { 0 };
        g_autoptr (GFile) installed_gfile = g_file_new_for_path (keep);
        g_autoptr (GFileInfo) installed_info = g_file_query_info (
          installed_gfile,
          G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
          G_FILE_QUERY_INFO_NONE, NULL, NULL);
        entry.filename = plain_name;
        if (installed_info != NULL)
          {
            entry.size = (guint64) g_file_info_get_size (installed_info);
            g_autoptr (GDateTime) dt = g_file_info_get_modification_date_time (installed_info);
            if (dt != NULL)
              entry.mtime_usec = g_date_time_to_unix (dt) * G_USEC_PER_SEC +
                                 g_date_time_get_microsecond (dt);
          }
        entry.hash = file->sha1;
        entry.hash512 = file->sha512;
        entry.download_url = file->url;
        entry.env_client = "required";
        entry.env_server = run->page->type == NUVASHALAUNCHER_CONTENT_MOD
                             ? "required" : "unsupported";
        gboolean is_cf = run->page->browse.use_curseforge;
        if (file->project_id != NULL && file->project_id[0] != '\0')
          {
            char *end = NULL;
            gint64 pid = g_ascii_strtoll (file->project_id, &end, 10);
            is_cf = (end != file->project_id && *end == '\0' && pid > 0);
          }
        entry.provider = is_cf ? "CurseForge" : "Modrinth";
        entry.project_id = file->project_id;
        entry.project_name = file->project_name;
        entry.icon_url = file->project_id != NULL && run->page->browse.model != NULL
                           ? g_hash_table_lookup (run->page->browse.model->project_icons,
                                                  file->project_id)
                           : NULL;
        entry.version_id = file->version_id;
        entry.version_name = file->version_name;
        if (run->page->type != NUVASHALAUNCHER_CONTENT_MOD)
          {
            entry.required_dependencies = file->required_dependencies;
            entry.optional_dependencies = file->optional_dependencies;
            entry.incompatible_dependencies = file->incompatible_dependencies;
          }
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_content_index_update_async (instance_directory,
                                          run->page->type, &entry, NULL, NULL),
          nuvashalauncher_download_get_cancellable (run->download));
      }
    }

  if (run->in_flight == 0)
    fetch_finish_all (run);
}

static void
on_world_launch_during_fetch (NuvashaLauncher *launcher G_GNUC_UNUSED,
                              NuvashaLauncherLaunchState state,
                              const char *detail G_GNUC_UNUSED, gpointer user_data)
{
  if (nuvashalauncher_launch_state_is_busy (state))
    g_cancellable_cancel (user_data);
}

static void
fetch_start_all (FetchRun *run)
{
  NuvashaLauncherContentPage *self = run->page;

  if (self != NULL && !content_page_can_edit (self))
    {
      if (self->install_model->updating)
        nuvashalauncher_content_page_update_failed (self, FALSE);
      fetch_free (run);
      return;
    }

  if (run->files == NULL || run->files->len == 0)
    {
      fetch_finish_all (run);
      return;
    }

  {
    g_autoptr (GError) error = NULL;

    if (!nuvashalauncher_content_ensure_folder (run->folder, &error))
      {
        if (self != NULL)
          {
            if (self->install_model->updating)
              nuvashalauncher_content_page_update_failed (self, FALSE);
            show_error (self, _("The folder cannot be created"), error);
          }

        fetch_free (run);
        return;
      }
  }

  if (self != NULL && self->instance != NULL)
    {
      run->instance = g_object_ref (self->instance);
      nuvashalauncher_instance_track_file_change (run->instance, TRUE);
    }

  run->children_cancellable = g_cancellable_new ();
  if (self != NULL && self->world_launcher != NULL)
    g_signal_connect_object (self->world_launcher, "state",
                             G_CALLBACK (on_world_launch_during_fetch),
                             run->children_cancellable, 0);
  run->outer_cancellable = g_object_ref (nuvashalauncher_download_get_cancellable (run->download));
  run->cancel_handler = g_cancellable_connect (
    run->outer_cancellable, G_CALLBACK (on_fetch_outer_cancelled),
    run->children_cancellable, NULL);
  if (run->picker_cancellable != NULL)
    run->picker_cancel_handler = g_cancellable_connect (
      run->picker_cancellable, G_CALLBACK (on_fetch_outer_cancelled),
      run->children_cancellable, NULL);
  if (self != NULL && self->install_model->updating &&
      self->installed.update_cancellable != NULL)
    {
      run->update_cancellable = g_object_ref (self->installed.update_cancellable);
      run->update_cancel_handler = g_cancellable_connect (
        run->update_cancellable, G_CALLBACK (on_fetch_outer_cancelled),
        run->children_cancellable, NULL);
    }

  g_autoptr (GPtrArray) blocked_names = g_ptr_array_new ();

  for (guint i = 0; i < run->files->len; i++)
    {
      InstallFile *file = g_ptr_array_index (run->files, i);
      g_autofree char *path = g_build_filename (run->folder, file->filename, NULL);

      if (file->url == NULL || file->url[0] == '\0')
        {
          g_ptr_array_add (blocked_names,
                           file->project_name != NULL ? file->project_name : file->filename);
          continue;
        }

      FetchFileOp *op = g_new0 (FetchFileOp, 1);
      op->run = run;
      op->file = file;
      run->in_flight++;

      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (), file->url, path,
          file->sha1, G_CHECKSUM_SHA1, NULL, fetch_ready, op),
        run->children_cancellable);
    }

  if (blocked_names->len > 0 && run->page != NULL)
    {
      g_autofree char *body = NULL;
      if (blocked_names->len == 1)
        {
          body = g_strdup_printf (
            _("The author of \"%s\" disabled third-party downloads on CurseForge. "
              "Download it manually from CurseForge and drop the file into your instance folder."),
            (const char *) g_ptr_array_index (blocked_names, 0));
        }
      else
        {
          g_autoptr (GString) list = g_string_new (NULL);
          for (guint i = 0; i < blocked_names->len; i++)
            {
              if (i > 0)
                g_string_append (list, ", ");
              g_string_append (list, g_ptr_array_index (blocked_names, i));
            }
          body = g_strdup_printf (
            _("The authors of these projects disabled third-party downloads on CurseForge: %s. "
              "Download them manually from CurseForge and drop the files into your instance folder."),
            list->str);
        }
      AdwDialog *alert = adw_alert_dialog_new (_("Manual Download Required"), body);
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
      adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
      adw_dialog_present (alert, GTK_WIDGET (run->page));
    }

  if (run->in_flight == 0)
    fetch_finish_all (run);
}

static NuvashaLauncherDownloadKind
content_download_kind (NuvashaLauncherContentType type)
{
  switch (type)
    {
    case NUVASHALAUNCHER_CONTENT_RESOURCE_PACK:
      return NUVASHALAUNCHER_DOWNLOAD_RESOURCE_PACK;

    case NUVASHALAUNCHER_CONTENT_SHADER_PACK:
      return NUVASHALAUNCHER_DOWNLOAD_SHADER;

    case NUVASHALAUNCHER_CONTENT_DATAPACK:
      return NUVASHALAUNCHER_DOWNLOAD_DATAPACK;

    case NUVASHALAUNCHER_CONTENT_MOD:
    default:
      return NUVASHALAUNCHER_DOWNLOAD_MOD;
    }
}

void
content_install_start_fetch_with_callback (NuvashaLauncherContentPage *self,
                           GPtrArray *files,
                           GCancellable *cancellable,
                           ContentInstallFinishedFunc on_finished,
                           gpointer user_data,
                           GDestroyNotify destroy_data)
{
  FetchRun *run = g_new0 (FetchRun, 1);
  guint count = files != NULL ? files->len : 0;

  run->page = self;
  run->owns_page = self->install_model->updating;
  if (run->owns_page)
    g_object_ref (self);
  else
    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &run->page);
  run->files = files;
  if (cancellable != NULL)
    run->picker_cancellable = g_object_ref (cancellable);
  run->folder = g_strdup (self->folder);
  run->on_finished = on_finished;
  run->on_finished_data = user_data;
  run->on_finished_destroy = destroy_data;

  {
    const char *title = NULL;

    if (files != NULL && files->len > 0)
      title = ((InstallFile *) g_ptr_array_index (files, 0))->label;

    if (title == NULL)
       title = _("Content");

    /* Keep our own reference: nuvashalauncher_download_finish() removes the manager's
       reference when the run ends, while fetch_free() still releases the
       reference held by the run below. */
    run->download = g_object_ref (
        nuvashalauncher_downloads_add (content_download_kind (self->type), title));
     nuvashalauncher_download_set_detail (run->download, _("Installing"));
    nuvashalauncher_download_set_progress (run->download, 0, count);
  }

  fetch_start_all (run);
}

/* Takes the files of an install and writes them in order. The run owns
 * @files from here. */
void
content_install_start_fetch (NuvashaLauncherContentPage *self, GPtrArray *files)
{
  content_install_start_fetch_with_callback (self, files, NULL, NULL, NULL, NULL);
}

