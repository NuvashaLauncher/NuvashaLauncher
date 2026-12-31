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
open_instance_dialog_page (NuvashaLauncherMainWindow *self,
                           NuvashaLauncherInstance   *instance,
                           const char                *page_name)
{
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
