/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "app/desktop-shortcut.h"
#include "instance-actions.h"
#include "ui-feedback.h"
#include "util/i18n.h"
#include "util/task.h"

typedef struct {
  AdwToastOverlay *overlay;
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherInstance *instance;
  NuvashaLauncher *launcher;
  GtkBuilder *options;
  NuvashaLauncherTaskScope *operation;
} InstanceAction;

static void
instance_action_free (InstanceAction *action)
{
  g_clear_object (&action->overlay);
  g_clear_object (&action->manager);
  g_clear_object (&action->instance);
  g_clear_object (&action->launcher);
  g_clear_object (&action->options);
  g_clear_pointer (&action->operation, nuvashalauncher_task_scope_unref);
  g_free (action);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (InstanceAction, instance_action_free)

static InstanceAction *
instance_action_new (AdwToastOverlay *overlay, NuvashaLauncherInstanceManager *manager,
                     NuvashaLauncherInstance *instance)
{
  InstanceAction *action = g_new0 (InstanceAction, 1);
  action->overlay = g_object_ref (overlay);
  action->manager = g_object_ref (manager);
  action->instance = g_object_ref (instance);
  return action;
}

static void
show_error (AdwToastOverlay *overlay, const GError *error)
{
  GtkWidget *widget = GTK_WIDGET (overlay);
  if (gtk_widget_get_root (widget) != NULL)
    nuvashalauncher_ui_error_toast (widget, widget, error);
}

static void
on_folder_opened (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (AdwToastOverlay) overlay = user_data;
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED))
    show_error (overlay, error);
}

void
nuvashalauncher_ui_open_instance_folder (AdwToastOverlay *overlay,
                                        NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = NULL;
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (overlay));

  g_object_get (instance, "directory", &directory, NULL);
  if (directory == NULL || *directory == '\0')
    return;

  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, on_folder_opened, g_object_ref (overlay));
}

static void
on_duplicate_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (InstanceAction) action = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) copy =
    nuvashalauncher_instance_manager_duplicate_finish (
      NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error);

  if (copy == NULL)
    show_error (action->overlay, error);
  else
    {
      g_autofree char *name = NULL;
      g_object_get (copy, "name", &name, NULL);
      g_autofree char *message = g_strdup_printf (_("Duplicated to “%s”"), name);
      nuvashalauncher_ui_show_toast (GTK_WIDGET (action->overlay),
                                     GTK_WIDGET (action->overlay), message);
    }
}

static void
on_duplicate_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  static const struct {
    const char *id;
    NuvashaLauncherDuplicateFlags flag;
  } options[] = {
    { "saves", NUVASHALAUNCHER_DUPLICATE_SAVES },
    { "screenshots", NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS },
    { "mods", NUVASHALAUNCHER_DUPLICATE_MODS },
    { "resourcepacks", NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS },
    { "shaderpacks", NUVASHALAUNCHER_DUPLICATE_SHADERPACKS },
    { "configs", NUVASHALAUNCHER_DUPLICATE_CONFIGS },
    { "logs", NUVASHALAUNCHER_DUPLICATE_LOGS },
    { "stats", NUVASHALAUNCHER_DUPLICATE_STATS },
  };
  g_autoptr (InstanceAction) action = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  NuvashaLauncherDuplicateFlags flags = 0;

  if (g_strcmp0 (response, "duplicate") != 0)
    return;

  GtkEditable *entry = GTK_EDITABLE (gtk_builder_get_object (action->options, "name"));
  g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (entry)));
  for (guint i = 0; i < G_N_ELEMENTS (options); i++)
    {
      GObject *check = gtk_builder_get_object (action->options, options[i].id);
      if (gtk_check_button_get_active (GTK_CHECK_BUTTON (check)))
        flags |= options[i].flag;
    }

  g_clear_object (&action->options);
  InstanceAction *pending = g_steal_pointer (&action);
  pending->operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
    pending->manager, pending->instance, *name != '\0' ? name : NULL, flags,
    on_duplicate_ready, pending);
}

void
nuvashalauncher_ui_duplicate_instance (AdwToastOverlay *overlay,
                                      NuvashaLauncherInstanceManager *manager,
                                      NuvashaLauncherInstance *instance)
{
  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  g_autofree char *heading = g_strdup_printf (_("Duplicate “%s”"), name);
  g_autofree char *copy_name = g_strdup_printf (_("Copy of %s"), name);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, NULL));
  InstanceAction *action = instance_action_new (overlay, manager, instance);

  action->options = gtk_builder_new_from_resource (
    NUVASHALAUNCHER_RESOURCE_PATH "/ui/duplicate-instance.ui");
  GtkEntry *entry = GTK_ENTRY (gtk_builder_get_object (action->options, "name"));
  gtk_entry_set_max_length (entry, NUVASHALAUNCHER_INSTANCE_MAX_NAME_CHARS);
  gtk_editable_set_text (GTK_EDITABLE (entry), copy_name);
  adw_alert_dialog_set_extra_child (alert,
    GTK_WIDGET (gtk_builder_get_object (action->options, "options")));
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "duplicate", _("Duplicate"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "duplicate", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "duplicate");
  adw_alert_dialog_set_close_response (alert, "cancel");
  adw_alert_dialog_choose (alert, GTK_WIDGET (overlay), NULL, on_duplicate_response, action);
}

static gboolean
can_delete (AdwToastOverlay *overlay, NuvashaLauncher *launcher)
{
  if (!nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    return TRUE;

  nuvashalauncher_ui_show_toast (GTK_WIDGET (overlay), GTK_WIDGET (overlay),
                                 _("Stop the game before deleting this instance."));
  return FALSE;
}

static void offer_shortcut_retry (AdwToastOverlay *overlay, const char *id);

static void
retry_shortcuts (AdwToast *toast, AdwToastOverlay *overlay)
{
  const char *id = g_object_get_data (G_OBJECT (toast), "instance-id");
  if (!nuvashalauncher_desktop_shortcut_cleanup (id))
    offer_shortcut_retry (overlay, id);
}

static void
offer_shortcut_retry (AdwToastOverlay *overlay, const char *id)
{
  AdwToast *toast = adw_toast_new (_("Instance removed. Some desktop shortcuts remain."));
  adw_toast_set_button_label (toast, _("Retry"));
  g_object_set_data_full (G_OBJECT (toast), "instance-id", g_strdup (id), g_free);
  g_signal_connect_object (toast, "button-clicked", G_CALLBACK (retry_shortcuts), overlay, 0);
  adw_toast_overlay_add_toast (overlay, toast);
}

static void
on_delete_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (InstanceAction) action = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_delete_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error))
    show_error (action->overlay, error);
  else if (g_object_get_data (G_OBJECT (action->instance), "shortcuts-pending"))
    offer_shortcut_retry (action->overlay, nuvashalauncher_instance_get_id (action->instance));
}

static void
on_delete_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (InstanceAction) action = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "delete") != 0 || !can_delete (action->overlay, action->launcher))
    return;

  InstanceAction *pending = g_steal_pointer (&action);
  pending->operation = nuvashalauncher_instance_manager_delete_async (
    pending->manager, pending->instance, TRUE, on_delete_ready, pending);
}

void
nuvashalauncher_ui_delete_instance (AdwToastOverlay *overlay,
                                   NuvashaLauncherInstanceManager *manager,
                                   NuvashaLauncher *launcher)
{
  if (launcher == NULL || !can_delete (overlay, launcher))
    return;

  NuvashaLauncherInstance *instance = nuvashalauncher_launcher_get_instance (launcher);
  g_autofree char *name = NULL;
  g_object_get (instance, "name", &name, NULL);
  g_autofree char *heading = g_strdup_printf (_("Delete “%s”?"), name);
  AdwAlertDialog *alert = nuvashalauncher_ui_delete_dialog_new (
    heading, _("This permanently removes the instance and its worlds, mods, and settings."));
  InstanceAction *action = instance_action_new (overlay, manager, instance);
  action->launcher = g_object_ref (launcher);
  adw_alert_dialog_choose (alert, GTK_WIDGET (overlay), NULL, on_delete_response, action);
}
