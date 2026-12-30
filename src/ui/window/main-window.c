/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* The nuvashalauncher main window: header bar menus, the filterable vertical
 * list of instances, and a collapsible right-hand inspector panel for the
 * selected instance. */

#include "config.h"
#include "loaders/loaders.h"
#include "main-window.h"
#include "main-window-private.h"
#include "app/application.h"
#include "app/errors.h"
#include "modpack/modpack.h"
#include "modpack/modpack-curseforge.h"
#include "modpack/modpack-prism.h"
#include "download/cache.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/i18n.h"
#include "launcher/launcher.h"
#include "util/settings.h"
#include "util/task.h"
#include "widgets/ui-feedback.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherMainWindow, nuvashalauncher_main_window, ADW_TYPE_APPLICATION_WINDOW)

typedef enum {
  IMPORT_ZIP_MODRINTH,
  IMPORT_ZIP_CURSEFORGE,
  IMPORT_ZIP_PRISM
} ImportZipKind;

typedef struct {
  NuvashaLauncherMainWindow *window;
  NuvashaLauncherInstanceManager *manager;
  NuvashaLauncherDownload *download;
  char *path;
} ImportFileJob;

static void
import_file_job_free (gpointer data)
{
  ImportFileJob *job = data;
  if (job == NULL)
    return;
  g_clear_object (&job->window);
  g_clear_object (&job->manager);
  g_clear_object (&job->download);
  g_free (job->path);
  g_free (job);
}

static void
detect_import_zip_thread (GTask        *task,
                          gpointer      source_object G_GNUC_UNUSED,
                          gpointer      task_data,
                          GCancellable *cancellable G_GNUC_UNUSED)
{
  const char *path = task_data;
  ImportZipKind kind = IMPORT_ZIP_MODRINTH;

  if (nuvashalauncher_modpack_is_curseforge_zip (path))
    kind = IMPORT_ZIP_CURSEFORGE;
  else if (nuvashalauncher_modpack_is_prism_zip (path))
    kind = IMPORT_ZIP_PRISM;

  g_task_return_int (task, (gssize) kind);
}

static void
on_prism_import_ready (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  ImportFileJob *job = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_modpack_import_prism_zip_finish (
      NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error);

  if (job->download != NULL)
    nuvashalauncher_download_finish (job->download);

  if (job->window != NULL && job->window->ui.toast_overlay != NULL)
    {
      if (instance == NULL)
        {
          if (!nuvashalauncher_error_is_cancelled (error))
            nuvashalauncher_ui_error_toast (GTK_WIDGET (job->window),
                                            GTK_WIDGET (job->window->ui.toast_overlay),
                                            error);
        }
      else
        {
          nuvashalauncher_ui_show_toast (GTK_WIDGET (job->window),
                                         GTK_WIDGET (job->window->ui.toast_overlay),
                                         _("Prism/MultiMC instance imported."));
        }
    }

  import_file_job_free (job);
}

static void
on_import_zip_detected (GObject      *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ImportFileJob *job = user_data;
  ImportZipKind kind = (ImportZipKind) g_task_propagate_int (G_TASK (result), NULL);

  if (kind == IMPORT_ZIP_CURSEFORGE)
    {
      nuvashalauncher_download_modpack_import_curseforge_zip (job->manager, job->path);
      import_file_job_free (job);
      return;
    }

  if (kind == IMPORT_ZIP_PRISM)
    {
      g_autofree char *base = g_path_get_basename (job->path);
      if (g_str_has_suffix (base, ".zip"))
        base[strlen (base) - 4] = '\0';

      job->download = g_object_ref (
        nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_MODPACK, base));
      nuvashalauncher_download_set_detail (job->download, _("Extracting files"));
      nuvashalauncher_modpack_import_prism_zip_async (
        job->manager, job->path, NULL,
        nuvashalauncher_download_get_cancellable (job->download),
        on_prism_import_ready, job);
      return;
    }

  nuvashalauncher_download_modpack_dialog_import_file (job->manager, job->path);
  import_file_job_free (job);
}

void
nuvashalauncher_main_window_import_file (NuvashaLauncherMainWindow *self, const char *path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self));
  g_return_if_fail (path != NULL && *path != '\0');
  g_return_if_fail (self->model != NULL && self->model->manager != NULL);

  ImportFileJob *job = g_new0 (ImportFileJob, 1);
  job->window = g_object_ref (self);
  job->manager = g_object_ref (self->model->manager);
  job->path = g_strdup (path);

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, on_import_zip_detected, job),
    detect_import_zip_thread, g_strdup (path), g_free);
}

static gboolean
any_launcher_running (NuvashaLauncherMainWindow *self)
{
  if (self->model == NULL || self->model->launchers == NULL)
    return FALSE;
  GHashTableIter iter;
  gpointer value = NULL;
  g_hash_table_iter_init (&iter, self->model->launchers);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    {
      if (nuvashalauncher_launcher_get_state (NUVASHALAUNCHER_LAUNCHER (value)) ==
          NUVASHALAUNCHER_LAUNCH_RUNNING)
        return TRUE;
    }
  return FALSE;
}

static void
restore_hidden_window (NuvashaLauncherMainWindow *self)
{
  if (!self->hidden_for_game)
    return;
  self->hidden_for_game = FALSE;
  gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
  gtk_window_present (GTK_WINDOW (self));
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self));
  if (app != NULL)
    g_application_release (G_APPLICATION (app));
}

static void
update_game_visibility (NuvashaLauncherMainWindow *self, NuvashaLauncherLaunchState state)
{
  if (state == NUVASHALAUNCHER_LAUNCH_RUNNING)
    {
      if (self->model != NULL && self->model->settings != NULL &&
          nuvashalauncher_settings_get_hide_on_launch (self->model->settings) &&
          !self->hidden_for_game)
        {
          GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self));
          if (app != NULL)
            g_application_hold (G_APPLICATION (app));
          self->hidden_for_game = TRUE;
          gtk_widget_set_visible (GTK_WIDGET (self), FALSE);
        }
      return;
    }

  if (state == NUVASHALAUNCHER_LAUNCH_STOPPED ||
      state == NUVASHALAUNCHER_LAUNCH_CRASHED ||
      state == NUVASHALAUNCHER_LAUNCH_FAILED)
    {
      if (self->hidden_for_game && !any_launcher_running (self))
        restore_hidden_window (self);
    }
}

static void
show_logs_after_crash (NuvashaLauncherMainWindow *self, NuvashaLauncher *launcher)
{
  gboolean show_logs = (self->model == NULL || self->model->settings == NULL) ||
    nuvashalauncher_settings_get_show_logs_on_crash (self->model->settings);
  if (show_logs)
    {
      if (self->hidden_for_game)
        restore_hidden_window (self);
      else
        {
          gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
          gtk_window_present (GTK_WINDOW (self));
        }
      nuvashalauncher_main_window_show_crash_logs (self, launcher);
    }
}

void
nuvashalauncher_main_window_handle_launcher_state (NuvashaLauncherMainWindow  *self,
                                                   NuvashaLauncher            *launcher,
                                                   NuvashaLauncherLaunchState  state,
                                                   const char                 *detail)
{
  g_autofree char *message = NULL;
  const char *what = NULL;

  g_return_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self));
  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher));

  update_game_visibility (self, state);

  switch (state)
    {
    case NUVASHALAUNCHER_LAUNCH_CRASHED:
      what = _("Minecraft crashed");
      nuvashalauncher_application_notify_if_inactive (
        G_APPLICATION (gtk_window_get_application (GTK_WINDOW (self))),
        "game-crash", what, detail);
      show_logs_after_crash (self, launcher);
      break;
    case NUVASHALAUNCHER_LAUNCH_FAILED:
      what = _("Minecraft could not start");
      nuvashalauncher_application_notify_if_inactive (
        G_APPLICATION (gtk_window_get_application (GTK_WINDOW (self))),
        "game-crash", what, detail);
      break;

    case NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN:
      what = _("Sign in with a Microsoft account to play.");
      break;

    default:
      return;
    }

  if (!detail || !*detail)
    message = g_strdup (what);
  else if (state == NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN)
    message = g_strdup (detail);
  else
    message = g_strdup_printf ("%s: %s", what, detail);

  if (self->ui.toast_overlay != NULL)
    {
      const GError *launch_error = nuvashalauncher_launcher_get_error (launcher);

      if (launch_error != NULL)
        nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                        GTK_WIDGET (self->ui.toast_overlay),
                                        launch_error);
      else
        nuvashalauncher_ui_show_toast (GTK_WIDGET (self),
                                       GTK_WIDGET (self->ui.toast_overlay),
                                       message);
    }
}

static void
on_standalone_launcher_state (NuvashaLauncher            *launcher,
                              NuvashaLauncherLaunchState  state,
                              const char                 *detail,
                              gpointer                    user_data)
{
  nuvashalauncher_main_window_handle_launcher_state (
    NUVASHALAUNCHER_MAIN_WINDOW (user_data), launcher, state, detail);
}

static gboolean
on_window_close_request (GtkWindow *window, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  int width = 0;
  int height = 0;

  if (self->window_settings != NULL)
    {
      gboolean maximized = gtk_window_is_maximized (window);

      if (!maximized)
        {
          gtk_window_get_default_size (window, &width, &height);
          if (width > 0)
            g_settings_set_int (self->window_settings, "window-width", width);
          if (height > 0)
            g_settings_set_int (self->window_settings, "window-height", height);
        }
      g_settings_set_boolean (self->window_settings, "window-maximized",
                              maximized);
    }

  if (self->model != NULL && self->model->manager != NULL &&
      nuvashalauncher_instance_manager_has_pending_saves (self->model->manager))
    nuvashalauncher_instance_manager_request_flush (self->model->manager);

  return FALSE;
}

/* The launcher of one instance, made when it is first asked for. It is
 * the one launcher the row and the page of that instance share, which
 * is what keeps a game from being started twice. */
NuvashaLauncher *
window_launcher (NuvashaLauncherMainWindow *self, const char *instance_id)
{
  return nuvashalauncher_main_window_model_get_or_create_launcher (
    self->model, instance_id, NULL);
}

static void
nuvashalauncher_main_window_init (NuvashaLauncherMainWindow *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  self->instance_dialogs = g_hash_table_new_full (
    g_str_hash, g_str_equal, g_free, NULL);
  self->window_settings = nuvashalauncher_settings_open_gsettings ();
  g_signal_connect_object (self, "close-request",
                           G_CALLBACK (on_window_close_request), self, 0);
  if (self->window_settings != NULL)
    {
      int width = g_settings_get_int (self->window_settings, "window-width");
      int height = g_settings_get_int (self->window_settings, "window-height");

      if (width > 0 && height > 0)
        gtk_window_set_default_size (GTK_WINDOW (self), width, height);
      if (g_settings_get_boolean (self->window_settings, "window-maximized"))
        gtk_window_maximize (GTK_WINDOW (self));
    }
}

static gboolean
match_instance_filter (gpointer item, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (self->ui.search_needle == NULL || self->ui.search_needle[0] == '\0')
    return TRUE;

  NuvashaLauncherInstance *instance = NUVASHALAUNCHER_INSTANCE (item);
  g_autofree char *name = NULL;
  g_autofree char *version = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_object_get (instance,
                "name", &name,
                "minecraft-version", &version,
                "loader", &loader,
                NULL);

  const char *loader_str = nuvashalauncher_loader_display_name (loader);
  g_autofree char *haystack = g_strdup_printf ("%s %s %s",
                                               name != NULL ? name : "",
                                               version != NULL ? version : "",
                                               loader_str != NULL ? loader_str : "");
  g_autofree char *folded = g_utf8_casefold (haystack, -1);

  return strstr (folded, self->ui.search_needle) != NULL;
}

NuvashaLauncherMainWindow *
nuvashalauncher_main_window_new_with_model (AdwApplication                 *application,
                                            NuvashaLauncherMainWindowModel *model)
{
  g_return_val_if_fail (ADW_IS_APPLICATION (application), NULL);
  g_return_val_if_fail (model != NULL, NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (model->manager), NULL);

  NuvashaLauncherMainWindow *self = g_object_new (NUVASHALAUNCHER_TYPE_MAIN_WINDOW,
                                      "application", application,
                                      NULL);
  GListStore *instances = nuvashalauncher_instance_manager_get_instances (model->manager);
  g_autoptr (GtkFilterListModel) filtered = NULL;
  g_autoptr (GtkListItemFactory) factory = NULL;

  self->model = nuvashalauncher_main_window_model_ref (model);
  if (!self->model->cache_pruned)
    {
      self->model->cache_pruned = TRUE;
      NuvashaLauncherTaskScope *prune =
        nuvashalauncher_cache_prune_if_due_async (
          nuvashalauncher_settings_get_cache_expiration (self->model->settings),
          NULL, NULL);
      if (prune != NULL)
        nuvashalauncher_task_scope_unref_when_done (prune);

      NuvashaLauncherTaskScope *staging_cleanup =
        nuvashalauncher_modpack_cleanup_abandoned_staging_async (3600, NULL, NULL);
      if (staging_cleanup != NULL)
        nuvashalauncher_task_scope_unref_when_done (staging_cleanup);
    }
  nuvashalauncher_main_window_build_ui (self);

  self->ui.filter = gtk_custom_filter_new (match_instance_filter, self, NULL);
  filtered = gtk_filter_list_model_new (
    G_LIST_MODEL (g_object_ref (instances)),
    GTK_FILTER (g_object_ref (self->ui.filter)));
  self->ui.selection = gtk_single_selection_new (G_LIST_MODEL (g_steal_pointer (&filtered)));
  gtk_single_selection_set_autoselect (self->ui.selection, TRUE);
  gtk_single_selection_set_can_unselect (self->ui.selection, FALSE);
  g_signal_connect_object (self->ui.selection, "notify::selected-item",
                           G_CALLBACK (on_instance_selection_changed), self, 0);

  factory = create_instance_row_factory (self);
  gtk_grid_view_set_model (self->ui.instances, GTK_SELECTION_MODEL (self->ui.selection));
  gtk_grid_view_set_factory (self->ui.instances, factory);
  g_signal_connect_object (self->ui.instances, "activate",
                           G_CALLBACK (on_instance_list_activate), self, 0);

  self->ui.filter_signals = g_ptr_array_new_with_free_func (g_object_unref);
  g_signal_connect_object (instances, "items-changed",
                           G_CALLBACK (on_instances_changed), self, 0);
  on_instances_changed (G_LIST_MODEL (instances), 0, 0,
                        g_list_model_get_n_items (G_LIST_MODEL (instances)), self);

  return self;
}

NuvashaLauncherMainWindow *
nuvashalauncher_main_window_new (AdwApplication *application, NuvashaLauncherInstanceManager *manager)
{
  g_return_val_if_fail (ADW_IS_APPLICATION (application), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), NULL);

  g_autoptr (NuvashaLauncherMainWindowModel) model = nuvashalauncher_main_window_model_new ();
  nuvashalauncher_main_window_model_set_manager (model, manager);

  NuvashaLauncherMainWindow *self =
    nuvashalauncher_main_window_new_with_model (application, model);
  if (self != NULL)
    nuvashalauncher_main_window_model_set_launcher_state_callback (
      model, on_standalone_launcher_state, self);

  return self;
}

void
nuvashalauncher_main_window_set_loading (NuvashaLauncherMainWindow *self,
                                         gboolean                   loading)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self));

  if (self->loading == loading)
    return;

  self->loading = loading;
  update_visible_page (self);
}

static void
nuvashalauncher_main_window_dispose (GObject *object)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (object);

  if (self->hidden_for_game)
    {
      self->hidden_for_game = FALSE;
      GtkApplication *app = gtk_window_get_application (GTK_WINDOW (self));
      if (app != NULL)
        g_application_release (G_APPLICATION (app));
    }

  self->downloads.popover = NULL;
  self->ui.inspector = NULL;
  g_clear_object (&self->ui.selection);
  g_clear_pointer (&self->ui.filter_signals, g_ptr_array_unref);
  g_clear_object (&self->ui.filter);
  g_clear_pointer (&self->ui.search_needle, g_free);
  g_clear_object (&self->window_settings);
  g_clear_pointer (&self->downloads.rows, g_hash_table_unref);
  if (self->instance_dialogs != NULL)
    g_hash_table_remove_all (self->instance_dialogs);
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_MAIN_WINDOW);
  g_clear_pointer (&self->instance_dialogs, g_hash_table_unref);
  nuvashalauncher_instance_icon_cache_clear ();

  /* Release the model after template teardown so child signal handlers that
   * fire during disposal do not dereference a NULL model. */
  if (self->model != NULL)
    {
      if (self->model->launcher_state_user_data == self)
        nuvashalauncher_main_window_model_set_launcher_state_callback (
          self->model, NULL, NULL);
      g_clear_pointer (&self->model, nuvashalauncher_main_window_model_unref);
    }

  G_OBJECT_CLASS (nuvashalauncher_main_window_parent_class)->dispose (object);
}

static void
nuvashalauncher_main_window_class_init (NuvashaLauncherMainWindowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_main_window_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/main-shell.ui");
  gtk_widget_class_bind_template_child_full (
    widget_class, "header", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.header));
  gtk_widget_class_bind_template_child_full (
    widget_class, "sidebar_toolbar", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.sidebar_toolbar));
  gtk_widget_class_bind_template_child_full (
    widget_class, "sidebar_separator", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.sidebar_separator));
  gtk_widget_class_bind_template_child_full (
    widget_class, "toast_overlay", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.toast_overlay));
  gtk_widget_class_bind_template_child_full (
    widget_class, "stack", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.stack));
  gtk_widget_class_bind_template_child_full (
    widget_class, "narrow_breakpoint", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.narrow_breakpoint));
  gtk_widget_class_bind_template_child_full (
    widget_class, "wide_breakpoint", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.wide_breakpoint));
  gtk_widget_class_bind_template_child_full (
    widget_class, "ultrawide_breakpoint", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.ultrawide_breakpoint));
  gtk_widget_class_bind_template_child_full (
    widget_class, "grid_stack", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.grid_stack));
  gtk_widget_class_bind_template_child_full (
    widget_class, "search_entry", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.search_entry));
  gtk_widget_class_bind_template_child_full (
    widget_class, "instances", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.instances));

  gtk_widget_class_add_binding_action (widget_class, GDK_KEY_f, GDK_CONTROL_MASK, "win.search", NULL);
}

gboolean
nuvashalauncher_main_window_has_active_launch (NuvashaLauncherMainWindow *self)
{
  return nuvashalauncher_main_window_model_has_active_launch (self->model);
}
