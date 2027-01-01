/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "java/java.h"
#include "dialogs/java-downloader-dialog.h"
#include "minecraft/minecraft-resolve.h"
#include "util/i18n.h"
#include "pages/instance/instance-page.h"
#include "widgets/ui-feedback.h"

/* ---------------------------------------------------------- *
 * Instance dialogs and grid
 * ---------------------------------------------------------- */

static void
on_instance_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *id = g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-instance-id");

  adw_dialog_set_child (dialog, NULL);
  if (self->instance_dialogs != NULL && id != NULL)
    g_hash_table_remove (self->instance_dialogs, id);
}

static void
reconnect_instance (NuvashaLauncherMainWindow *self, NuvashaLauncherInstance *item, const char *dir)
{
  g_autoptr (GError) error = NULL;
  if (self->model && !nuvashalauncher_instance_manager_reconnect (self->model->manager, item, dir, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Could Not Reconnect Instance"), error);
}

static void
on_located_folder (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherMainWindow) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), result, &error);
  if (!file && g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    return;
  if (!file || !g_file_peek_path (file))
    {
      if (!error)
        error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Choose a local folder."));
      nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Could Not Open Folder"), error);
      return;
    }
  reconnect_instance (self, g_object_get_data (source, "instance"), g_file_peek_path (file));
}

static void
on_reconnect_response (AdwAlertDialog *dialog, const char *response, NuvashaLauncherMainWindow *self)
{
  NuvashaLauncherInstance *item = g_object_get_data (G_OBJECT (dialog), "instance");
  if (g_str_equal (response, "retry"))
    reconnect_instance (self, item, NULL);
  else if (g_str_equal (response, "locate"))
    {
      g_autoptr (GtkFileDialog) chooser = gtk_file_dialog_new ();
      gtk_file_dialog_set_title (chooser, _("Locate Instance Folder"));
      g_object_set_data_full (G_OBJECT (chooser), "instance", g_object_ref (item), g_object_unref);
      gtk_file_dialog_select_folder (chooser, GTK_WINDOW (self), NULL, on_located_folder, g_object_ref (self));
    }
}

static void
show_reconnect (NuvashaLauncherMainWindow *self, NuvashaLauncherInstance *instance)
{
  g_autofree char *dir = NULL;
  g_object_get (instance, "directory", &dir, NULL);
  g_autofree char *body = g_strdup_printf (_("Reconnect the drive or locate the folder previously at “%s”."), dir);
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("Instance Unavailable"), body));
  adw_alert_dialog_add_responses (dialog, "cancel", _("_Cancel"), "locate", _("_Locate Folder…"),
                                  "retry", _("_Retry"), NULL);
  adw_alert_dialog_set_close_response (dialog, "cancel");
  adw_alert_dialog_set_default_response (dialog, "retry");
  g_object_set_data_full (G_OBJECT (dialog), "instance", g_object_ref (instance), g_object_unref);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_reconnect_response), self, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
open_instance_dialog_page (NuvashaLauncherMainWindow *self,
                           NuvashaLauncherInstance   *instance,
                           const char                *page_name)
{
  if (nuvashalauncher_instance_is_unavailable (instance))
    {
      show_reconnect (self, instance);
      return;
    }
  const char *id = nuvashalauncher_instance_get_id (instance);
  AdwDialog *dialog = NULL;
  NuvashaLauncherInstancePage *page = NULL;

  if (id == NULL || self->model == NULL || self->instance_dialogs == NULL)
    return;

  dialog = g_hash_table_lookup (self->instance_dialogs, id);
  if (dialog != NULL)
    {
      GtkWidget *child = adw_dialog_get_child (dialog);
      if (page_name != NULL && child != NULL && NUVASHALAUNCHER_IS_INSTANCE_PAGE (child))
        nuvashalauncher_instance_page_show_page (NUVASHALAUNCHER_INSTANCE_PAGE (child), page_name);
      adw_dialog_present (dialog, GTK_WIDGET (self));
      return;
    }

  page = nuvashalauncher_instance_page_new (self->model->manager, instance,
                                            self->model->settings,
                                            window_launcher (self, id));
  if (page_name != NULL)
    nuvashalauncher_instance_page_show_page (page, page_name);

  dialog = adw_dialog_new ();
  g_object_bind_property (instance, "name", dialog, "title", G_BINDING_SYNC_CREATE);
  adw_dialog_set_content_width (dialog, 900);
  adw_dialog_set_content_height (dialog, 620);
  adw_dialog_set_child (dialog, GTK_WIDGET (page));

  g_object_set_data_full (G_OBJECT (dialog), "nuvashalauncher-instance-id",
                          g_strdup (id), g_free);
  g_hash_table_insert (self->instance_dialogs, g_strdup (id), dialog);
  g_signal_connect_object (dialog, "closed",
                           G_CALLBACK (on_instance_dialog_closed), self, 0);

  adw_dialog_present (dialog, GTK_WIDGET (self));
}

void
open_instance_dialog (NuvashaLauncherMainWindow *self, NuvashaLauncherInstance *instance)
{
  open_instance_dialog_page (self, instance, NULL);
}

void
nuvashalauncher_main_window_show_crash_logs (NuvashaLauncherMainWindow *self,
                                             NuvashaLauncher           *launcher)
{
  NuvashaLauncherInstance *instance;

  g_return_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self));
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher));

  instance = nuvashalauncher_launcher_get_instance (launcher);
  if (instance == NULL)
    return;

  open_instance_dialog_page (self, instance, "logs");
}

static void
on_automatic_once (AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response, NuvashaLauncher *launcher)
{
  if (!g_str_equal (response, "automatic") ||
      nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    return;
  nuvashalauncher_launcher_set_quick_play (launcher, NULL, NULL);
  nuvashalauncher_launcher_start_automatic_once (launcher);
}

void
window_toggle_instance_launch (NuvashaLauncherMainWindow *self,
                               NuvashaLauncherInstance   *instance)
{
  if (self == NULL || self->model == NULL || self->model->manager == NULL ||
      instance == NULL)
    return;

  if (nuvashalauncher_instance_is_unavailable (instance))
    {
      show_reconnect (self, instance);
      return;
    }
  const char *id = nuvashalauncher_instance_get_id (instance);
  NuvashaLauncher *launcher = window_launcher (self, id);

  if (launcher == NULL)
    return;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    nuvashalauncher_ui_confirm_stop (GTK_WIDGET (self), launcher);
  else
    {
      g_autofree char *path = NULL;
      g_object_get (instance, "java-path", &path, NULL);
      if (path != NULL && *path && !nuvashalauncher_java_is_executable (path))
        {
          g_autofree char *body = g_strdup_printf (
            _("“%s” is unavailable. Choose Java automatically for this launch? Your saved choice will stay the same."), path);
          AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
            _("Java Unavailable"), body, "automatic", _("Use Automatic Once"), ADW_RESPONSE_DEFAULT);
          g_signal_connect_object (dialog, "response", G_CALLBACK (on_automatic_once), launcher, 0);
          adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
          return;
        }
      nuvashalauncher_launcher_set_quick_play (launcher, NULL, NULL);
      nuvashalauncher_launcher_start (launcher);
    }
}

void
window_open_instance_logs (NuvashaLauncherMainWindow *self,
                           NuvashaLauncherInstance   *instance)
{
  if (self != NULL && instance != NULL)
    open_instance_dialog_page (self, instance, "logs");
}

static void
close_dialogs_of_removed_instances (NuvashaLauncherMainWindow *self)
{
  GHashTableIter iter;
  gpointer key = NULL;
  gpointer value = NULL;
  g_autoptr (GPtrArray) doomed = g_ptr_array_new_with_free_func (g_object_unref);

  if (self->instance_dialogs == NULL)
    return;

  g_hash_table_iter_init (&iter, self->instance_dialogs);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      const char *id = key;
      AdwDialog *dialog = ADW_DIALOG (value);

      NuvashaLauncherInstance *item = nuvashalauncher_instance_manager_get_by_id (self->model->manager, id);
      if (!item || nuvashalauncher_instance_is_unavailable (item))
        g_ptr_array_add (doomed, g_object_ref (dialog));
    }

  for (guint i = 0; i < doomed->len; i++)
    adw_dialog_force_close (g_ptr_array_index (doomed, i));
}

/* Single-click and Enter open the instance management dialog at every window width. */
void
on_instance_list_activate (GtkGridView *grid G_GNUC_UNUSED,
                           guint        position,
                           gpointer     user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (self->ui.grid_model == NULL)
    return;

  g_autoptr (NuvashaLauncherInstance) instance =
    g_list_model_get_item (G_LIST_MODEL (self->ui.grid_model), position);

  if (instance == NULL)
    return;

  open_instance_dialog (self, instance);
}

void
update_visible_page (NuvashaLauncherMainWindow *self)
{
  if (self->ui.stack == NULL || self->model == NULL || self->model->manager == NULL)
    return;

  if (self->loading)
    {
      adw_view_stack_set_visible_child_name (self->ui.stack, "loading");
      return;
    }

  GListStore *instances = nuvashalauncher_instance_manager_get_instances (self->model->manager);
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (instances));

  adw_view_stack_set_visible_child_name (self->ui.stack, n_items > 0 ? "instances" : "empty");
}

void
on_instances_changed (GListModel                *model G_GNUC_UNUSED,
                      guint                      position G_GNUC_UNUSED,
                      guint                      removed G_GNUC_UNUSED,
                      guint                      added G_GNUC_UNUSED,
                      NuvashaLauncherMainWindow *self)
{
  update_visible_page (self);
  nuvashalauncher_main_window_model_drop_removed_launchers (self->model);
  close_dialogs_of_removed_instances (self);
}

static void
repair_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherMainWindow) self = data;
  g_autoptr (GError) error = NULL;
  if (!nuvashalauncher_repair_finish (result, &error))
    nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Could Not Repair Game Files"), error);
  else if (self->ui.toast_overlay)
    nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->ui.toast_overlay),
                                   _("Files repaired. Start Minecraft again."));
}

static void
library_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (NuvashaLauncherMainWindow) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);
  if (file && g_file_peek_path (file))
    nuvashalauncher_repair_async (g_object_get_data (source, "problem"), g_file_peek_path (file),
                                  repair_done, g_object_ref (self));
  else if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    {
      if (!error)
        error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Choose a local file."));
      nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Could Not Open File"), error);
    }
}

static void
repair_response (AdwAlertDialog *dialog, const char *response, NuvashaLauncherMainWindow *self)
{
  const GError *problem = g_object_get_data (G_OBJECT (dialog), "problem");
  if (!g_str_equal (response, "repair"))
    return;
  if (problem->code == NUVASHALAUNCHER_REPAIR_ASSETS)
    nuvashalauncher_repair_async (problem, NULL, repair_done, g_object_ref (self));
  else
    {
      g_autoptr (GtkFileDialog) chooser = gtk_file_dialog_new ();
      gtk_file_dialog_set_title (chooser, _("Locate Required Library"));
      g_object_set_data_full (G_OBJECT (chooser), "problem", g_error_copy (problem), (GDestroyNotify) g_error_free);
      gtk_file_dialog_open (chooser, GTK_WINDOW (self), NULL, library_chosen, g_object_ref (self));
    }
}

static void
on_install_java (AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response, NuvashaLauncherMainWindow *self)
{
  if (g_str_equal (response, "install"))
    adw_dialog_present (ADW_DIALOG (nuvashalauncher_java_downloader_dialog_new (NULL, 0)), GTK_WIDGET (self));
}

gboolean
window_offer_repair (NuvashaLauncherMainWindow *self, NuvashaLauncher *launcher)
{
  const GError *problem = nuvashalauncher_launcher_get_error (launcher);
  AdwAlertDialog *dialog;
  if (g_error_matches (problem, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_JAVA_UNAVAILABLE))
    {
      dialog = nuvashalauncher_ui_action_dialog (
        _("Java Unavailable"), _("Choose Java automatically for this launch? Your saved choice will stay the same."),
        "automatic", _("Use Automatic Once"), ADW_RESPONSE_DEFAULT);
      g_signal_connect_object (dialog, "response", G_CALLBACK (on_automatic_once), launcher, 0);
    }
  else if (g_error_matches (problem, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_JAVA_MISSING))
    {
      dialog = nuvashalauncher_ui_action_dialog (
        _("Java Required"), problem->message, "install", _("Download Java…"), ADW_RESPONSE_DEFAULT);
      g_signal_connect_object (dialog, "response", G_CALLBACK (on_install_java), self, 0);
    }
  else if (problem && problem->domain == NUVASHALAUNCHER_REPAIR_ERROR)
    {
      gboolean library = problem->code == NUVASHALAUNCHER_REPAIR_LIBRARY;
      dialog = nuvashalauncher_ui_action_dialog (
        library ? _("Required Library Unavailable") : _("Replace Game Files?"), problem->message,
        "repair", library ? _("Locate File…") : _("Replace"),
        library ? ADW_RESPONSE_DEFAULT : ADW_RESPONSE_DESTRUCTIVE);
      g_object_set_data_full (G_OBJECT (dialog), "problem", g_error_copy (problem), (GDestroyNotify) g_error_free);
      g_signal_connect_object (dialog, "response", G_CALLBACK (repair_response), self, 0);
    }
  else
    return FALSE;
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
  return TRUE;
}
