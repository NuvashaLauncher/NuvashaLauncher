/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Directory, duplicate, delete and export operations for an instance page. */

#include "config.h"
#include "launcher/launcher.h"
#include "instance-page-private.h"
#include "app/errors.h"
#include "modpack/modpack-curseforge.h"
#include "app/desktop-shortcut.h"
#include "util/i18n.h"
#include "download/download.h"
#include "download/downloads.h"
#include "modpack/modpack.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"
#include "widgets/instance-actions.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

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
finish_export (NuvashaLauncherInstancePage *self)
{
  if (self->export_download != NULL)
    {
      g_object_remove_weak_pointer (G_OBJECT (self->export_download),
                                    (gpointer *) &self->export_download);
      nuvashalauncher_download_finish (self->export_download);
      self->export_download = NULL;
    }
  g_clear_pointer (&self->export_operation, nuvashalauncher_task_scope_unref);
}

void
instance_page_report_chooser_error (NuvashaLauncherInstancePage *self, GError *error)
{
  if (error != NULL &&
      !g_error_matches (error, GTK_DIALOG_ERROR,
                        GTK_DIALOG_ERROR_CANCELLED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR,
                        GTK_DIALOG_ERROR_DISMISSED))
    instance_page_show_error (self, error);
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
          !nuvashalauncher_error_is_cancelled (error))
        instance_page_show_error (self, error);
    }
  else
    instance_page_show_toast (self, _("Modpack exported"));

  finish_export (self);

  g_object_unref (self);
}

static void
on_cf_export_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_cf_modpack_export_finish (result, &error))
    {
      if (error != NULL && !nuvashalauncher_error_is_cancelled (error))
        instance_page_show_error (self, error);
    }
  else
    instance_page_show_toast (self, _("CurseForge modpack exported"));

  finish_export (self);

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

  self->export_chooser_pending = FALSE;
  if (file == NULL)
    {
      instance_page_report_chooser_error (self, error);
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
    else
      {
        g_autofree char *name = instance_string (self->instance, "name");
        const char *label = self->export_as_zip && self->export_name && *self->export_name
                              ? self->export_name : name;
        self->export_download = nuvashalauncher_downloads_add (
          NUVASHALAUNCHER_DOWNLOAD_UPDATE, label != NULL ? label : _("Modpack export"));
        nuvashalauncher_download_set_detail (self->export_download, _("Exporting modpack"));
        g_object_add_weak_pointer (G_OBJECT (self->export_download),
                                   (gpointer *) &self->export_download);
        if (self->export_as_zip)
          self->export_operation = nuvashalauncher_cf_modpack_export_async (
            self->instance, path, self->export_name, self->export_version, NULL,
            on_export_progress, self, on_cf_export_done, g_object_ref (self));
        else
          self->export_operation = nuvashalauncher_modpack_export_async (
            self->instance, path, self->export_name, self->export_summary,
            self->export_version, self->export_include_transient,
            on_export_progress, self, on_export_done, g_object_ref (self));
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
  self->export_chooser_pending = TRUE;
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
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/export-modpack-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, name_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, summary_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherExportModpackDialog, version_row);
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
  g_signal_connect_object (self->cancel_button, "clicked",
                           G_CALLBACK (adw_dialog_close), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (self->format_zip_btn, "toggled",
                           G_CALLBACK (on_export_format_toggled), self, 0);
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
  g_autofree char *directory = instance_string (self->instance, "directory");
  g_autoptr (NuvashaLauncherModpackMetadata) mp =
    directory != NULL ? nuvashalauncher_modpack_metadata_read (directory) : NULL;
  g_autofree char *stored_name = NULL;
  g_autofree char *stored_summary = NULL;
  g_autofree char *stored_version = NULL;

  if (mp != NULL)
    {
      stored_name = g_strdup (mp->name);
      stored_summary = g_strdup (mp->summary);
      stored_version = g_strdup (mp->version_name != NULL && *mp->version_name != '\0'
                                 ? mp->version_name : mp->version_id);
    }

  dialog->page = g_object_ref (self);
  gtk_editable_set_text (GTK_EDITABLE (dialog->name_row),
                         stored_name != NULL && *stored_name != '\0' ? stored_name
                         : name != NULL ? name : "");
  gtk_editable_set_text (GTK_EDITABLE (dialog->summary_row),
                         stored_summary != NULL ? stored_summary : "");
  gtk_editable_set_text (GTK_EDITABLE (dialog->version_row),
                         stored_version != NULL ? stored_version : "");
  g_signal_connect_object (dialog->export_button, "clicked",
                           G_CALLBACK (on_export_metadata_continue), dialog, 0);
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

  if (self->export_operation != NULL || self->export_chooser_pending)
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
      g_autofree char *name =
        (directory != NULL && *directory != '\0') ? g_path_get_basename (directory) : NULL;

      gtk_label_set_text (GTK_LABEL (self->directory_path_label),
                          name != NULL ? name : "");
      gtk_widget_set_tooltip_text (GTK_WIDGET (self->directory_path_label), directory);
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

  if (nuvashalauncher_instance_manager_move_into_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error))
    {
      /* The instance stores the new path; the row reads it from there, so
         what it says is what the file says. */
      update_directory_row (self);
      invalidate_directory_dependent_tabs (self);
    }
  else if (!nuvashalauncher_error_is_cancelled (error))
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
      instance_page_report_chooser_error (self, error);

      g_object_unref (self);
      return;
    }

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    {
      instance_page_show_toast (self, _("The game is running; stop it before moving its "
                                      "directory"));
      g_object_unref (self);
      return;
    }

  g_autofree char *parent = g_file_get_path (file);
  set_moving (self, TRUE);
  ChangeDirectoryWait *wait = g_new0 (ChangeDirectoryWait, 1);
  wait->page = self;
  wait->operation = nuvashalauncher_instance_manager_move_into_async (
    self->manager, self->instance, parent, on_change_directory_ready, wait);
}

void
on_change_directory_clicked (GtkButton *button G_GNUC_UNUSED,
                             gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();

  gtk_file_dialog_set_title (dialog, _("Choose a Folder"));
  gtk_file_dialog_set_accept_label (dialog, _("Move Here"));
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());
  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_dialog_select_folder (dialog,
                                 GTK_IS_WINDOW (root) ? GTK_WINDOW (root)
                                                      : NULL,
                                 NULL, on_directory_chosen,
                                 g_object_ref (self));
}

void
on_open_folder_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  nuvashalauncher_ui_open_instance_folder (self->toast_overlay, self->instance);
}

void
on_duplicate_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  nuvashalauncher_ui_duplicate_instance (self->toast_overlay, self->manager, self->instance);
}

void
on_delete_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherInstancePage *self = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);

  nuvashalauncher_ui_delete_instance (self->toast_overlay, self->manager, self->launcher);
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

          if (!nuvashalauncher_offline_username_is_valid (username))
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
  gboolean valid = (trimmed[0] == '\0') || nuvashalauncher_offline_username_is_valid (trimmed);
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
                          _("Choose a username for this offline session only.")));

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
  g_signal_connect_object (entry, "changed", G_CALLBACK (on_launch_offline_entry_changed), alert, 0);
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
  GtkWidget *name_entry;
} ShortcutDialogData;

static void
shortcut_dialog_data_free (ShortcutDialogData *data)
{
  g_clear_object (&data->page);
  g_free (data);
}

static void
on_create_shortcut_done (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstancePage) page = NUVASHALAUNCHER_INSTANCE_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autofree char *created_path = NULL;

  if (nuvashalauncher_desktop_shortcut_create_finish (result, &created_path, &error))
    {
      if (page->toast_overlay != NULL)
        instance_page_show_toast (page, _("Shortcut created"));
    }
  else if (page->toast_overlay != NULL && !nuvashalauncher_error_is_cancelled (error))
    {
      instance_page_show_error (page, error);
    }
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
      nuvashalauncher_desktop_shortcut_create_async (
        data->page->instance, name, NULL, NULL, NULL, NULL,
        on_create_shortcut_done, g_object_ref (data->page));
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

  GtkWidget *name_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (name_entry), _("Shortcut name"));
  gtk_entry_set_activates_default (GTK_ENTRY (name_entry), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (name_entry), inst_name != NULL ? inst_name : "");

  adw_alert_dialog_set_extra_child (alert, name_entry);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "create", _("Create"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "create", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "create");
  adw_alert_dialog_set_close_response (alert, "cancel");

  ShortcutDialogData *data = g_new0 (ShortcutDialogData, 1);
  data->page = g_object_ref (self);
  data->name_entry = name_entry;
  g_object_set_data_full (G_OBJECT (alert), "nuvashalauncher-shortcut-data",
                          data, (GDestroyNotify) shortcut_dialog_data_free);

  adw_alert_dialog_choose (alert, instance_page_dialog_parent (self), NULL,
                           on_create_shortcut_response, data);
}
