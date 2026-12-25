/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Directory, duplicate, delete and export operations for an instance page. */

#include "instance-page-private.h"
#include "modpack/modpack-curseforge.h"
#include "util/desktop-shortcut.h"
#include "util/i18n.h"
#include "download/download.h"
#include "download/downloads.h"
#include "modpack/modpack.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

/* ---------------------------------------------------------- *
 * Open folder, duplicate, delete
 * ---------------------------------------------------------- */

static void
on_open_folder_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstancePage) self =
    NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    instance_page_show_error (self, error);
}

void
on_open_folder_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autofree char *directory = NULL;

  if (self->instance == NULL)
    return;

  g_object_get (self->instance, "directory", &directory, NULL);
  if (directory == NULL || *directory == '\0')
    return;

  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_launch (launcher, NULL,
                            NULL, on_open_folder_ready, g_object_ref (self));
}

static void
on_export_progress (guint64 done, guint64 total, const char *detail,
                    gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  if (self->export_download != NULL)
    {
      nuvashalauncher_download_set_detail (self->export_download, detail);
      nuvashalauncher_download_set_progress (self->export_download, done, total);
    }
}

static void
on_export_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_modpack_export_finish (result, &error))
    {
      if (!g_error_matches (error, NUVASHALAUNCHER_MODPACK_ERROR,
                            NUVASHALAUNCHER_MODPACK_ERROR_CANCELLED) &&
          !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        instance_page_show_error (self, error);
    }
  else
    instance_page_show_toast (self, _("Modpack exported"));

  if (self->export_download != NULL)
    {
      g_object_remove_weak_pointer (G_OBJECT (self->export_download),
                                    (gpointer *) &self->export_download);
      nuvashalauncher_download_finish (self->export_download);
      self->export_download = NULL;
    }
  if (self->export_operation != NULL)
    {
      nuvashalauncher_task_scope_unref (self->export_operation);
      self->export_operation = NULL;
    }

  g_object_unref (self);
}

typedef struct {
  NuvashaLauncherInstancePage *page;
  NuvashaLauncherDownload *download;
  char *name;
  char *directory;
  char *mc_version;
  NuvashaLauncherLoader loader;
  char *loader_version;
  guint memory_mib;
  char *path;
  char *version;
} CfExportWork;

static void
cf_export_work_free (gpointer data)
{
  CfExportWork *w = data;
  if (w == NULL)
    return;
  g_clear_object (&w->page);
  g_clear_object (&w->download);
  g_free (w->name);
  g_free (w->directory);
  g_free (w->mc_version);
  g_free (w->loader_version);
  g_free (w->path);
  g_free (w->version);
  g_free (w);
}

static void
cf_export_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                  gpointer task_data, GCancellable *cancellable)
{
  CfExportWork *w = task_data;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherCfExportParams params = {
    .name = w->name,
    .directory = w->directory,
    .mc_version = w->mc_version,
    .loader = w->loader,
    .loader_version = w->loader_version,
    .memory_mib = w->memory_mib,
    .pack_version = w->version,
    .author = NULL,
  };
  if (nuvashalauncher_cf_modpack_export_zip_params (&params, w->path, cancellable, &error))
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_error (task, g_steal_pointer (&error));
}

static void
on_cf_export_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  CfExportWork *w = user_data;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  if (w->download != NULL)
    nuvashalauncher_download_finish (w->download);
  if (w->page != NULL)
    {
      w->page->export_zip_in_flight = FALSE;
      if (ok)
        instance_page_show_toast (w->page, _("CurseForge modpack exported"));
      else if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        instance_page_show_error (w->page, error);
    }
}

static void
on_export_file_chosen (GObject *source, GAsyncResult *result,
                       gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      if (error != NULL &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_CANCELLED) &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_DISMISSED))
        instance_page_show_error (self, error);
      g_object_unref (self);
      return;
    }

  {
    g_autofree char *path = g_file_get_path (file);

    if (self->instance == NULL)
      {
        g_object_unref (self);
        return;
      }

    if (path == NULL)
      instance_page_show_toast (self, _("The export location is not a local file"));
    else if (self->export_as_zip)
      {
        g_autofree char *inst_name = NULL;
        CfExportWork *w = g_new0 (CfExportWork, 1);
        g_object_get (self->instance,
                      "name", &inst_name,
                      "directory", &w->directory,
                      "minecraft-version", &w->mc_version,
                      "loader", &w->loader,
                      "loader-version", &w->loader_version,
                      "memory-mib", &w->memory_mib,
                      NULL);
        w->name = g_strdup ((self->export_name != NULL && self->export_name[0] != '\0')
                              ? self->export_name : inst_name);
        w->page = g_object_ref (self);
        w->download = g_object_ref (
          nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_UPDATE,
                                         w->name != NULL ? w->name : _("Modpack export")));
        nuvashalauncher_download_set_detail (w->download, _("Exporting modpack"));
        w->path = g_strdup (path);
        w->version = g_strdup (self->export_version);
        self->export_zip_in_flight = TRUE;

        GCancellable *cancellable = nuvashalauncher_download_get_cancellable (w->download);
        g_autoptr (GTask) task = g_task_new (NULL, cancellable, on_cf_export_done, w);
        g_task_set_task_data (task, w, cf_export_work_free);
        g_task_run_in_thread (task, cf_export_thread);
      }
    else
      {
        g_autofree char *name = instance_string (self->instance, "name");

        self->export_download =
          nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_UPDATE,
                             name != NULL ? name : _("Modpack export"));
        nuvashalauncher_download_set_detail (self->export_download,
                                 _("Exporting modpack"));
        g_object_add_weak_pointer (G_OBJECT (self->export_download),
                                   (gpointer *) &self->export_download);
        self->export_operation = nuvashalauncher_modpack_export_async (
          self->instance, path, self->export_name, self->export_summary,
          self->export_version, self->export_include_transient,
          on_export_progress, self, on_export_done, g_object_ref (self));

        /* The entry's × is the cancel button the user can see, so the
           export follows that entry's cancellable. */
        nuvashalauncher_task_scope_follow_cancellable (
          self->export_operation,
          nuvashalauncher_download_get_cancellable (self->export_download));
      }
  }

  g_object_unref (self);
}

static void
open_export_file_dialog (NuvashaLauncherInstancePage *self)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *filename = g_strdup_printf (
    "%s.%s", name != NULL ? name : "instance",
    self->export_as_zip ? "zip" : "mrpack");

  gtk_file_dialog_set_title (dialog, _("Export Modpack"));
  gtk_file_dialog_set_initial_name (dialog, filename);
  if (self->export_as_zip)
    {
      gtk_file_filter_set_name (filter, _("CurseForge modpacks (*.zip)"));
      gtk_file_filter_add_suffix (filter, "zip");
    }
  else
    {
      gtk_file_filter_set_name (filter, _("Modrinth modpacks (*.mrpack)"));
      gtk_file_filter_add_suffix (filter, "mrpack");
    }
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_save (dialog,
                        NULL,
                        NULL, on_export_file_chosen, g_object_ref (self));
}

static void show_export_policy (NuvashaLauncherInstancePage *self);

#define NUVASHALAUNCHER_TYPE_EXPORT_MODPACK_DIALOG \
  (nuvashalauncher_export_modpack_dialog_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherExportModpackDialog,
                      nuvashalauncher_export_modpack_dialog,
                      NUVASHALAUNCHER, EXPORT_MODPACK_DIALOG, AdwDialog)

struct _NuvashaLauncherExportModpackDialog
{
  AdwDialog parent_instance;

  AdwEntryRow *name_row;
  AdwEntryRow *summary_row;
  AdwEntryRow *version_row;
  GtkToggleButton *format_mrpack_btn;
  GtkToggleButton *format_zip_btn;
  GtkButton *cancel_button;
  GtkButton *export_button;

  NuvashaLauncherInstancePage *page;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherExportModpackDialog,
                     nuvashalauncher_export_modpack_dialog,
                     ADW_TYPE_DIALOG)

static void
nuvashalauncher_export_modpack_dialog_dispose (GObject *object)
{
  NuvashaLauncherExportModpackDialog *self = NUVASHALAUNCHER_EXPORT_MODPACK_DIALOG (object);

  g_clear_object (&self->page);
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_EXPORT_MODPACK_DIALOG);
  G_OBJECT_CLASS (nuvashalauncher_export_modpack_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_export_modpack_dialog_class_init (NuvashaLauncherExportModpackDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_export_modpack_dialog_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, "/io/github/nuvashalauncher/nuvashalauncher/ui/export-modpack-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, name_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, summary_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, version_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, format_mrpack_btn);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, format_zip_btn);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, cancel_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, export_button);
}

static void
on_export_format_toggled (GtkToggleButton *btn G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherExportModpackDialog *self =
    NUVASHALAUNCHER_EXPORT_MODPACK_DIALOG (user_data);
  gboolean is_zip = gtk_toggle_button_get_active (self->format_zip_btn);
  gtk_widget_set_visible (GTK_WIDGET (self->summary_row), !is_zip);
}

static void
nuvashalauncher_export_modpack_dialog_init (NuvashaLauncherExportModpackDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  g_signal_connect_swapped (self->cancel_button, "clicked",
                            G_CALLBACK (adw_dialog_close), self);
  g_signal_connect (self->format_zip_btn, "toggled",
                    G_CALLBACK (on_export_format_toggled), self);
}

static void
on_export_metadata_continue (GtkButton *button G_GNUC_UNUSED,
                             gpointer user_data)
{
  NuvashaLauncherExportModpackDialog *dialog =
    NUVASHALAUNCHER_EXPORT_MODPACK_DIALOG (user_data);
  NuvashaLauncherInstancePage *self = dialog->page;

  if (self == NULL)
    {
      adw_dialog_close (ADW_DIALOG (dialog));
      return;
    }

  g_free (self->export_name);
  g_free (self->export_summary);
  g_free (self->export_version);
  self->export_name = g_strdup (gtk_editable_get_text (GTK_EDITABLE (dialog->name_row)));
  self->export_summary = g_strdup (gtk_editable_get_text (GTK_EDITABLE (dialog->summary_row)));
  self->export_version = g_strdup (gtk_editable_get_text (GTK_EDITABLE (dialog->version_row)));
  self->export_as_zip = gtk_toggle_button_get_active (dialog->format_zip_btn);

  adw_dialog_close (ADW_DIALOG (dialog));
  if (self->export_as_zip)
    open_export_file_dialog (self);
  else
    show_export_policy (self);
}

static void
show_export_metadata (NuvashaLauncherInstancePage *self)
{
  NuvashaLauncherExportModpackDialog *dialog =
    g_object_new (NUVASHALAUNCHER_TYPE_EXPORT_MODPACK_DIALOG, NULL);
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *stored_name = NULL;
  g_autofree char *stored_summary = NULL;
  g_autofree char *stored_version = NULL;

  g_object_get (self->instance, "modpack-name", &stored_name,
                "modpack-summary", &stored_summary,
                "modpack-version-id", &stored_version, NULL);

  dialog->page = g_object_ref (self);
  gtk_editable_set_text (GTK_EDITABLE (dialog->name_row),
                         stored_name != NULL ? stored_name
                         : name != NULL ? name : "");
  gtk_editable_set_text (GTK_EDITABLE (dialog->summary_row),
                         stored_summary != NULL ? stored_summary : "");
  gtk_editable_set_text (GTK_EDITABLE (dialog->version_row),
                         stored_version != NULL ? stored_version : "");
  g_signal_connect (dialog->export_button, "clicked",
                    G_CALLBACK (on_export_metadata_continue), dialog);
  adw_dialog_present (ADW_DIALOG (dialog), instance_page_dialog_parent (self));
}

static void
on_export_policy_chosen (GObject *source, GAsyncResult *result,
                         gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "cancel") != 0)
    {
      self->export_include_transient = g_strcmp0 (response, "include") == 0;
      open_export_file_dialog (self);
    }

  g_object_unref (self);
}

static void
on_simple_export_format_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "mrpack") == 0)
    {
      self->export_as_zip = FALSE;
      show_export_policy (self);
    }
  else if (g_strcmp0 (response, "zip") == 0)
    {
      self->export_as_zip = TRUE;
      open_export_file_dialog (self);
    }

  g_object_unref (self);
}

void
on_export_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  if (self->export_operation != NULL || self->export_zip_in_flight)
    {
      instance_page_show_toast (self, _("Exporting modpack"));
      return;
    }

  if (nuvashalauncher_settings_get_export_metadata (self->settings))
    show_export_metadata (self);
  else
    {
      g_clear_pointer (&self->export_name, g_free);
      g_clear_pointer (&self->export_summary, g_free);
      g_clear_pointer (&self->export_version, g_free);

      AdwAlertDialog *alert = ADW_ALERT_DIALOG (
        adw_alert_dialog_new (_("Export Format"),
                              _("Choose the modpack format to export.")));
      adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
      adw_alert_dialog_add_response (alert, "zip", _("CurseForge (.zip)"));
      adw_alert_dialog_add_response (alert, "mrpack", _("Modrinth (.mrpack)"));
      adw_alert_dialog_set_response_appearance (alert, "mrpack", ADW_RESPONSE_SUGGESTED);
      adw_alert_dialog_set_default_response (alert, "mrpack");
      adw_alert_dialog_set_close_response (alert, "cancel");
      adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                               on_simple_export_format_chosen, g_object_ref (self));
    }
}

static void
show_export_policy (NuvashaLauncherInstancePage *self)
{
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Include extra files?"),
                          _("Includes worlds, server lists, logs, screenshots, and other local files.")));

  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, "clean", _("Export Modpack"));
  adw_alert_dialog_add_response (alert, "include", _("Include extra files"));
  adw_alert_dialog_set_response_appearance (alert, "include",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "clean");
  adw_alert_dialog_set_close_response (alert, "cancel");
  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_export_policy_chosen, g_object_ref (self));
}

/* ---------------------------------------------------------- *
 * Changing the directory
 * ---------------------------------------------------------- */

/* The row says where the instance is, and whether it may be moved right
 * now. A running game has its files open where they are, so the button
 * does nothing until it has stopped. */
void
update_directory_row (NuvashaLauncherInstancePage *self)
{
  if (self->directory_row == NULL || self->launcher == NULL)
    return;

  gboolean running =
    nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher));

  if (self->directory_path_label != NULL)
    {
      g_autofree char *directory =
        instance_string (self->instance, "directory");

      gtk_label_set_text (GTK_LABEL (self->directory_path_label), directory);
    }

  gtk_widget_set_sensitive (GTK_WIDGET (self->directory_change), !running);
}

static void
set_moving (NuvashaLauncherInstancePage *self, gboolean moving)
{
  if (self->directory_spinner != NULL)
    gtk_widget_set_visible (GTK_WIDGET (self->directory_spinner), moving);
  if (self->directory_change != NULL)
    gtk_widget_set_sensitive (GTK_WIDGET (self->directory_change), !moving);
}

static void
on_change_directory_ready (GObject *source, GAsyncResult *result,
                            gpointer user_data);

typedef struct
{
  NuvashaLauncherInstancePage *page;
  NuvashaLauncherTaskScope *operation;
} ChangeDirectoryWait;

static void
on_change_directory_ready (GObject *source, GAsyncResult *result,
                           gpointer user_data)
{
  ChangeDirectoryWait *wait = user_data;
  NuvashaLauncherInstancePage *self = wait->page;
  g_autoptr (GError) error = NULL;

  if (nuvashalauncher_instance_manager_change_directory_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error))
    {
      /* The instance stores the new path; the row reads it from there, so
         what it says is what the file says. */
      update_directory_row (self);
      invalidate_directory_dependent_tabs (self);
    }
  else if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      instance_page_show_error (self, error);
    }

  set_moving (self, FALSE);
  update_directory_row (self);

  g_object_unref (self);
  nuvashalauncher_task_scope_unref (wait->operation);
  g_free (wait);
}

static void
on_directory_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), result,
                                          &error);

  if (file == NULL)
    {
      if (error != NULL &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_CANCELLED) &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_DISMISSED))
        instance_page_show_error (self, error);

      g_object_unref (self);
      return;
    }

  {
    g_autofree char *path = g_file_get_path (file);
    g_autofree char *canonical = NULL;

    /* Said before anything is touched, so a path that cannot work is
       refused with its reason and the instance stays as it was. */
    if (!nuvashalauncher_instance_manager_check_new_directory (self->manager,
                                                   self->instance, path,
                                                   &canonical, &error))
      {
        instance_page_show_error (self, error);
        g_object_unref (self);
        return;
      }

    set_moving (self, TRUE);

    ChangeDirectoryWait *wait = g_new0 (ChangeDirectoryWait, 1);
    wait->page = g_object_ref (self);
    wait->operation = nuvashalauncher_instance_manager_change_directory_async (
      self->manager, self->instance, canonical, on_change_directory_ready,
      wait);
  }

  g_object_unref (self);
}

void
on_change_directory_clicked (GtkButton *button G_GNUC_UNUSED,
                             gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();

  /* A game that is running has its files where the instance says they
     are; moving them out from under it would break the game and the move
     at the same time. */
  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    {
      instance_page_show_toast (self, _("The game is running; stop it before moving its "
                          "directory"));
      return;
    }

  gtk_file_dialog_set_title (dialog, _("Choose a Folder"));
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());
  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_dialog_select_folder (dialog,
                                 GTK_IS_WINDOW (root) ? GTK_WINDOW (root)
                                                      : NULL,
                                 NULL, on_directory_chosen,
                                 g_object_ref (self));
}

static void
on_duplicate_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  ChangeDirectoryWait *wait = user_data;
  NuvashaLauncherInstancePage *self = wait->page;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) copy =
    nuvashalauncher_instance_manager_duplicate_finish (NUVASHALAUNCHER_INSTANCE_MANAGER (source),
                                           result, &error);

  if (copy == NULL)
    instance_page_show_error (self, error);
  else
    {
      g_autofree char *name = instance_string (copy, "name");
      g_autofree char *message =
        g_strdup_printf (_("Duplicated to “%s”"), name);

      instance_page_show_toast (self, message);
    }

  g_object_unref (self);
  nuvashalauncher_task_scope_unref (wait->operation);
  g_free (wait);
}

typedef struct {
  NuvashaLauncherInstancePage *page;
  GtkWidget *name_entry;
  GtkWidget *saves_check;
  GtkWidget *screenshots_check;
  GtkWidget *mods_check;
  GtkWidget *resourcepacks_check;
  GtkWidget *shaderpacks_check;
  GtkWidget *configs_check;
  GtkWidget *logs_check;
  GtkWidget *stats_check;
} DuplicateDialogData;

static void
duplicate_dialog_data_free (DuplicateDialogData *data)
{
  g_clear_object (&data->page);
  g_free (data);
}

static void
on_duplicate_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  DuplicateDialogData *data = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "duplicate") == 0 &&
      data->page != NULL && data->page->manager != NULL && data->page->instance != NULL)
    {
      const char *raw_name = gtk_editable_get_text (GTK_EDITABLE (data->name_entry));
      g_autofree char *name = g_strstrip (g_strdup (raw_name != NULL ? raw_name : ""));
      NuvashaLauncherDuplicateFlags flags = 0;

      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->saves_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_SAVES;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->screenshots_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->mods_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_MODS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->resourcepacks_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->shaderpacks_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_SHADERPACKS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->configs_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_CONFIGS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->logs_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_LOGS;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->stats_check)))
        flags |= NUVASHALAUNCHER_DUPLICATE_STATS;

      ChangeDirectoryWait *wait = g_new0 (ChangeDirectoryWait, 1);
      wait->page = g_object_ref (data->page);
      wait->operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
        data->page->manager, data->page->instance,
        name[0] != '\0' ? name : NULL, flags, on_duplicate_ready, wait);
    }

  duplicate_dialog_data_free (data);
}

void
on_duplicate_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *heading = g_strdup_printf (_("Duplicate “%s”"), name);
  g_autofree char *default_copy_name = g_strdup_printf (_("Copy of %s"), name);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, NULL));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *name_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (name_entry), _("New instance name"));
  gtk_entry_set_activates_default (GTK_ENTRY (name_entry), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (name_entry), default_copy_name);
  gtk_box_append (GTK_BOX (box), name_entry);

  GtkWidget *saves_check = gtk_check_button_new_with_label (_("Worlds (saves)"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (saves_check), TRUE);
  gtk_box_append (GTK_BOX (box), saves_check);

  GtkWidget *screenshots_check = gtk_check_button_new_with_label (_("Screenshots"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (screenshots_check), TRUE);
  gtk_box_append (GTK_BOX (box), screenshots_check);

  GtkWidget *mods_check = gtk_check_button_new_with_label (_("Mods"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (mods_check), TRUE);
  gtk_box_append (GTK_BOX (box), mods_check);

  GtkWidget *resourcepacks_check = gtk_check_button_new_with_label (_("Resource packs"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (resourcepacks_check), TRUE);
  gtk_box_append (GTK_BOX (box), resourcepacks_check);

  GtkWidget *shaderpacks_check = gtk_check_button_new_with_label (_("Shader packs"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (shaderpacks_check), TRUE);
  gtk_box_append (GTK_BOX (box), shaderpacks_check);

  GtkWidget *configs_check = gtk_check_button_new_with_label (_("Configs and game settings"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (configs_check), TRUE);
  gtk_box_append (GTK_BOX (box), configs_check);

  GtkWidget *logs_check = gtk_check_button_new_with_label (_("Logs and crash reports"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (logs_check), FALSE);
  gtk_box_append (GTK_BOX (box), logs_check);

  GtkWidget *stats_check = gtk_check_button_new_with_label (_("Playtime and statistics"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (stats_check), FALSE);
  gtk_box_append (GTK_BOX (box), stats_check);

  adw_alert_dialog_set_extra_child (alert, box);
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "duplicate", _("Duplicate"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "duplicate", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "duplicate");
  adw_alert_dialog_set_close_response (alert, "cancel");

  DuplicateDialogData *data = g_new0 (DuplicateDialogData, 1);
  data->page = g_object_ref (self);
  data->name_entry = name_entry;
  data->saves_check = saves_check;
  data->screenshots_check = screenshots_check;
  data->mods_check = mods_check;
  data->resourcepacks_check = resourcepacks_check;
  data->shaderpacks_check = shaderpacks_check;
  data->configs_check = configs_check;
  data->logs_check = logs_check;
  data->stats_check = stats_check;

  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_duplicate_response, data);
}

static void
on_delete_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  ChangeDirectoryWait *wait = user_data;
  NuvashaLauncherInstancePage *self = wait->page;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_delete_finish (NUVASHALAUNCHER_INSTANCE_MANAGER (source),
                                           result, &error))
    {
      /* The instance is still registered: stay on its page. */
      instance_page_show_error (self, error);
      g_object_unref (self);
      nuvashalauncher_task_scope_unref (wait->operation);
      g_free (wait);
      return;
    }

  /* Nothing more to do here: the instance left the list, and the window
     closes the tab of an instance that is no longer in it. Asking this
     page to close itself would mean two places deciding the same thing. */

  g_object_unref (self);
  nuvashalauncher_task_scope_unref (wait->operation);
  g_free (wait);
}

static void
on_delete_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "delete") == 0 && self->manager != NULL)
     {
       ChangeDirectoryWait *wait = g_new0 (ChangeDirectoryWait, 1);
       wait->page = g_object_ref (self);
       wait->operation = nuvashalauncher_instance_manager_delete_async (
         self->manager, self->instance, TRUE, on_delete_ready, wait);
     }

  g_object_unref (self);
}

void
on_delete_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *heading = g_strdup_printf (_("Delete “%s”?"), name);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (heading, NULL));

  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);

  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, "delete", _("Delete"));
  adw_alert_dialog_set_response_appearance (alert, "delete",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");

  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_delete_chosen, g_object_ref (self));
}

/* ---------------------------------------------------------- *
 * Launch Offline with Custom Username
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherInstancePage *page;
  GtkWidget *entry;
} LaunchOfflineDialogData;

static void
launch_offline_dialog_data_free (LaunchOfflineDialogData *data)
{
  g_clear_object (&data->page);
  g_free (data);
}

static gboolean
offline_username_is_valid (const char *name)
{
  if (name == NULL || name[0] == '\0')
    return FALSE;
  gsize len = strlen (name);
  if (len > 16)
    return FALSE;
  for (gsize i = 0; i < len; i++)
    {
      char c = name[i];
      if (!g_ascii_isalnum (c) && c != '_')
        return FALSE;
    }
  return TRUE;
}

static void
on_launch_offline_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  LaunchOfflineDialogData *data = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "launch") == 0 && data->page != NULL && data->page->launcher != NULL)
    {
      if (nuvashalauncher_launch_state_is_busy (
            nuvashalauncher_launcher_get_state (data->page->launcher)))
        {
          instance_page_show_toast (data->page, _("This instance is already running"));
        }
      else
        {
          const char *raw = gtk_editable_get_text (GTK_EDITABLE (data->entry));
          g_autofree char *trimmed = g_strstrip (g_strdup (raw != NULL ? raw : ""));
          const char *username = trimmed[0] != '\0' ? trimmed : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME;

          if (!offline_username_is_valid (username))
            {
              instance_page_show_toast (
                data->page,
                _("Username must be 1–16 characters (letters, numbers, and underscores only)."));
            }
          else
            {
              nuvashalauncher_launcher_set_offline_username (data->page->launcher, username);
              nuvashalauncher_launcher_start (data->page->launcher);
            }
        }
    }

  launch_offline_dialog_data_free (data);
}

static void
on_launch_offline_entry_changed (GtkEditable *editable, gpointer user_data)
{
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (user_data);
  const char *raw = gtk_editable_get_text (editable);
  g_autofree char *trimmed = g_strstrip (g_strdup (raw != NULL ? raw : ""));
  gboolean valid = (trimmed[0] == '\0') || offline_username_is_valid (trimmed);
  if (valid)
    gtk_widget_remove_css_class (GTK_WIDGET (editable), "error");
  else
    gtk_widget_add_css_class (GTK_WIDGET (editable), "error");
  adw_alert_dialog_set_response_enabled (alert, "launch", valid);
}

void
on_launch_offline_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  if (self->launcher == NULL)
    return;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    {
      instance_page_show_toast (self, _("This instance is already running"));
      return;
    }

  NuvashaLauncherAccounts *accounts = nuvashalauncher_launcher_get_accounts (self->launcher);
  if (accounts == NULL || !nuvashalauncher_accounts_has_microsoft (accounts))
    {
      instance_page_show_toast (self, _("Sign in with a Microsoft account to play."));
      return;
    }

  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Launch Offline"),
                          _("Enter a one-shot offline username for this session.")));

  GtkWidget *entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), _("Username"));
  gtk_entry_set_max_length (GTK_ENTRY (entry), 16);
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  NuvashaLauncherAccount *active = nuvashalauncher_accounts_get_active (accounts);
  gtk_editable_set_text (GTK_EDITABLE (entry),
                         (active != NULL && active->name != NULL && active->name[0] != '\0')
                           ? active->name
                           : NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME);
  adw_alert_dialog_set_extra_child (alert, entry);

  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "launch", _("Launch"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "launch", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "launch");
  adw_alert_dialog_set_close_response (alert, "cancel");
  g_signal_connect (entry, "changed", G_CALLBACK (on_launch_offline_entry_changed), alert);
  on_launch_offline_entry_changed (GTK_EDITABLE (entry), alert);

  LaunchOfflineDialogData *data = g_new0 (LaunchOfflineDialogData, 1);
  data->page = g_object_ref (self);
  data->entry = entry;

  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_launch_offline_response, data);
}

/* ---------------------------------------------------------- *
 * Create .desktop Shortcut
 * ---------------------------------------------------------- */

typedef struct {
  NuvashaLauncherInstancePage *page;
  AdwAlertDialog *alert;
  GtkWidget *name_entry;
  GtkWidget *offline_entry;
  GtkWidget *app_menu_check;
  GtkWidget *desktop_check;
} ShortcutDialogData;

static void
update_shortcut_create_enabled (ShortcutDialogData *data)
{
  gboolean any_target =
    gtk_check_button_get_active (GTK_CHECK_BUTTON (data->app_menu_check)) ||
    gtk_check_button_get_active (GTK_CHECK_BUTTON (data->desktop_check));
  const char *raw = gtk_editable_get_text (GTK_EDITABLE (data->offline_entry));
  g_autofree char *trimmed = g_strstrip (g_strdup (raw != NULL ? raw : ""));
  gboolean user_ok = (trimmed[0] == '\0') || offline_username_is_valid (trimmed);
  if (user_ok)
    gtk_widget_remove_css_class (data->offline_entry, "error");
  else
    gtk_widget_add_css_class (data->offline_entry, "error");
  adw_alert_dialog_set_response_enabled (data->alert, "create", any_target && user_ok);
}

static void
on_shortcut_target_toggled (GtkCheckButton *button G_GNUC_UNUSED, gpointer user_data)
{
  update_shortcut_create_enabled (user_data);
}

static void
on_shortcut_offline_changed (GtkEditable *editable G_GNUC_UNUSED, gpointer user_data)
{
  update_shortcut_create_enabled (user_data);
}

static void
shortcut_dialog_data_free (ShortcutDialogData *data)
{
  g_clear_object (&data->page);
  g_free (data);
}

static void
on_create_shortcut_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  ShortcutDialogData *data = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "create") == 0 && data->page != NULL && data->page->instance != NULL)
    {
      const char *name = gtk_editable_get_text (GTK_EDITABLE (data->name_entry));
      const char *offline_raw = gtk_editable_get_text (GTK_EDITABLE (data->offline_entry));
      g_autofree char *offline_user = g_strstrip (g_strdup (offline_raw != NULL ? offline_raw : ""));
      NuvashaLauncherShortcutTarget targets = 0;

      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->app_menu_check)))
        targets |= NUVASHALAUNCHER_SHORTCUT_APP_MENU;
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (data->desktop_check)))
        targets |= NUVASHALAUNCHER_SHORTCUT_DESKTOP;

      if (offline_user[0] != '\0' && !offline_username_is_valid (offline_user))
        {
          instance_page_show_toast (
            data->page,
            _("Username must be 1–16 characters (letters, numbers, and underscores only)."));
        }
      else if (targets != 0)
        {
          g_autoptr (GError) error = NULL;
          g_autofree char *created_path = NULL;
          if (nuvashalauncher_desktop_shortcut_create (
                data->page->instance, name, NULL, NULL,
                offline_user[0] != '\0' ? offline_user : NULL,
                targets, &created_path, &error))
            instance_page_show_toast (data->page, _("Shortcut created"));
          else
            instance_page_show_error (data->page, error);
        }
    }
}

void
on_create_shortcut_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  if (self->instance == NULL)
    return;

  g_autofree char *inst_name = instance_string (self->instance, "name");
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Create Shortcut"), NULL));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *name_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (name_entry), _("Shortcut name"));
  gtk_entry_set_activates_default (GTK_ENTRY (name_entry), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (name_entry), inst_name != NULL ? inst_name : "");
  gtk_box_append (GTK_BOX (box), name_entry);

  GtkWidget *offline_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (offline_entry), _("Optional offline username"));
  gtk_entry_set_max_length (GTK_ENTRY (offline_entry), 16);
  gtk_entry_set_activates_default (GTK_ENTRY (offline_entry), TRUE);
  gtk_box_append (GTK_BOX (box), offline_entry);

  GtkWidget *app_menu_check = gtk_check_button_new_with_label (_("Add to application menu"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (app_menu_check), TRUE);
  gtk_box_append (GTK_BOX (box), app_menu_check);

  GtkWidget *desktop_check = gtk_check_button_new_with_label (_("Add to desktop"));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (desktop_check), FALSE);
  gtk_box_append (GTK_BOX (box), desktop_check);

  adw_alert_dialog_set_extra_child (alert, box);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "create", _("Create"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "create", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "create");
  adw_alert_dialog_set_close_response (alert, "cancel");

  ShortcutDialogData *data = g_new0 (ShortcutDialogData, 1);
  data->page = g_object_ref (self);
  data->alert = alert;
  data->name_entry = name_entry;
  data->offline_entry = offline_entry;
  data->app_menu_check = app_menu_check;
  data->desktop_check = desktop_check;
  g_object_set_data_full (G_OBJECT (alert), "nuvashalauncher-shortcut-data",
                          data, (GDestroyNotify) shortcut_dialog_data_free);

  g_signal_connect (app_menu_check, "toggled", G_CALLBACK (on_shortcut_target_toggled), data);
  g_signal_connect (desktop_check, "toggled", G_CALLBACK (on_shortcut_target_toggled), data);
  g_signal_connect (offline_entry, "changed", G_CALLBACK (on_shortcut_offline_changed), data);

  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_create_shortcut_response, data);
}
