/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download-modpack-dialog-private.h"
#include "content/content-index.h"
#include "curseforge/curseforge.h"
#include "modpack/modpack-curseforge.h"
#include "util/fs.h"

#include "download/download.h"
#include "download/downloads.h"
#include "util/errors.h"
#include "util/i18n.h"
#include "util/task.h"
#include "modpack/modpack.h"
#include "util/fs.h"
#include "widgets/icons.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static char *
create_private_pack_temp_path (GError **error)
{
  g_autofree char *cache_dir = g_build_filename (
    g_get_user_cache_dir (), "nuvashalauncher", NULL);
  if (g_mkdir_with_parents (cache_dir, 0700) != 0)
    {
      int saved = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved),
                   "cannot create cache directory: %s",
                   g_strerror (saved));
      return NULL;
    }

  g_autofree char *template = g_build_filename (
    cache_dir, "nuvashalauncher-pack-XXXXXX.mrpack", NULL);
  int fd = g_mkstemp_full (template, 0, 0600);
  if (fd < 0)
    {
      int saved = errno;
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved),
                   "cannot create a temporary modpack file: %s",
                   g_strerror (saved));
      return NULL;
    }

  close (fd);
  nuvashalauncher_fs_unlink (template, NULL);
  return g_steal_pointer (&template);
}

static char *
unique_instance_name (NuvashaLauncherInstanceManager *manager,
                      const char                     *base_name)
{
  if (manager == NULL || base_name == NULL || *base_name == '\0')
    return g_strdup (base_name != NULL && *base_name != '\0' ? base_name : "modpack");

  GListStore *store = nuvashalauncher_instance_manager_get_instances (manager);
  guint n = store != NULL ? g_list_model_get_n_items (G_LIST_MODEL (store)) : 0;
  g_autoptr (GHashTable) existing =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  for (guint i = 0; i < n; i++)
    {
      g_autoptr (NuvashaLauncherInstance) inst =
        g_list_model_get_item (G_LIST_MODEL (store), i);
      g_autofree char *inst_name = NULL;
      g_object_get (inst, "name", &inst_name, NULL);
      if (inst_name != NULL)
        g_hash_table_add (existing, g_steal_pointer (&inst_name));
    }

  if (!g_hash_table_contains (existing, base_name))
    return g_strdup (base_name);

  for (guint suffix = 2; suffix < 10000; suffix++)
    {
      g_autofree char *candidate = g_strdup_printf ("%s (%u)", base_name, suffix);
      if (!g_hash_table_contains (existing, candidate))
        return g_steal_pointer (&candidate);
    }

  return g_strdup (base_name);
}

static void on_pack_downloaded (GObject *, GAsyncResult *, gpointer);
static GtkWidget *build_optional_page (NuvashaLauncherDownloadModpackDialog *, GPtrArray *);
static void on_optional_cancel (GtkButton *, gpointer);
static void on_optional_install (GtkButton *, gpointer);

/* ---------------------------------------------------------- *
 * The pack fetched and the pack installed
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  NuvashaLauncherTaskScope *scope;
} ModpackInstallIconData;

static void
on_modpack_install_icon_finished (GObject *source G_GNUC_UNUSED,
                                  GAsyncResult *result,
                                  gpointer user_data)
{
  ModpackInstallIconData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *path = nuvashalauncher_icon_load_finish (result, &error);

  if (path != NULL && nuvashalauncher_modpack_icon_is_regular (path))
    nuvashalauncher_modpack_install_icon (data->manager, data->instance, path, NULL);

  g_clear_object (&data->manager);
  g_clear_object (&data->instance);
  if (data->scope != NULL)
    nuvashalauncher_task_scope_unref (data->scope);
  g_free (data);
}

/* References held by a background install so callbacks remain valid after
 * the dialog closes. */
typedef struct {
  NuvashaLauncherDownloadModpackDialog *dialog;
  NuvashaLauncherDownload *download;
  NuvashaLauncherTaskScope *operation;
  NuvashaLauncherInstanceManager *manager;
  char *icon_path;
  char *icon_url;
} InstallJob;

static void
install_job_free (InstallJob *job)
{
  g_clear_object (&job->dialog);
  g_clear_object (&job->download);
  g_clear_object (&job->manager);
  g_clear_pointer (&job->icon_path, g_free);
  g_clear_pointer (&job->icon_url, g_free);
  if (job->operation != NULL)
    nuvashalauncher_task_scope_unref (job->operation);
  g_free (job);
}

static void
on_install_progress (guint done,
                     guint total,
  const char *path,
                     gpointer user_data)
{
  InstallJob *job = user_data;

  /* The install's "n of m files" appears in the header; a NULL
   * path marks the transition from downloading to extraction. */
  if (path == NULL)
    nuvashalauncher_download_set_detail (job->download, _("Extracting files"));
  nuvashalauncher_download_set_progress (job->download, done, total);
}

void
remove_pack_file (NuvashaLauncherDownloadModpackDialog *self)
{
  if (!self->imported && self->pack_path != NULL)
    {
      nuvashalauncher_modpack_remove_archive (self->pack_path, NULL);
      g_clear_pointer (&self->pack_path, g_free);
    }
}

static void
on_install_done (GObject *source G_GNUC_UNUSED,
                 GAsyncResult *result,
                 gpointer user_data)
{
  InstallJob *job = user_data;
  NuvashaLauncherDownloadModpackDialog *self = job->dialog;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  instance = nuvashalauncher_modpack_install_finish (result, &error);

  /* The entry leaves the header's dropdown whether it worked or not, and
     the compressed pack it came from goes with it. */
  nuvashalauncher_download_finish (job->download);
  nuvashalauncher_task_scope_unref (job->operation);
  job->operation = NULL;
  remove_pack_file (self);

  if (instance == NULL)
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        {
          gboolean local_error =
            g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO) ||
            g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE);

          g_warning ("Modpack %s failed (%s:%d): %s", self->imported ? "import" : "install",
                     g_quark_to_string (error->domain), error->code,
                     local_error ? error->message : nuvashalauncher_error_message (error));
          if (!self->closed)
            {
              self->fail_is_install = TRUE;
              push_failure (self, _("Could not install the modpack"), error,
                            G_CALLBACK (on_error_retry_install));
            }
          else
            nuvashalauncher_ui_show_error (NULL, _("Could not install the modpack"), error);
        }

      install_job_free (job);
      return;
    }

  nuvashalauncher_modpack_identify_publication (instance);

  /* The instance owns its icon. Never leave its property pointing into the
     shared cache, because cache cleanup is allowed to remove that tree. */
  if (instance != NULL)
    {
      const char *icon_path = job->icon_path != NULL ? job->icon_path : self->icon_path;
      const char *icon_url = job->icon_url != NULL ? job->icon_url : self->icon_url;
      NuvashaLauncherInstanceManager *manager = job->manager != NULL ? job->manager : self->manager;

      if (nuvashalauncher_modpack_icon_is_regular (icon_path))
        {
          if (!nuvashalauncher_modpack_install_icon (manager, instance, icon_path, &error))
            if (!self->closed)
              push_failure (self, _("Could not copy the instance icon"), error,
                            G_CALLBACK (on_error_back));
        }
      else if (icon_url != NULL && *icon_url != '\0')
        {
          ModpackInstallIconData *data = g_new0 (ModpackInstallIconData, 1);
          data->manager = g_object_ref (manager);
          data->instance = g_object_ref (instance);
          data->scope = nuvashalauncher_icon_load_async (icon_url,
                                                         on_modpack_install_icon_finished,
                                                         data);
        }
    }

  install_job_free (job);
}

void
start_install (NuvashaLauncherDownloadModpackDialog *self)
{
  g_autoptr (GPtrArray) chosen = NULL;
  const char *name = NULL;
  const char *directory = NULL;

  g_return_if_fail (self->modpack != NULL);

  name = self->instance_name;

  if (name == NULL || *name == '\0')
    name = self->modpack->name;

  if (name == NULL || *name == '\0')
    name = self->project != NULL && self->project->title != NULL
           ? self->project->title
           : "modpack";

  g_autofree char *final_name = unique_instance_name (self->manager, name);
  name = final_name;

  directory = self->directory; /* NULL means: the manager's default */

  /* the user's selections for the optional files. A closed dialog has
     none left to read (its switches are gone), so what the pack requires
     is what is installed. */
  chosen = g_ptr_array_new ();

  if (!self->closed && self->opt_switch_rows != NULL)
    {
      for (guint i = 0; i < self->opt_switch_rows->len; i++)
        {
          AdwSwitchRow *row = ADW_SWITCH_ROW (
            g_ptr_array_index (self->opt_switch_rows, i));

          if (adw_switch_row_get_active (row))
            {
              NuvashaLauncherModpackFile *file = g_ptr_array_index (self->opt_files, i);

              g_ptr_array_add (chosen, file);
            }
        }
    }

  {
    InstallJob *job = g_new0 (InstallJob, 1);
    NuvashaLauncherDownload *download = self->pack_download;

    /* The same header entry carries on from the compressed pack into the
       extract: it is one operation with two phases. */
    if (download == NULL)
      download = nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name);

    nuvashalauncher_download_set_detail (
      download, self->modpack->files->len > 0 ? _("Downloading files")
                                              : _("Extracting files"));

    job->dialog = g_object_ref (self);
    job->download = g_object_ref (download);
    if (self->manager != NULL)
      job->manager = g_object_ref (self->manager);
    job->icon_path = g_strdup (self->icon_path);
    job->icon_url = g_strdup (self->icon_url);

    job->operation = nuvashalauncher_modpack_install_async (
      self->modpack, self->manager, name, directory, chosen,
      on_install_progress, on_install_done, job);

    /* The × on the header entry is what the user reaches for to stop this,
       so the install follows that entry's cancellable. */
    nuvashalauncher_task_scope_follow_cancellable (job->operation,
                                       nuvashalauncher_download_get_cancellable (download));
  }
}

static GtkWidget *
build_optional_page (NuvashaLauncherDownloadModpackDialog *self,
                     GPtrArray *optional_files)
{
  g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-optional.ui");
  AdwPreferencesGroup *heading = ADW_PREFERENCES_GROUP (
    adw_preferences_group_new ());
  GtkButton *cancel = GTK_BUTTON (gtk_builder_get_object (builder, "cancel-button"));
  GtkButton *install = GTK_BUTTON (gtk_builder_get_object (builder, "install-button"));
  GtkWidget *page = GTK_WIDGET (g_object_ref (
    gtk_builder_get_object (builder, "page")));
  AdwPreferencesPage *page_holder = ADW_PREFERENCES_PAGE (
    gtk_builder_get_object (builder, "page-holder"));

  adw_preferences_group_set_title (heading,
                                   _("Optional files"));
  adw_preferences_group_set_description (
    heading,
    _("The pack lists these files but says they are not needed. Nothing of "
      "them is installed unless you ask. Default is off"));

  g_clear_pointer (&self->opt_switch_rows, g_ptr_array_unref);
  self->opt_switch_rows = g_ptr_array_new ();
  g_clear_pointer (&self->opt_files, g_ptr_array_unref);
  self->opt_files = g_ptr_array_new_with_free_func (NULL);

  for (guint i = 0; i < optional_files->len; i++)
    {
      NuvashaLauncherModpackFile *file = g_ptr_array_index (optional_files, i);
      AdwSwitchRow *row = ADW_SWITCH_ROW (adw_switch_row_new ());

      adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), file->path);
      adw_switch_row_set_active (ADW_SWITCH_ROW (row), FALSE);
      gtk_widget_add_css_class (GTK_WIDGET (row), "dim-label");

      adw_preferences_group_add (heading, GTK_WIDGET (row));
      g_ptr_array_add (self->opt_switch_rows, row);
      g_ptr_array_add (self->opt_files, file);
    }

  gtk_widget_add_css_class (GTK_WIDGET (install), "suggested-action");

  g_signal_connect_object (cancel, "clicked", G_CALLBACK (on_optional_cancel),
                           self, 0);
  g_signal_connect_object (install, "clicked", G_CALLBACK (on_optional_install),
                           self, 0);

  adw_preferences_page_add (page_holder, heading);

  return page;
}

static void
on_optional_cancel (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  dialog_details_show_again (self);
}

static void
on_optional_install (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  /* Pop ourselves off so the installing page is showing when
   * the install clocks in with the downloading files. */
  adw_navigation_view_pop (ADW_NAVIGATION_VIEW (self->nav));

  start_install (self);
}

/* The name the pack gives itself is what the instance follows. The name
 * field shows the Modrinth project title until the pack is read; a field
 * still holding that title, or holding nothing, is replaced by the pack's
 * own name. A name the user typed is kept exactly as typed. */
static void
adopt_pack_name (NuvashaLauncherDownloadModpackDialog *self)
{
  const char *pack_name = self->modpack != NULL ? self->modpack->name : NULL;
  const char *typed = NULL;

  if (pack_name == NULL || *pack_name == '\0')
    return;

  if (self->name_entry != NULL)
    {
      typed = gtk_editable_get_text (GTK_EDITABLE (self->name_entry));

      if (typed != NULL && *typed != '\0' &&
          g_strcmp0 (typed, self->project != NULL ? self->project->title : NULL)
            != 0)
        return;

      gtk_editable_set_text (GTK_EDITABLE (self->name_entry), pack_name);
    }

  if (self->instance_name == NULL || *self->instance_name == '\0' ||
      g_strcmp0 (self->instance_name,
                 self->project != NULL ? self->project->title : NULL) == 0)
    {
      g_free (self->instance_name);
      self->instance_name = g_strdup (pack_name);
    }
}

/* What the pack file weighs as it arrives, e.g. "312.4/500.0 MB". The
 * manager entry formats it; the dialog only hands the numbers over. */
static void
on_pack_progress (goffset bytes_done, goffset total, gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);

  if (self->pack_download != NULL)
    nuvashalauncher_download_set_bytes (self->pack_download, (guint64) bytes_done,
                            total > 0 ? (guint64) total : 0);
}

static void
on_pack_downloaded (GObject *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (!g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                            NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED))
        {
          /* A pack that failed after the dialog was closed has nowhere
             to say so; the reason goes to the journal and the entry
             leaves the header. */
          if (!self->closed)
            {
              self->fail_is_install = FALSE;
               push_failure (self, _("Pack could not be fetched"), error,
                          G_CALLBACK (on_error_retry_fetch));
            }
          else
             g_warning ("%s", nuvashalauncher_error_message (error));
        }

      if (self->pack_download != NULL)
        nuvashalauncher_download_finish (self->pack_download);
      remove_pack_file (self);

      operation_done (user_data);
      return;
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (self->pack_path, on_pack_parsed,
                                    user_data),
    self->pack_download != NULL
      ? nuvashalauncher_download_get_cancellable (self->pack_download) : self->fetch);
}

void
on_pack_parsed (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  NuvashaLauncherDownloadModpackDialog *self = NUVASHALAUNCHER_DOWNLOAD_MODPACK_DIALOG (user_data);
  g_autoptr (GError) error = NULL;

  g_clear_pointer (&self->modpack, nuvashalauncher_modpack_free);
  self->modpack = nuvashalauncher_modpack_new_from_zip_finish (result, &error);

  if (self->modpack == NULL)
    {
      if (!self->closed)
        {
          self->fail_is_install = FALSE;
           push_failure (self, _("Invalid pack"), error,
                      G_CALLBACK (on_error_retry_fetch));
        }
      else
         g_warning ("%s", nuvashalauncher_error_message (error));

      if (self->pack_download != NULL)
        nuvashalauncher_download_finish (self->pack_download);
      remove_pack_file (self);

      operation_done (user_data);
      return;
    }

  if (!nuvashalauncher_modpack_resolve (self->modpack, &error))
    {
      if (!self->closed)
        {
          self->fail_is_install = FALSE;
           push_failure (self, _("Could not install the modpack"),
                       error, G_CALLBACK (on_error_retry_fetch));
        }
      else
         g_warning ("%s", nuvashalauncher_error_message (error));

      if (self->pack_download != NULL)
        nuvashalauncher_download_finish (self->pack_download);
      remove_pack_file (self);

      operation_done (user_data);
      return;
    }

  /* The pack is known now, so the instance takes its name. A closed
     dialog has no name field left; the name is kept all the same. */
  adopt_pack_name (self);

  {
    g_autoptr (GPtrArray) optional =
      nuvashalauncher_modpack_optional_client_files (self->modpack);

    /* Only a dialog that is still there can ask which optional files to
       take; a pack that arrived after it was closed installs what the
       pack requires. */
    /* A local import is intentionally headless: the dialog is never
     * presented, so there is no optional-file page for the user to answer.
     * Install the required files and overrides directly, leaving optional
     * entries out just as the closed-dialog path does. */
    if (!self->imported && !self->closed && optional->len > 0)
      {
        GtkWidget *page = build_optional_page (self, optional);

        adw_navigation_view_push (ADW_NAVIGATION_VIEW (self->nav),
                                  ADW_NAVIGATION_PAGE (page));
        g_object_unref (page);
        operation_done (user_data);
        return;
      }
  }

  /* start_install holds its own reference from here on. Take it before
     this callback gives back the one it holds, so a dialog that is
     already closed is not freed under the install it just started. */
  start_install (self);
  operation_done (user_data);
}

gboolean
dialog_start_features (NuvashaLauncherDownloadModpackDialog *self)
{
  NuvashaLauncherModrinthFile *file = NULL;

  if (self->version == NULL || self->version->files == NULL)
    return FALSE;

  for (guint i = 0; i < self->version->files->len; i++)
    {
      NuvashaLauncherModrinthFile *candidate = g_ptr_array_index (self->version->files, i);

      if (candidate->filename != NULL &&
          g_str_has_suffix (candidate->filename, ".mrpack"))
        {
          file = candidate;
          break;
        }
    }

  if (file == NULL)
    {
      self->fail_is_install = FALSE;
       push_error (self, _("This version has no pack file"),
                   _("This project publishes no pack file Nuvasha Launcher can install."),
                  G_CALLBACK (on_error_retry_fetch));
      return FALSE;
    }

  /* The pack itself is a download like any other: it goes into the
     header's dropdown and the spinner, and its × cancels it. */
  if (self->pack_download != NULL)
    {
      g_object_remove_weak_pointer (G_OBJECT (self->pack_download),
                                    (gpointer *) &self->pack_download);
      nuvashalauncher_download_finish (self->pack_download);
      self->pack_download = NULL;
    }

  {
    const char *name = self->instance_name;

    if (name == NULL || *name == '\0')
      name = self->project != NULL ? self->project->title : NULL;

    if (name == NULL || *name == '\0')
      name = "modpack";

    self->pack_download = nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name);
  }

  nuvashalauncher_download_set_detail (self->pack_download, _("Downloading modpack"));
  g_object_add_weak_pointer (G_OBJECT (self->pack_download),
                             (gpointer *) &self->pack_download);

  {
    g_autoptr (GError) error = NULL;
    g_autofree char *template = create_private_pack_temp_path (&error);

    if (template == NULL)
      {
        if (self->pack_download != NULL)
          {
            g_object_remove_weak_pointer (G_OBJECT (self->pack_download),
                                          (gpointer *) &self->pack_download);
            nuvashalauncher_download_finish (self->pack_download);
            self->pack_download = NULL;
          }

        push_failure (self, _("Pack could not be fetched"),
                    error, G_CALLBACK (on_error_retry_fetch));
        return FALSE;
      }

    g_free (self->pack_path);
    self->pack_path = g_steal_pointer (&template);

    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_download_file_async (nuvashalauncher_downloads_get_service (), file->url, self->pack_path, file->sha1,
                               G_CHECKSUM_SHA1, on_pack_progress,
                               on_pack_downloaded, g_object_ref (self)),
      nuvashalauncher_download_get_cancellable (self->pack_download));
  }

  return TRUE;
}

/* Self-contained direct modpack install used by the version picker:
 * keeps the dialog open, skips confirmation popups, and notifies the
 * caller when the install completes or fails. */
typedef struct {
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherDownload *download;
  NuvashaLauncherModpack *modpack;
  NuvashaLauncherTaskScope *operation;
  char *pack_path;
  char *instance_name;
  char *icon_url;
  char *project_id;
  char *version_id;
  char *version_name;
  char *summary;
  ModpackInstallFinishedFunc on_finished;
  gpointer user_data;
  GDestroyNotify destroy_data;
} DirectModpackJob;

static void
direct_modpack_job_finish (DirectModpackJob *job, gboolean success)
{
  if (job == NULL)
    return;

  if (job->pack_path != NULL)
    {
      nuvashalauncher_modpack_remove_archive (job->pack_path, NULL);
      g_clear_pointer (&job->pack_path, g_free);
    }

  if (job->download != NULL)
    {
      nuvashalauncher_download_finish (job->download);
      g_clear_object (&job->download);
    }

  if (job->operation != NULL)
    {
      nuvashalauncher_task_scope_unref (job->operation);
      job->operation = NULL;
    }

  if (job->on_finished != NULL)
    job->on_finished (success, job->user_data);

  if (job->destroy_data != NULL && job->user_data != NULL)
    job->destroy_data (job->user_data);

  g_clear_pointer (&job->modpack, nuvashalauncher_modpack_free);
  g_clear_object (&job->manager);
  g_free (job->instance_name);
  g_free (job->icon_url);
  g_free (job->project_id);
  g_free (job->version_id);
  g_free (job->version_name);
  g_free (job->summary);
  g_free (job);
}

static void
on_direct_install_progress (guint done, guint total, const char *path, gpointer user_data)
{
  DirectModpackJob *job = user_data;

  if (job->download == NULL)
    return;

  if (path == NULL)
    nuvashalauncher_download_set_detail (job->download, _("Extracting files"));
  nuvashalauncher_download_set_progress (job->download, done, total);
}

static void
on_direct_install_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_modpack_install_finish (result, &error);

  if (instance == NULL)
    {
      if (error != NULL &&
          !g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR,
                            NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED) &&
          !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("%s", nuvashalauncher_error_message (error));

      direct_modpack_job_finish (job, FALSE);
      return;
    }

  nuvashalauncher_modpack_identify_publication (instance);

  if (job->icon_url != NULL && *job->icon_url != '\0' && job->manager != NULL)
    {
      ModpackInstallIconData *data = g_new0 (ModpackInstallIconData, 1);
      data->manager = g_object_ref (job->manager);
      data->instance = g_object_ref (instance);
      data->scope = nuvashalauncher_icon_load_async (job->icon_url,
                                                     on_modpack_install_icon_finished,
                                                     data);
    }

  direct_modpack_job_finish (job, TRUE);
}

static void
on_direct_pack_parsed (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) empty_optional = NULL;
  const char *name = NULL;

  job->modpack = nuvashalauncher_modpack_new_from_zip_finish (result, &error);
  if (job->modpack == NULL)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (!nuvashalauncher_modpack_resolve (job->modpack, &error))
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  name = job->instance_name;
  if (name == NULL || *name == '\0')
    name = job->modpack->name;
  if (name == NULL || *name == '\0')
    name = "modpack";

  g_autofree char *final_name = unique_instance_name (job->manager, name);
  name = final_name;

  nuvashalauncher_download_set_detail (
    job->download, job->modpack->files->len > 0 ? _("Downloading files")
                                                : _("Extracting files"));

  empty_optional = g_ptr_array_new ();
  job->operation = nuvashalauncher_modpack_install_async (
    job->modpack, job->manager, name, NULL, empty_optional,
    on_direct_install_progress, on_direct_install_done, job);
  nuvashalauncher_task_scope_follow_cancellable (
    job->operation, nuvashalauncher_download_get_cancellable (job->download));
}

static void
on_direct_pack_progress (goffset bytes_done, goffset total, gpointer user_data)
{
  DirectModpackJob *job = user_data;

  if (job->download != NULL)
    nuvashalauncher_download_set_bytes (job->download, (guint64) bytes_done,
                                        total > 0 ? (guint64) total : 0);
}

typedef struct {
  DirectModpackJob *job;
  NuvashaLauncherCfModpack *pack;
  GPtrArray *resolved_files; /* NuvashaLauncherCurseforgeFile* */
  char *final_name;
  char *staging_dir;
  char *mods_dir;
  GHashTable *mod_classes;  /* GUINT_TO_POINTER(mod_id) -> GUINT_TO_POINTER(class_id) */
  GPtrArray *override_files; /* owned char* relative paths extracted from overrides */
  guint next_index;
  guint total;
  guint done;
  guint in_flight;
  gboolean cancelled;
  guint failed_count;
  guint blocked_count;
} CfPackDownloadState;

static guint
cf_pack_class_id_for_mod (GHashTable *mod_classes, guint mod_id)
{
  if (mod_classes == NULL)
    return 6;
  gpointer val = g_hash_table_lookup (mod_classes, GUINT_TO_POINTER (mod_id));
  return val != NULL ? GPOINTER_TO_UINT (val) : 6;
}

static void
cf_pack_download_state_free (CfPackDownloadState *st)
{
  if (st == NULL)
    return;
  g_clear_pointer (&st->pack, nuvashalauncher_cf_modpack_free);
  g_clear_pointer (&st->resolved_files, g_ptr_array_unref);
  g_clear_pointer (&st->mod_classes, g_hash_table_unref);
  g_clear_pointer (&st->override_files, g_ptr_array_unref);
  g_free (st->final_name);
  g_free (st->staging_dir);
  g_free (st->mods_dir);
  g_free (st);
}

static void
cf_pack_abort (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  if (st->staging_dir != NULL)
    nuvashalauncher_task_scope_release_when_done (
      nuvashalauncher_fs_remove_tree_async (st->staging_dir, NULL, NULL), NULL);
  cf_pack_download_state_free (st);
  direct_modpack_job_finish (job, FALSE);
}

typedef struct {
  CfPackDownloadState *st;
  NuvashaLauncherInstance *instance;
  char *dest_dir;
} CfPackFinalizeWork;

static void
cf_pack_finalize_work_free (gpointer data)
{
  CfPackFinalizeWork *w = data;
  if (w == NULL)
    return;
  g_clear_object (&w->instance);
  g_free (w->dest_dir);
  g_free (w);
}

static void
cf_pack_finalize_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                         gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfPackFinalizeWork *w = task_data;
  CfPackDownloadState *st = w->st;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;

  {
    g_autoptr (GFile) src = g_file_new_for_path (st->staging_dir);
    g_autoptr (GFile) dst = g_file_new_for_path (w->dest_dir);
    nuvashalauncher_fs_copy_tree (src, dst, NULL, &error);
  }
  nuvashalauncher_fs_remove_tree (st->staging_dir);
  if (error != NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  /* Write managed modpack inventory for CurseForge modpack updates, including
   * the list of pack-managed mod files so updates only prune pack-owned files. */
  if (job->project_id != NULL && *job->project_id != '\0' &&
      job->version_id != NULL && *job->version_id != '\0')
    {
      g_autoptr (GKeyFile) record = g_key_file_new ();
      g_key_file_set_string (record, "Modpack", "provider", "CurseForge");
      g_key_file_set_string (record, "Modpack", "project-id", job->project_id);
      g_key_file_set_string (record, "Modpack", "publication-id", job->version_id);
      if (job->version_name != NULL && *job->version_name != '\0')
        g_key_file_set_string (record, "Modpack", "publication-version", job->version_name);
      else if (st->pack->version != NULL && *st->pack->version != '\0')
        g_key_file_set_string (record, "Modpack", "publication-version", st->pack->version);
      g_autoptr (GPtrArray) pack_files = g_ptr_array_new_with_free_func (g_free);
      g_autoptr (GHashTable) seen_files = g_hash_table_new (g_str_hash, g_str_equal);
      for (guint i = 0; st->resolved_files != NULL && i < st->resolved_files->len; i++)
        {
          NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, i);
          if (f->file_name != NULL && f->file_name[0] != '\0')
            {
              guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
              const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
              char *rel = g_strconcat (folder, "/", f->file_name, NULL);
              if (g_hash_table_add (seen_files, rel))
                g_ptr_array_add (pack_files, rel);
              else
                g_free (rel);
            }
        }
      for (guint i = 0; st->override_files != NULL && i < st->override_files->len; i++)
        {
          const char *ov = g_ptr_array_index (st->override_files, i);
          if (ov != NULL && *ov != '\0' && !g_hash_table_contains (seen_files, ov))
            {
              char *dup = g_strdup (ov);
              g_hash_table_add (seen_files, dup);
              g_ptr_array_add (pack_files, dup);
            }
        }
      if (pack_files->len > 0)
        g_key_file_set_string_list (record, "Modpack", "files",
                                    (const char *const *) pack_files->pdata, pack_files->len);
      g_autofree char *inv_path =
        g_build_filename (w->dest_dir, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
      g_key_file_save_to_file (record, inv_path, NULL);
    }

  /* Persist CurseForge provider, project_id, version_id, and required
   * dependencies into each content folder's .index.json for Export and Updates. */
  if (st->resolved_files != NULL)
    {
      static const NuvashaLauncherContentType types[] = {
        NUVASHALAUNCHER_CONTENT_MOD,
        NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
        NUVASHALAUNCHER_CONTENT_SHADER_PACK,
        NUVASHALAUNCHER_CONTENT_DATAPACK,
      };
      for (gsize ti = 0; ti < G_N_ELEMENTS (types); ti++)
        {
          g_autoptr (GPtrArray) batch = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_content_index_entry_free);
          for (guint i = 0; i < st->resolved_files->len; i++)
            {
              NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, i);
              if (f->file_name == NULL || f->file_name[0] == '\0')
                continue;
              guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
              if (nuvashalauncher_curseforge_content_type_for_class_id (cid) != types[ti])
                continue;
              const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
              g_autofree char *mod_path = g_build_filename (w->dest_dir, folder, f->file_name, NULL);
              if (!g_file_test (mod_path, G_FILE_TEST_IS_REGULAR))
                continue;

              NuvashaLauncherContentIndexEntry *entry = g_new0 (NuvashaLauncherContentIndexEntry, 1);
              g_autoptr (GFile) mod_gfile = g_file_new_for_path (mod_path);
              g_autoptr (GFileInfo) mod_info = g_file_query_info (
                mod_gfile, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
                G_FILE_QUERY_INFO_NONE, NULL, NULL);
              entry->filename = g_strdup (f->file_name);
              entry->size = mod_info != NULL
                ? (guint64) g_file_info_get_size (mod_info)
                : f->file_length;
              if (mod_info != NULL)
                {
                  g_autoptr (GDateTime) dt = g_file_info_get_modification_date_time (mod_info);
                  if (dt != NULL)
                    entry->mtime_usec = g_date_time_to_unix (dt) * G_USEC_PER_SEC +
                                        g_date_time_get_microsecond (dt);
                }
              entry->hash = g_strdup (f->sha1);
              entry->download_url = g_strdup (f->download_url);
              entry->provider = g_strdup ("CurseForge");
              entry->project_id = g_strdup_printf ("%u", f->mod_id);
              entry->version_id = g_strdup_printf ("%u", f->file_id);
              entry->version_name = g_strdup (f->display_name);
              entry->required_dependencies = g_ptr_array_new_with_free_func (g_free);
              for (guint j = 0; f->dependencies != NULL && j < f->dependencies->len; j++)
                {
                  NuvashaLauncherCurseforgeDependency *d = g_ptr_array_index (f->dependencies, j);
                  if (d->relation_type == 3)
                    g_ptr_array_add (entry->required_dependencies, g_strdup_printf ("%u", d->mod_id));
                }
              g_ptr_array_add (batch, entry);
            }
          if (batch->len > 0)
            nuvashalauncher_content_index_update_batch_sync (
              w->dest_dir, types[ti], batch, NULL);
        }
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_pack_finalize_done (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  CfPackFinalizeWork *w = user_data;
  CfPackDownloadState *st = w->st;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (!ok)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      if (w->dest_dir != NULL)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_fs_remove_tree_async (w->dest_dir, NULL, NULL), NULL);
      if (job->manager != NULL && w->instance != NULL)
        {
          GListStore *store = nuvashalauncher_instance_manager_get_instances (job->manager);
          guint pos = 0;
          if (store != NULL && g_list_store_find (store, w->instance, &pos))
            {
              g_list_store_remove (store, pos);
              nuvashalauncher_instance_manager_save (job->manager, NULL);
            }
        }
      cf_pack_download_state_free (st);
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (st->blocked_count > 0)
    {
      g_autofree char *body = g_strdup_printf (
        ngettext ("%u mod in \"%s\" disabled third-party downloads on CurseForge and must be downloaded manually.",
                  "%u mods in \"%s\" disabled third-party downloads on CurseForge and must be downloaded manually.",
                  st->blocked_count),
        st->blocked_count, st->final_name != NULL ? st->final_name : "modpack");
      g_warning ("%s", body);
      GApplication *app = g_application_get_default ();
      GtkWindow *win = GTK_IS_APPLICATION (app)
        ? gtk_application_get_active_window (GTK_APPLICATION (app)) : NULL;
      if (win != NULL)
        {
          AdwDialog *alert = adw_alert_dialog_new (_("Manual Download Required"), body);
          adw_alert_dialog_add_response (ADW_ALERT_DIALOG (alert), "close", _("Close"));
          adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (alert), "close");
          adw_dialog_present (alert, GTK_WIDGET (win));
        }
    }

  if (job->icon_url != NULL && *job->icon_url != '\0')
    {
      ModpackInstallIconData *icon_data = g_new0 (ModpackInstallIconData, 1);
      icon_data->manager = g_object_ref (job->manager);
      icon_data->instance = g_object_ref (w->instance);
      icon_data->scope = nuvashalauncher_icon_load_async (
        job->icon_url, on_modpack_install_icon_finished, icon_data);
    }

  cf_pack_download_state_free (st);
  direct_modpack_job_finish (job, TRUE);
}

static void
cf_pack_finalize_instance (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;

  /* Register the instance only after all overrides and mods are downloaded. */
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (
      job->manager, st->final_name, NULL,
      st->pack->minecraft_version, st->pack->loader, st->pack->loader_version, &error);
  if (instance == NULL)
    {
      if (error != NULL)
        g_warning ("%s", nuvashalauncher_error_message (error));
      cf_pack_abort (st);
      return;
    }

  g_autofree char *dest_dir = NULL;
  g_object_get (instance, "directory", &dest_dir, NULL);

  /* Store modpack metadata (and optional recommendedRam) on the instance. */
  g_object_set (instance,
                "modpack-name",
                (st->pack->name != NULL && *st->pack->name != '\0') ? st->pack->name : st->final_name,
                "modpack-summary", job->summary,
                "modpack-version-id",
                (st->pack->version != NULL && *st->pack->version != '\0')
                  ? st->pack->version : job->version_name,
                NULL);
  if (st->pack->recommended_ram > 0)
    {
      guint rec = MIN (st->pack->recommended_ram, nuvashalauncher_settings_get_max_memory_mib ());
      if (rec >= 512)
        g_object_set (instance, "memory-mib", rec, NULL);
    }
  nuvashalauncher_instance_manager_save (job->manager, NULL);

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Finalizing instance"));

  CfPackFinalizeWork *w = g_new0 (CfPackFinalizeWork, 1);
  w->st = st;
  w->instance = g_object_ref (instance);
  w->dest_dir = g_steal_pointer (&dest_dir);

  g_autoptr (GTask) task = g_task_new (NULL, NULL, on_cf_pack_finalize_done, w);
  g_task_set_task_data (task, w, cf_pack_finalize_work_free);
  g_task_run_in_thread (task, cf_pack_finalize_thread);
}

static void cf_pack_pump (CfPackDownloadState *st);

static void
on_cf_pack_mod_downloaded (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (nuvashalauncher_error_is_cancelled (error))
        st->cancelled = TRUE;
      else
        {
          st->failed_count++;
          if (error != NULL)
            g_warning ("CurseForge modpack mod download failed: %s",
                       nuvashalauncher_error_message (error));
        }
    }

  st->done++;
  st->in_flight--;
  if (st->job->download != NULL)
    nuvashalauncher_download_set_progress (st->job->download, st->done, st->total);

  cf_pack_pump (st);
}

static void
cf_pack_pump (CfPackDownloadState *st)
{
  DirectModpackJob *job = st->job;
  GCancellable *cancellable = job->download != NULL
    ? nuvashalauncher_download_get_cancellable (job->download) : NULL;

  if (st->cancelled || (cancellable != NULL && g_cancellable_is_cancelled (cancellable)))
    {
      st->cancelled = TRUE;
      if (st->in_flight == 0)
        cf_pack_abort (st);
      return;
    }

  while (st->in_flight < 8 && st->resolved_files != NULL &&
         st->next_index < st->resolved_files->len)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (st->resolved_files, st->next_index++);
      if (f->download_url == NULL || f->download_url[0] == '\0' ||
          f->file_name == NULL || f->file_name[0] == '\0')
        {
          if (f->download_url == NULL || f->download_url[0] == '\0')
            st->blocked_count++;
          st->done++;
          continue;
        }

      guint cid = cf_pack_class_id_for_mod (st->mod_classes, f->mod_id);
      const char *folder = nuvashalauncher_curseforge_folder_for_class_id (cid);
      g_autofree char *target_dir = g_build_filename (st->staging_dir, folder, NULL);
      nuvashalauncher_fs_make_directory (target_dir, 0755, NULL);
      g_autofree char *dest = g_build_filename (target_dir, f->file_name, NULL);
      st->in_flight++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_async (
          nuvashalauncher_downloads_get_service (), f->download_url, dest,
          f->sha1, G_CHECKSUM_SHA1, NULL, on_cf_pack_mod_downloaded, st),
        cancellable);
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_progress (job->download, st->done, st->total);

  if (st->in_flight == 0 &&
      (st->resolved_files == NULL || st->next_index >= st->resolved_files->len))
    {
      if (st->cancelled || st->failed_count > 0)
        {
          if (st->failed_count > 0)
            g_warning ("CurseForge modpack install aborted: %u mod download(s) failed.",
                       st->failed_count);
          cf_pack_abort (st);
        }
      else
        cf_pack_finalize_instance (st);
    }
}

static void
on_cf_pack_mod_classes_resolved (GObject *source G_GNUC_UNUSED,
                                 GAsyncResult *result,
                                 gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) projects =
    nuvashalauncher_curseforge_mods_by_ids_finish (result, &error);

  if (projects != NULL)
    {
      st->mod_classes = g_hash_table_new (g_direct_hash, g_direct_equal);
      for (guint i = 0; i < projects->len; i++)
        {
          NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (projects, i);
          if (p->mod_id > 0 && p->class_id > 0)
            g_hash_table_insert (st->mod_classes,
                                 GUINT_TO_POINTER (p->mod_id),
                                 GUINT_TO_POINTER (p->class_id));
        }
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
}

static void
on_cf_pack_files_resolved (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  CfPackDownloadState *st = user_data;
  DirectModpackJob *job = st->job;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cf_files =
    nuvashalauncher_curseforge_get_files_batch_finish (result, &error);

  if (cf_files == NULL)
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      cf_pack_abort (st);
      return;
    }

  if (cf_files->len == 0)
    {
      cf_pack_finalize_instance (st);
      return;
    }

  nuvashalauncher_fs_make_directory (st->mods_dir, 0755, NULL);
  st->resolved_files = g_ptr_array_ref (cf_files);
  st->total = cf_files->len;

  /* Resolve each project's classId so resource packs / shaders route to their folders. */
  g_autoptr (GArray) mod_ids = g_array_new (FALSE, FALSE, sizeof (guint));
  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
  for (guint i = 0; i < cf_files->len; i++)
    {
      NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (cf_files, i);
      if (f->mod_id > 0 && g_hash_table_add (seen, GUINT_TO_POINTER (f->mod_id)))
        g_array_append_val (mod_ids, f->mod_id);
    }

  if (mod_ids->len > 0)
    {
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_curseforge_mods_by_ids_async (
          (const guint *) mod_ids->data, mod_ids->len,
          on_cf_pack_mod_classes_resolved, st),
        job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL);
      return;
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Downloading mods"));
  cf_pack_pump (st);
}

typedef struct {
  DirectModpackJob *job;
  char *zip_path;
  NuvashaLauncherCfModpack *pack;
  char *staging_dir;
  GPtrArray *override_files;
} CfPackExtractWork;

static void
cf_pack_extract_work_free (gpointer data)
{
  CfPackExtractWork *w = data;
  if (w == NULL)
    return;
  g_free (w->zip_path);
  g_clear_pointer (&w->pack, nuvashalauncher_cf_modpack_free);
  g_clear_pointer (&w->override_files, g_ptr_array_unref);
  g_free (w->staging_dir);
  g_free (w);
}

static void
cf_pack_extract_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  CfPackExtractWork *w = task_data;
  g_autoptr (GError) error = NULL;

  w->pack = nuvashalauncher_cf_modpack_read_zip (w->zip_path, &error);
  if (w->pack == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  w->staging_dir = g_dir_make_tmp ("nuvasha-cfpack-XXXXXX", &error);
  if (w->staging_dir == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (!nuvashalauncher_cf_modpack_extract_overrides_collect (
        w->zip_path, w->pack->overrides_dir, w->staging_dir, &w->override_files, &error))
    {
      nuvashalauncher_fs_remove_tree (w->staging_dir);
      g_clear_pointer (&w->staging_dir, g_free);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_cf_pack_extract_done (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  CfPackExtractWork *w = user_data;
  DirectModpackJob *job = w->job;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (!ok ||
      (job->download != NULL &&
       g_cancellable_is_cancelled (nuvashalauncher_download_get_cancellable (job->download))))
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      if (w->staging_dir != NULL)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_fs_remove_tree_async (w->staging_dir, NULL, NULL), NULL);
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  const char *base_name = (job->instance_name != NULL && *job->instance_name != '\0')
    ? job->instance_name
    : (w->pack->name != NULL && *w->pack->name != '\0' ? w->pack->name : "modpack");
  g_autofree char *final_name = unique_instance_name (job->manager, base_name);

  CfPackDownloadState *st = g_new0 (CfPackDownloadState, 1);
  st->job = job;
  st->pack = g_steal_pointer (&w->pack);
  st->final_name = g_steal_pointer (&final_name);
  st->staging_dir = g_steal_pointer (&w->staging_dir);
  st->override_files = g_steal_pointer (&w->override_files);
  st->mods_dir = g_build_filename (st->staging_dir, "mods", NULL);

  if (st->pack->files->len == 0)
    {
      cf_pack_finalize_instance (st);
      return;
    }

  g_autofree guint *file_ids = g_new0 (guint, st->pack->files->len);
  for (guint i = 0; i < st->pack->files->len; i++)
    {
      NuvashaLauncherCfModpackFile *f = g_ptr_array_index (st->pack->files, i);
      file_ids[i] = f->file_id;
    }

  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Resolving mods"));
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_curseforge_get_files_batch_async (
      file_ids, st->pack->files->len, on_cf_pack_files_resolved, st),
    job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL);
}

static void
start_cf_pack_extract (DirectModpackJob *job, const char *zip_path)
{
  if (job->download != NULL)
    nuvashalauncher_download_set_detail (job->download, _("Extracting files"));

  CfPackExtractWork *w = g_new0 (CfPackExtractWork, 1);
  w->job = job;
  w->zip_path = g_strdup (zip_path);
  g_autoptr (GTask) task = g_task_new (
    NULL,
    job->download != NULL ? nuvashalauncher_download_get_cancellable (job->download) : NULL,
    on_cf_pack_extract_done, w);
  g_task_set_task_data (task, w, cf_pack_extract_work_free);
  g_task_run_in_thread (task, cf_pack_extract_thread);
}

static void
on_direct_pack_downloaded (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result,
                           gpointer user_data)
{
  DirectModpackJob *job = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      if (error != NULL &&
          !nuvashalauncher_error_is_cancelled (error))
        g_warning ("%s", nuvashalauncher_error_message (error));
      direct_modpack_job_finish (job, FALSE);
      return;
    }

  if (nuvashalauncher_modpack_is_curseforge_zip (job->pack_path))
    {
      start_cf_pack_extract (job, job->pack_path);
      return;
    }

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_new_from_zip_async (job->pack_path, on_direct_pack_parsed, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

void
start_modpack_direct_install_with_manager (NuvashaLauncherInstanceManager *manager,
                                           NuvashaLauncherModrinthProject *project,
                                           NuvashaLauncherModrinthVersion *version,
                                           ModpackInstallFinishedFunc on_finished,
                                           gpointer user_data,
                                           GDestroyNotify destroy_data)
{
  NuvashaLauncherModrinthFile *file = NULL;
  const char *name = NULL;
  DirectModpackJob *job = NULL;

  if (version != NULL && version->files != NULL)
    {
      for (guint i = 0; i < version->files->len; i++)
        {
          NuvashaLauncherModrinthFile *candidate = g_ptr_array_index (version->files, i);

          if (candidate->filename != NULL &&
              candidate->url != NULL && candidate->url[0] != '\0' &&
              (g_str_has_suffix (candidate->filename, ".mrpack") ||
               g_str_has_suffix (candidate->filename, ".zip")))
            {
              file = candidate;
              break;
            }
        }
    }

  if (file == NULL)
    {
      if (on_finished != NULL)
        on_finished (FALSE, user_data);
      if (destroy_data != NULL && user_data != NULL)
        destroy_data (user_data);
      return;
    }

  name = (project != NULL && project->title != NULL && *project->title != '\0')
           ? project->title
           : "modpack";

  g_autofree char *template = create_private_pack_temp_path (NULL);

  if (template == NULL)
    {
      if (on_finished != NULL)
        on_finished (FALSE, user_data);
      if (destroy_data != NULL && user_data != NULL)
        destroy_data (user_data);
      return;
    }

  job = g_new0 (DirectModpackJob, 1);
  job->manager = manager != NULL ? g_object_ref (manager) : NULL;
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, name));
  nuvashalauncher_downloads_mark_active_key (
    "modpack", version->version_id, nuvashalauncher_download_get_cancellable (job->download));
  nuvashalauncher_download_set_detail (job->download, _("Downloading modpack"));
  job->pack_path = g_steal_pointer (&template);
  job->instance_name = g_strdup (name);
  job->icon_url = project != NULL ? g_strdup (project->icon_url) : NULL;
  job->project_id = version->project_id != NULL
    ? g_strdup (version->project_id)
    : (project != NULL ? g_strdup (project->project_id) : NULL);
  job->version_id = g_strdup (version->version_id);
  job->version_name = g_strdup (version->version_number != NULL && *version->version_number != '\0'
                                  ? version->version_number : version->name);
  job->summary = project != NULL ? g_strdup (project->description) : NULL;
  job->on_finished = on_finished;
  job->user_data = user_data;
  job->destroy_data = destroy_data;

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_download_file_async (
      nuvashalauncher_downloads_get_service (), file->url, job->pack_path,
      file->sha1, G_CHECKSUM_SHA1, on_direct_pack_progress,
      on_direct_pack_downloaded, job),
    nuvashalauncher_download_get_cancellable (job->download));
}

void
start_modpack_direct_install (NuvashaLauncherDownloadModpackDialog *self,
                              NuvashaLauncherModrinthProject *project,
                              NuvashaLauncherModrinthVersion *version,
                              ModpackInstallFinishedFunc on_finished,
                              gpointer user_data,
                              GDestroyNotify destroy_data)
{
  start_modpack_direct_install_with_manager (
    self != NULL ? self->manager : NULL,
    project, version, on_finished, user_data, destroy_data);
}

void
nuvashalauncher_download_modpack_import_curseforge_zip (NuvashaLauncherInstanceManager *manager,
                                                        const char                     *zip_path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager));
  g_return_if_fail (zip_path != NULL && *zip_path != '\0');

  g_autofree char *base = g_path_get_basename (zip_path);
  if (g_str_has_suffix (base, ".zip"))
    base[strlen (base) - 4] = '\0';

  DirectModpackJob *job = g_new0 (DirectModpackJob, 1);
  job->manager = g_object_ref (manager);
  job->download = g_object_ref (
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, base));

  start_cf_pack_extract (job, zip_path);
}
