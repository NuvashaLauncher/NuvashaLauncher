/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Directory, duplicate, delete and export operations for an instance page. */

#include "instance-page-private.h"
#include "modpack/modpack-curseforge.h"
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
        g_autoptr (GError) cf_error = NULL;
        if (nuvashalauncher_cf_modpack_export_zip (self->instance, path,
                                                   self->export_version, NULL, &cf_error))
          instance_page_show_toast (self, _("CurseForge modpack exported."));
        else
          instance_page_show_error (self, cf_error);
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
nuvashalauncher_export_modpack_dialog_init (NuvashaLauncherExportModpackDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  g_signal_connect_swapped (self->cancel_button, "clicked",
                            G_CALLBACK (adw_dialog_close), self);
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

  if (self->export_operation != NULL)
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

static void
on_duplicate_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstancePage) self = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "duplicate") != 0)
    return;

  ChangeDirectoryWait *wait = g_new0 (ChangeDirectoryWait, 1);
  wait->page = g_object_ref (self);
  wait->operation = nuvashalauncher_instance_manager_duplicate_async (
    self->manager, self->instance, on_duplicate_ready, wait);
}

void
on_duplicate_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autofree char *name = instance_string (self->instance, "name");
  g_autofree char *heading = g_strdup_printf (_("Duplicate “%s”?"), name);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, NULL));

  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "duplicate", _("Duplicate"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "duplicate", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_duplicate_response, g_object_ref (self));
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
