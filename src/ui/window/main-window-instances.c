/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "java/java.h"
#include "pages/instance/instance-page.h"
#include "widgets/ui-feedback.h"

/* ---------------------------------------------------------- *
 * Instance dialogs and grid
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
sync_grid_results (NuvashaLauncherMainWindow *self)
{
  if (self->ui.grid_model == NULL || self->ui.grid_stack == NULL)
    return;

  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->ui.grid_model));
  gboolean filtering = self->ui.search_needle != NULL && self->ui.search_needle[0] != '\0';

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
      sync_grid_results (self);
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
      sync_grid_results (self);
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
