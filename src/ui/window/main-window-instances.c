/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "java/java.h"
#include "pages/instance/instance-page.h"
#include "util/i18n.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"

/* ---------------------------------------------------------- *
 * Instance dialogs and selection
 * ---------------------------------------------------------- */

static AdwDialog *
dialog_of_instance (NuvashaLauncherMainWindow *self, const char *id)
{
  if (id == NULL || self->instance_dialogs == NULL)
    return NULL;

  return g_hash_table_lookup (self->instance_dialogs, id);
}

static void
on_instance_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *id = g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-instance-id");

  adw_dialog_set_child (dialog, NULL);
  if (id != NULL && self->model != NULL)
    {
      NuvashaLauncherInstance *instance =
        nuvashalauncher_instance_manager_get_by_id (self->model->manager, id);
      gulong handler = (gulong) GPOINTER_TO_SIZE (
        g_object_get_data (G_OBJECT (dialog), "nuvashalauncher-rename-handler"));

      if (instance != NULL && handler != 0)
        g_signal_handler_disconnect (instance, handler);
      if (self->instance_dialogs != NULL)
        g_hash_table_remove (self->instance_dialogs, id);
    }
}

static void
on_instance_renamed (NuvashaLauncherInstance *instance,
                     GParamSpec              *pspec G_GNUC_UNUSED,
                     gpointer                 user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  const char *id = nuvashalauncher_instance_get_id (instance);
  AdwDialog *dialog = NULL;
  g_autofree char *name = NULL;

  if (id == NULL || self->model == NULL)
    return;

  dialog = dialog_of_instance (self, id);
  if (dialog == NULL)
    return;

  g_object_get (instance, "name", &name, NULL);
  adw_dialog_set_title (dialog, name != NULL ? name : "");
}

static void
open_instance_dialog_page (NuvashaLauncherMainWindow *self,
                           NuvashaLauncherInstance   *instance,
                           const char                *page_name)
{
  const char *id = nuvashalauncher_instance_get_id (instance);
  AdwDialog *dialog = NULL;
  NuvashaLauncherInstancePage *page = NULL;
  g_autofree char *name = NULL;

  if (id == NULL || self->model == NULL)
    return;

  dialog = dialog_of_instance (self, id);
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

  g_object_get (instance, "name", &name, NULL);

  dialog = adw_dialog_new ();
  adw_dialog_set_title (dialog, name != NULL ? name : "");
  adw_dialog_set_content_width (dialog, 900);
  adw_dialog_set_content_height (dialog, 620);
  nuvashalauncher_instance_page_add_breakpoint (page, dialog);
  adw_dialog_set_child (dialog, GTK_WIDGET (page));

  g_object_set_data_full (G_OBJECT (dialog), "nuvashalauncher-instance-id",
                          g_strdup (id), g_free);
  if (self->instance_dialogs != NULL)
    g_hash_table_insert (self->instance_dialogs, g_strdup (id), dialog);
  g_signal_connect_object (dialog, "closed",
                           G_CALLBACK (on_instance_dialog_closed), self, 0);

  gulong handler = g_signal_connect_object (
    instance, "notify::name", G_CALLBACK (on_instance_renamed), self, 0);
  g_object_set_data (G_OBJECT (dialog), "nuvashalauncher-rename-handler",
                     GSIZE_TO_POINTER ((gsize) handler));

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

void
window_toggle_instance_launch (NuvashaLauncherMainWindow *self,
                               NuvashaLauncherInstance   *instance)
{
  if (self == NULL || self->model == NULL || self->model->manager == NULL ||
      instance == NULL)
    return;

  const char *id = nuvashalauncher_instance_get_id (instance);
  NuvashaLauncher *launcher = window_launcher (self, id);

  if (launcher == NULL)
    return;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    nuvashalauncher_ui_confirm_stop (GTK_WIDGET (self), launcher);
  else
    {
      g_autofree char *java_path = NULL;

      g_object_get (instance, "java-path", &java_path, NULL);
      if (java_path != NULL && !nuvashalauncher_java_is_executable (java_path))
        nuvashalauncher_instance_manager_set_string (self->model->manager, instance,
                                                     "java-path", NULL, NULL);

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
on_instance_folder_opened (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherMainWindow) self = user_data;
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
      !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      self->ui.toast_overlay != NULL)
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                    GTK_WIDGET (self->ui.toast_overlay), error);
}

void
window_open_instance_folder (NuvashaLauncherMainWindow *self,
                             NuvashaLauncherInstance   *instance)
{
  g_autofree char *directory = NULL;

  if (self == NULL || instance == NULL)
    return;

  g_object_get (instance, "directory", &directory, NULL);
  if (directory == NULL || *directory == '\0')
    return;

  g_autoptr (GFile) file = g_file_new_for_path (directory);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_launch (launcher, GTK_WINDOW (self), NULL,
                            on_instance_folder_opened, g_object_ref (self));
}

typedef struct {
  NuvashaLauncherMainWindow *window;
  NuvashaLauncherInstance *instance;
  GtkWidget *entry;
  NuvashaLauncherTaskScope *operation;
} InstanceActionJob;

static void
instance_action_job_free (InstanceActionJob *job)
{
  if (job == NULL)
    return;
  g_clear_object (&job->window);
  g_clear_object (&job->instance);
  g_clear_pointer (&job->operation, nuvashalauncher_task_scope_unref);
  g_free (job);
}

static void
on_window_duplicate_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  InstanceActionJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) copy =
    nuvashalauncher_instance_manager_duplicate_finish (
      NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error);

  if (job->window != NULL && job->window->ui.toast_overlay != NULL)
    {
      if (copy == NULL)
        nuvashalauncher_ui_error_toast (GTK_WIDGET (job->window),
                                        GTK_WIDGET (job->window->ui.toast_overlay), error);
      else
        nuvashalauncher_ui_show_toast (GTK_WIDGET (job->window),
                                       GTK_WIDGET (job->window->ui.toast_overlay),
                                       _("Instance duplicated"));
    }

  instance_action_job_free (job);
}

static void
on_window_duplicate_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  InstanceActionJob *job = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "duplicate") == 0 &&
      job->window != NULL && job->window->model != NULL &&
      job->window->model->manager != NULL && job->instance != NULL)
    {
      const char *name = gtk_editable_get_text (GTK_EDITABLE (job->entry));
      NuvashaLauncherDuplicateFlags flags =
        NUVASHALAUNCHER_DUPLICATE_SAVES |
        NUVASHALAUNCHER_DUPLICATE_SCREENSHOTS |
        NUVASHALAUNCHER_DUPLICATE_MODS |
        NUVASHALAUNCHER_DUPLICATE_RESOURCEPACKS |
        NUVASHALAUNCHER_DUPLICATE_SHADERPACKS |
        NUVASHALAUNCHER_DUPLICATE_CONFIGS;

      job->operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
        job->window->model->manager, job->instance,
        (name != NULL && *name != '\0') ? name : NULL,
        flags, on_window_duplicate_ready, job);
      return;
    }

  instance_action_job_free (job);
}

void
window_duplicate_instance (NuvashaLauncherMainWindow *self,
                           NuvashaLauncherInstance   *instance)
{
  g_autofree char *name = NULL;

  if (self == NULL || instance == NULL)
    return;

  g_object_get (instance, "name", &name, NULL);
  const char *display = (name != NULL && *name != '\0') ? name : "";
  g_autofree char *heading = g_strdup_printf (_("Duplicate “%s”"), display);
  g_autofree char *default_copy = g_strdup_printf (_("Copy of %s"), display);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, NULL));

  GtkWidget *entry = gtk_entry_new ();
  gtk_entry_set_max_length (GTK_ENTRY (entry), NUVASHALAUNCHER_INSTANCE_MAX_NAME_CHARS);
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), _("New instance name"));
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  gtk_editable_set_text (GTK_EDITABLE (entry), default_copy);

  adw_alert_dialog_set_extra_child (alert, entry);
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert, "cancel", _("Cancel"),
                                  "duplicate", _("Duplicate"), NULL);
  adw_alert_dialog_set_response_appearance (alert, "duplicate", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "duplicate");
  adw_alert_dialog_set_close_response (alert, "cancel");

  InstanceActionJob *job = g_new0 (InstanceActionJob, 1);
  job->window = g_object_ref (self);
  job->instance = g_object_ref (instance);
  job->entry = entry;

  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_window_duplicate_response, job);
}

static void
on_window_delete_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  InstanceActionJob *job = user_data;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_delete_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error) &&
      job->window != NULL && job->window->ui.toast_overlay != NULL)
    nuvashalauncher_ui_error_toast (GTK_WIDGET (job->window),
                                    GTK_WIDGET (job->window->ui.toast_overlay), error);

  instance_action_job_free (job);
}

static void
on_window_delete_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  InstanceActionJob *job = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "delete") == 0 &&
      job->window != NULL && job->window->model != NULL &&
      job->window->model->manager != NULL && job->instance != NULL)
    {
      job->operation = nuvashalauncher_instance_manager_delete_async (
        job->window->model->manager, job->instance, TRUE,
        on_window_delete_ready, job);
      return;
    }

  instance_action_job_free (job);
}

void
window_delete_instance (NuvashaLauncherMainWindow *self,
                        NuvashaLauncherInstance   *instance)
{
  g_autofree char *name = NULL;

  if (self == NULL || instance == NULL)
    return;

  g_object_get (instance, "name", &name, NULL);
  const char *display = (name != NULL && *name != '\0') ? name : "";
  g_autofree char *heading = g_strdup_printf (_("Delete “%s”?"), display);
  AdwAlertDialog *alert = nuvashalauncher_ui_delete_dialog_new (
    heading, _("This permanently removes the instance and its worlds, mods, and settings."));

  InstanceActionJob *job = g_new0 (InstanceActionJob, 1);
  job->window = g_object_ref (self);
  job->instance = g_object_ref (instance);

  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_window_delete_response, job);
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

      if (nuvashalauncher_instance_manager_get_by_id (self->model->manager, id) == NULL)
        g_ptr_array_add (doomed, g_object_ref (dialog));
    }

  for (guint i = 0; i < doomed->len; i++)
    adw_dialog_force_close (g_ptr_array_index (doomed, i));
}

void
sync_grid_columns (NuvashaLauncherMainWindow *self)
{
  if (self->ui.instances == NULL || self->ui.selection == NULL)
    return;

  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->ui.selection));
  gboolean filtering = self->ui.search_needle != NULL && self->ui.search_needle[0] != '\0';
  guint max_cols = 1;

  if (self->ui.compact_grid)
    max_cols = 1;
  else if (self->ui.wide_grid && n_items > 2)
    max_cols = 3;
  else if (n_items > 1)
    max_cols = 2;

  gtk_grid_view_set_max_columns (self->ui.instances, max_cols);

  if (self->ui.grid_stack != NULL)
    gtk_stack_set_visible_child_name (self->ui.grid_stack,
                                      (filtering && n_items == 0) ? "no-results" : "grid");
}

/* Single-click and Enter open the instance management dialog at every window width. */
void
on_instance_list_activate (GtkGridView *grid G_GNUC_UNUSED,
                           guint        position,
                           gpointer     user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (self->ui.selection == NULL)
    return;

  g_autoptr (NuvashaLauncherInstance) instance =
    g_list_model_get_item (G_LIST_MODEL (self->ui.selection), position);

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
      gtk_editable_set_text (GTK_EDITABLE (self->ui.search_entry), "");
      adw_view_stack_set_visible_child_name (self->ui.stack, "loading");
      return;
    }

  GListStore *instances = nuvashalauncher_instance_manager_get_instances (self->model->manager);
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (instances));
  gboolean has_items = n_items > 0;

  if (has_items)
    {
      adw_view_stack_set_visible_child_name (self->ui.stack, "instances");
      sync_grid_columns (self);
    }
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (self->ui.search_entry), "");
      adw_view_stack_set_visible_child_name (self->ui.stack, "empty");
    }
}

static void
on_filter_property_changed (GObject *object G_GNUC_UNUSED,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer user_data)
{
  NuvashaLauncherMainWindow *self = user_data;

  if (self->ui.search_needle != NULL && *self->ui.search_needle != '\0')
    {
      gtk_filter_changed (GTK_FILTER (self->ui.filter), GTK_FILTER_CHANGE_DIFFERENT);
      sync_grid_columns (self);
    }
}

void
on_instances_changed (GListModel                *model,
                      guint                      position,
                      guint                      removed,
                      guint                      added,
                      NuvashaLauncherMainWindow *self)
{
  static const char *properties[] = { "notify::name", "notify::minecraft-version", "notify::loader" };

  /* Watch the original list so hidden instances can start matching too. */
  if (removed > 0)
    g_ptr_array_remove_range (self->ui.filter_signals, position, removed);
  for (guint i = 0; i < added; i++)
    {
      g_autoptr (GObject) instance = g_list_model_get_item (model, position + i);
      GSignalGroup *group = g_signal_group_new (NUVASHALAUNCHER_TYPE_INSTANCE);

      for (guint j = 0; j < G_N_ELEMENTS (properties); j++)
        g_signal_group_connect_object (group, properties[j],
                                       G_CALLBACK (on_filter_property_changed), self, 0);
      g_signal_group_set_target (group, instance);
      g_ptr_array_insert (self->ui.filter_signals, position + i, group);
    }

  update_visible_page (self);
  nuvashalauncher_main_window_model_drop_removed_launchers (self->model);
  close_dialogs_of_removed_instances (self);
}
