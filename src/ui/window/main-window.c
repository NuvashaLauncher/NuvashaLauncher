/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* The nuvashalauncher main window: header bar menus and the vertical list of
 * instances, shown exactly as NuvashaLauncherInstanceManager keeps them, with an
 * empty state behind it. The Play button of a row starts the game
 * through the launcher of that instance and follows it while it runs. */

#include "main-window.h"
#include "main-window-private.h"
#include "download/cache.h"
#include "dialogs/create-instance-dialog.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include "download/download.h"
#include "download/downloads.h"
#include "pages/instance/instance-page.h"
#include "util/i18n.h"
#include "launcher/launcher.h"
#include "util/settings.h"
#include "accounts/skin-service.h"
#include "util/task-private.h"
#include "users/users-popover.h"
#include "widgets/ui-feedback.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherMainWindow, nuvashalauncher_main_window, ADW_TYPE_APPLICATION_WINDOW)

gboolean
nuvashalauncher_main_window_launch_instance_with_options (NuvashaLauncherMainWindow *self,
                                                  const char *instance_id,
                                                  const char *account_id,
                                                  const char *world_name,
                                                  const char *server_address,
                                                  GError **error)
{
  NuvashaLauncherInstance *instance;
  NuvashaLauncher *launcher;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self), FALSE);
  g_return_val_if_fail (instance_id != NULL && *instance_id != '\0', FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  instance = nuvashalauncher_instance_manager_find (self->model->manager,
                                               instance_id, error);
  if (instance == NULL)
    return FALSE;

  launcher = window_launcher (self, nuvashalauncher_instance_get_id (instance));
  if (launcher == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "the instance launcher could not be created");
      return FALSE;
    }

  if (account_id != NULL &&
      !nuvashalauncher_launcher_set_account (launcher, account_id, error))
    return FALSE;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher)))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY,
                   "instance \"%s\" is already running", instance_id);
      return FALSE;
    }

  if (world_name != NULL || server_address != NULL)
    nuvashalauncher_launcher_set_quick_play (launcher, world_name, server_address);

  nuvashalauncher_launcher_start (launcher);
  return TRUE;
}

void
nuvashalauncher_main_window_import_file (NuvashaLauncherMainWindow *self, const char *path)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_MAIN_WINDOW (self));
  g_return_if_fail (path != NULL && *path != '\0');

  nuvashalauncher_download_modpack_dialog_import_file (self->model->manager, path);
}

/* Tracks launch count, play time, last session, and crashes on @instance. */
static void
track_play_time (NuvashaLauncherMainWindow *self, NuvashaLauncher *launcher,
                 NuvashaLauncherLaunchState state)
{
  NuvashaLauncherInstance *instance = nuvashalauncher_launcher_get_instance (launcher);

  if (state == NUVASHALAUNCHER_LAUNCH_RUNNING)
    {
      if (g_object_get_data (G_OBJECT (launcher), "nuvashalauncher-play-start") == NULL)
        {
          g_object_set_data_full (G_OBJECT (launcher), "nuvashalauncher-play-start",
                                  g_memdup2 (&(gint64) { g_get_monotonic_time () },
                                             sizeof (gint64)), g_free);
          if (instance != NULL)
            nuvashalauncher_instance_manager_record_launch (
              self->model->manager, instance, NULL);
        }
    }
  else if (!nuvashalauncher_launch_state_is_busy (state))
    {
      g_autofree gint64 *start = g_object_steal_data (
        G_OBJECT (launcher), "nuvashalauncher-play-start");
      gboolean crashed = (state == NUVASHALAUNCHER_LAUNCH_CRASHED);

      if (instance != NULL && (start != NULL || crashed))
        {
          guint64 elapsed = start != NULL
            ? (guint64) ((g_get_monotonic_time () - *start) / G_USEC_PER_SEC)
            : 0;
          nuvashalauncher_instance_manager_finish_session (
            self->model->manager, instance, elapsed, crashed, NULL);
        }
    }
}

/* Keep launch failures in the window banner until they are dismissed. */
static void
on_window_launcher_state (NuvashaLauncher *launcher G_GNUC_UNUSED,
                          NuvashaLauncherLaunchState state,
                          const char *detail, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  g_autofree char *message = NULL;
  const char *what = NULL;

  track_play_time (self, launcher, state);

  switch (state)
    {
    case NUVASHALAUNCHER_LAUNCH_CRASHED:
      what = _("Minecraft crashed");
      break;

    case NUVASHALAUNCHER_LAUNCH_FAILED:
      what = _("Minecraft could not start");
      break;

    case NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN:
      what = _("Sign in with a Microsoft account to play.");
      break;

    default:
      if (!nuvashalauncher_launch_state_is_busy (state))
        nuvashalauncher_main_window_maybe_quit_background (self);
      return;
    }

  if (state == NUVASHALAUNCHER_LAUNCH_CRASHED)
    {
      gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
      gtk_window_present (GTK_WINDOW (self));
      nuvashalauncher_main_window_show_crash_logs (self, launcher);
    }

  if (state == NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN)
    message = g_strdup (detail != NULL && *detail != '\0' ? detail : what);
  else if (detail != NULL && *detail != '\0')
    message = g_strdup_printf ("%s: %s", what, detail);
  else
    message = g_strdup (what);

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

  if (state != NUVASHALAUNCHER_LAUNCH_CRASHED)
    nuvashalauncher_main_window_maybe_quit_background (self);
}

static gboolean
window_has_background_work (NuvashaLauncherMainWindow *self)
{
  if (nuvashalauncher_downloads_count () > 0)
    return TRUE;

  if (nuvashalauncher_skin_service_background_work_active ())
    return TRUE;

  if (self->model != NULL && self->model->accounts != NULL &&
      nuvashalauncher_accounts_has_pending_writes (self->model->accounts))
    return TRUE;

  if (self->model != NULL && self->model->manager != NULL &&
      nuvashalauncher_instance_manager_has_pending_saves (self->model->manager))
    return TRUE;

  return nuvashalauncher_main_window_model_has_active_launch (self->model);
}

void
nuvashalauncher_main_window_maybe_quit_background (NuvashaLauncherMainWindow *self)
{
  if (!gtk_widget_get_visible (GTK_WIDGET (self)) &&
      !window_has_background_work (self))
    g_application_quit (G_APPLICATION (gtk_window_get_application (
      GTK_WINDOW (self))));
}

static void
on_background_idle_signal (gpointer emitter G_GNUC_UNUSED, gpointer user_data)
{
  nuvashalauncher_main_window_maybe_quit_background (NUVASHALAUNCHER_MAIN_WINDOW (user_data));
}

static void
on_skin_background_idle (gpointer user_data)
{
  nuvashalauncher_main_window_maybe_quit_background (NUVASHALAUNCHER_MAIN_WINDOW (user_data));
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
    nuvashalauncher_instance_manager_flush_async (self->model->manager, NULL, NULL, NULL);

  if (window_has_background_work (self))
    {
      gtk_widget_set_visible (GTK_WIDGET (window), FALSE);
      return TRUE;
    }

  return FALSE;
}

/* The launcher of one instance, made when it is first asked for. It is
 * the one launcher the row and the page of that instance share, which
 * is what keeps a game from being started twice. */
 NuvashaLauncher *
window_launcher (NuvashaLauncherMainWindow *self, const char *instance_id)
{
  gboolean created = FALSE;
  NuvashaLauncher *launcher =
    nuvashalauncher_main_window_model_get_or_create_launcher (
      self->model, instance_id, &created);

  if (launcher != NULL && created)
    /* g_signal_connect_object drops the connection when either side goes
       away, so the window outliving a launcher is not a dangling
       pointer. */
    g_signal_connect_object (launcher, "state",
                             G_CALLBACK (on_window_launcher_state), self, 0);

  return launcher;
}

static void
nuvashalauncher_main_window_init (NuvashaLauncherMainWindow *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  self->model = nuvashalauncher_main_window_model_new ();
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_cache_prune_async (
      nuvashalauncher_settings_get_cache_expiration (self->model->settings),
      NULL, NULL));
  self->window_settings = nuvashalauncher_settings_open_gsettings ();
  g_signal_connect_object (self, "close-request",
                           G_CALLBACK (on_window_close_request), self, 0);
  if (self->model->accounts != NULL)
    g_signal_connect_object (self->model->accounts, "writes-idle",
                             G_CALLBACK (on_background_idle_signal), self, 0);
  nuvashalauncher_skin_service_add_idle_watch (on_skin_background_idle, self);
  nuvashalauncher_main_window_build_ui (self);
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


NuvashaLauncherMainWindow *
nuvashalauncher_main_window_new (AdwApplication *application, NuvashaLauncherInstanceManager *manager)
{
  g_return_val_if_fail (ADW_IS_APPLICATION (application), NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (manager), NULL);

  NuvashaLauncherMainWindow *self = g_object_new (NUVASHALAUNCHER_TYPE_MAIN_WINDOW,
                                      "application", application,
                                      NULL);
  GListStore *instances = nuvashalauncher_instance_manager_get_instances (manager);
  g_autoptr (GtkNoSelection) selection = NULL;
  g_autoptr (GtkListItemFactory) factory = NULL;
  GtkListView *list = NULL;
  GtkScrolledWindow *scroll = NULL;

  nuvashalauncher_main_window_model_set_manager (self->model, manager);
  g_signal_connect_object (manager, "saves-idle",
                           G_CALLBACK (on_background_idle_signal), self, 0);

  /* The standard shortcuts, registered on the application because the
     window is not the one that owns them. */
  {
    const char *create[] = { "<primary>n", NULL };
    const char *settings[] = { "<primary>comma", NULL };
    const char *shortcuts[] = { "<primary>question", NULL };
    const char *quit[] = { "<primary>q", NULL };

    gtk_application_set_accels_for_action (GTK_APPLICATION (application), "win.create-instance",
                                           create);
    gtk_application_set_accels_for_action (GTK_APPLICATION (application), "win.settings",
                                           settings);
    gtk_application_set_accels_for_action (GTK_APPLICATION (application), "win.shortcuts",
                                           shortcuts);
    gtk_application_set_accels_for_action (GTK_APPLICATION (application), "app.quit", quit);
  }

  selection = gtk_no_selection_new (G_LIST_MODEL (g_object_ref (instances)));
  factory = create_instance_row_factory (self);
  list = GTK_LIST_VIEW (gtk_list_view_new (
    GTK_SELECTION_MODEL (g_steal_pointer (&selection)),
    g_steal_pointer (&factory)));
  gtk_list_view_set_single_click_activate (list, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (list), "nuvashalauncher-virtual-list");
  gtk_widget_add_css_class (GTK_WIDGET (list), "nuvashalauncher-reorder-list");
  g_signal_connect_object (list, "activate",
                           G_CALLBACK (on_instance_list_activate), self, 0);

  scroll = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_policy (scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (scroll, GTK_WIDGET (list));
  gtk_widget_set_hexpand (GTK_WIDGET (scroll), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (scroll), TRUE);
  adw_view_stack_add_named (self->ui.stack, GTK_WIDGET (scroll), "instances");
  self->ui.instances = list;

  /* The connection goes away with the window, which outlives every
   * callback it could receive. */
  g_signal_connect_object (instances, "items-changed",
                           G_CALLBACK (on_instances_changed), self,
                           G_CONNECT_SWAPPED);
  update_visible_page (self);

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

  nuvashalauncher_skin_service_remove_idle_watch (on_skin_background_idle, self);

  self->downloads.popover = NULL;
  self->ui.instances = NULL;
  g_clear_object (&self->window_settings);
  g_clear_pointer (&self->downloads.rows, g_hash_table_unref);
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_MAIN_WINDOW);

  /* Free the model after template teardown so child signal handlers that fire
   * during disposal do not dereference a NULL model. */
  nuvashalauncher_main_window_model_free (self->model);
  self->model = NULL;

  G_OBJECT_CLASS (nuvashalauncher_main_window_parent_class)->dispose (object);
}

static void
nuvashalauncher_main_window_class_init (NuvashaLauncherMainWindowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_main_window_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, "/io/github/nuvashalauncher/nuvashalauncher/ui/main-shell.ui");
  gtk_widget_class_bind_template_child_full (
    widget_class, "toolbar", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.toolbar));
  gtk_widget_class_bind_template_child_full (
    widget_class, "header", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.header));
  gtk_widget_class_bind_template_child_full (
    widget_class, "toast_overlay", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.toast_overlay));
  gtk_widget_class_bind_template_child_full (
    widget_class, "stack", FALSE, G_STRUCT_OFFSET (NuvashaLauncherMainWindow, ui.stack));
}


gboolean
nuvashalauncher_main_window_has_active_launch (NuvashaLauncherMainWindow *self)
{
  return nuvashalauncher_main_window_model_has_active_launch (self->model);
}
