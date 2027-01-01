/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherApplication: AdwApplication subclass managing the session
 * model, primary-instance startup, D-Bus activation, command-line forwarding,
 * and background holds when games, downloads, or saves outlive the window. */

#include "config.h"
#include "launcher/launcher.h"
#include "application.h"
#include "modpack/modpack.h"

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "accounts/skin-service.h"
#include "app/errors.h"
#include "cli.h"
#include "instance/instance-manager.h"
#include "users/users-popover.h"
#include "util/i18n.h"
#include "util/settings.h"
#include "widgets/icons.h"
#include "widgets/ui-feedback.h"
#include "window/main-window.h"

typedef struct {
  GApplicationCommandLine *command_line;
  char *launch_id;
  char *account_id;
  gboolean offline;
  char *offline_username;
  char *server_address;
  char *world_name;
} PendingLaunch;

static void
pending_launch_free (gpointer data)
{
  PendingLaunch *req = data;
  if (req == NULL)
    return;
  g_clear_object (&req->command_line);
  g_free (req->launch_id);
  g_free (req->account_id);
  g_free (req->offline_username);
  g_free (req->server_address);
  g_free (req->world_name);
  g_free (req);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PendingLaunch, pending_launch_free)

struct _NuvashaLauncherApplication {
  AdwApplication parent_instance;

  NuvashaLauncherMainWindowModel *model;
  gboolean instances_loaded;
  gboolean instances_loading;
  gboolean holding;
  GPtrArray *pending_launches; /* PendingLaunch* */
  GPtrArray *pending_imports;  /* char* */
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherApplication,
                     nuvashalauncher_application,
                     ADW_TYPE_APPLICATION)

static void
on_quit (GSimpleAction *action G_GNUC_UNUSED,
         GVariant      *parameter G_GNUC_UNUSED,
         gpointer       user_data)
{
  GtkApplication *app = GTK_APPLICATION (user_data);
  GList *windows = gtk_application_get_windows (app);

  if (windows == NULL)
    {
      g_application_quit (G_APPLICATION (app));
      return;
    }

  /* Route Ctrl+Q through gtk_window_close() so close-request flushes pending
   * saves and keeps background launches/uploads alive. */
  g_autoptr (GPtrArray) to_close = g_ptr_array_new_with_free_func (g_object_unref);
  for (GList *l = windows; l != NULL; l = l->next)
    g_ptr_array_add (to_close, g_object_ref (l->data));
  for (guint i = 0; i < to_close->len; i++)
    gtk_window_close (GTK_WINDOW (g_ptr_array_index (to_close, i)));
}

static const GActionEntry app_entries[] = {
  { .name = "quit", .activate = on_quit },
};

static void
load_application_css (void)
{
  GdkDisplay *display = gdk_display_get_default ();
  if (display == NULL)
    return;

  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    provider, NUVASHALAUNCHER_RESOURCE_PATH "/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (
    display, GTK_STYLE_PROVIDER (provider),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static NuvashaLauncherMainWindow *
find_main_window (NuvashaLauncherApplication *self)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (self));

  if (window != NULL && NUVASHALAUNCHER_IS_MAIN_WINDOW (window))
    return NUVASHALAUNCHER_MAIN_WINDOW (window);

  for (GList *l = gtk_application_get_windows (GTK_APPLICATION (self));
       l != NULL; l = l->next)
    if (NUVASHALAUNCHER_IS_MAIN_WINDOW (l->data))
      return NUVASHALAUNCHER_MAIN_WINDOW (l->data);

  return NULL;
}

static void
app_sync_background_hold (NuvashaLauncherApplication *self)
{
  gboolean active;

  if (self->model == NULL)
    return;

  active = nuvashalauncher_main_window_model_has_background_work (self->model);
  if (active && !self->holding)
    {
      self->holding = TRUE;
      g_application_hold (G_APPLICATION (self));
    }
  else if (!active && self->holding)
    {
      self->holding = FALSE;
      g_application_release (G_APPLICATION (self));
    }
}

static void
on_background_activity_changed (gpointer emitter G_GNUC_UNUSED,
                                gpointer user_data)
{
  app_sync_background_hold (NUVASHALAUNCHER_APPLICATION (user_data));
}

static void
on_skin_background_idle (gpointer user_data)
{
  app_sync_background_hold (NUVASHALAUNCHER_APPLICATION (user_data));
}

static gboolean
on_window_close_request_after (GtkWindow *window G_GNUC_UNUSED,
                               gpointer   user_data)
{
  app_sync_background_hold (NUVASHALAUNCHER_APPLICATION (user_data));
  return FALSE;
}

static NuvashaLauncherMainWindow *create_main_window (NuvashaLauncherApplication *self);
static void try_flush_pending_work (NuvashaLauncherApplication *self);

static void
on_launcher_state (NuvashaLauncher            *launcher,
                   NuvashaLauncherLaunchState  state,
                   const char                 *detail,
                   gpointer                    user_data)
{
  NuvashaLauncherApplication *self = NUVASHALAUNCHER_APPLICATION (user_data);
  NuvashaLauncherMainWindow *window = find_main_window (self);

  if (window == NULL && state == NUVASHALAUNCHER_LAUNCH_CRASHED)
    window = create_main_window (self);

  if (window != NULL)
    {
      nuvashalauncher_main_window_handle_launcher_state (
        window, launcher, state, detail);
    }
  else if (!nuvashalauncher_launch_state_is_busy (state) &&
           self->model != NULL &&
           self->model->manager != NULL &&
           nuvashalauncher_instance_manager_has_pending_saves (
             self->model->manager))
    {
      nuvashalauncher_instance_manager_request_flush (self->model->manager);
    }

  app_sync_background_hold (self);
}

static void
on_accounts_loaded (NuvashaLauncherMainWindowModel *model G_GNUC_UNUSED,
                    gpointer                        user_data)
{
  try_flush_pending_work (NUVASHALAUNCHER_APPLICATION (user_data));
}

static void
ensure_session_model (NuvashaLauncherApplication *self)
{
  if (self->model != NULL)
    return;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  nuvashalauncher_instance_manager_set_deferred_save (manager, TRUE);

  self->model = nuvashalauncher_main_window_model_new ();
  nuvashalauncher_main_window_model_set_manager (self->model, manager);
  nuvashalauncher_main_window_model_set_launcher_state_callback (
    self->model, on_launcher_state, self);

  g_signal_connect_object (self->model, "accounts-loaded",
                           G_CALLBACK (on_accounts_loaded), self, 0);
  g_signal_connect_object (nuvashalauncher_context_get_downloads (self->model->context),
                           "changed", G_CALLBACK (on_background_activity_changed), self, 0);
  if (self->model->accounts != NULL)
    g_signal_connect_object (self->model->accounts, "writes-idle",
                             G_CALLBACK (on_background_activity_changed), self, 0);
  g_signal_connect_object (self->model->manager, "saves-idle",
                           G_CALLBACK (on_background_activity_changed), self, 0);
  nuvashalauncher_skin_service_add_idle_watch (on_skin_background_idle, self);
}

static void on_instances_loaded (GObject *source, GAsyncResult *result, gpointer user_data);

static void
on_recovery_chosen (AdwAlertDialog *dialog G_GNUC_UNUSED, const char *response,
                    NuvashaLauncherApplication *self)
{
  if (g_str_equal (response, "restore"))
    {
      nuvashalauncher_instance_manager_load_async (
        self->model->manager, NULL, on_instances_loaded, g_object_ref (self));
      return;
    }
  self->instances_loaded = TRUE;
  self->instances_loading = FALSE;
  NuvashaLauncherMainWindow *window = find_main_window (self);
  if (window)
    nuvashalauncher_main_window_set_loading (window, FALSE);
  try_flush_pending_work (self);
}

static void
on_instances_loaded (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  g_autoptr (NuvashaLauncherApplication) self = NUVASHALAUNCHER_APPLICATION (user_data);
  g_autoptr (GError) error = NULL;
  NuvashaLauncherMainWindow *window;

  if (!nuvashalauncher_instance_manager_load_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error))
    g_warning ("%s", nuvashalauncher_error_message (error));

  window = find_main_window (self);
  const char *offer = nuvashalauncher_instance_manager_recovery_offer (result);
  if (offer && window)
    {
      g_autofree char *body = g_strdup_printf (
        _("Nuvasha can restore previous settings for these damaged files. It will keep the originals.%s"), offer);
      AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
        _("Restore Settings?"), body, "restore", _("Restore"), ADW_RESPONSE_DEFAULT);
      g_signal_connect_object (dialog, "response", G_CALLBACK (on_recovery_chosen), self, 0);
      adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (window));
      return;
    }
  self->instances_loaded = TRUE;
  self->instances_loading = FALSE;
  if (window != NULL)
    nuvashalauncher_main_window_set_loading (window, FALSE);

  try_flush_pending_work (self);
}

static void
ensure_instances_loading (NuvashaLauncherApplication *self)
{
  ensure_session_model (self);
  if (self->instances_loaded || self->instances_loading)
    return;

  self->instances_loading = TRUE;
  nuvashalauncher_instance_manager_load_review_async (
    self->model->manager, on_instances_loaded, g_object_ref (self));
}

static NuvashaLauncherMainWindow *
create_main_window (NuvashaLauncherApplication *self)
{
  NuvashaLauncherMainWindow *window;

  ensure_session_model (self);
  window = nuvashalauncher_main_window_new_with_model (
    ADW_APPLICATION (self), self->model);
  g_signal_connect_after (window, "close-request",
                          G_CALLBACK (on_window_close_request_after), self);
  if (self->instances_loading)
    nuvashalauncher_main_window_set_loading (window, TRUE);
  gtk_window_present (GTK_WINDOW (window));

  return window;
}

static NuvashaLauncherMainWindow *
ensure_main_window (NuvashaLauncherApplication *self)
{
  NuvashaLauncherMainWindow *existing = find_main_window (self);

  if (existing != NULL)
    {
      gtk_window_present (GTK_WINDOW (existing));
      return existing;
    }

  ensure_instances_loading (self);
  return create_main_window (self);
}

static void
try_flush_pending_work (NuvashaLauncherApplication *self)
{
  if (!self->instances_loaded)
    return;

  if (self->pending_imports != NULL && self->pending_imports->len > 0)
    {
      g_autoptr (GPtrArray) imports = g_steal_pointer (&self->pending_imports);
      NuvashaLauncherMainWindow *window = ensure_main_window (self);
      for (guint i = 0; i < imports->len; i++)
        nuvashalauncher_main_window_import_file (window, g_ptr_array_index (imports, i));
    }

  if (self->pending_launches == NULL || self->pending_launches->len == 0)
    return;

  if (self->model->accounts != NULL && !self->model->accounts_loaded)
    return;

  g_autoptr (GPtrArray) launches = g_steal_pointer (&self->pending_launches);
  for (guint i = 0; i < launches->len; i++)
    {
      PendingLaunch *req = g_ptr_array_index (launches, i);
      g_autoptr (GError) error = NULL;

      if (!nuvashalauncher_main_window_model_launch_instance_full (
            self->model, req->launch_id, req->account_id, req->offline,
            req->offline_username, req->world_name, req->server_address, &error))
        {
          g_application_command_line_printerr (
            req->command_line, "%s\n", nuvashalauncher_error_message (error));
          g_application_command_line_set_exit_status (req->command_line, 1);
          ensure_main_window (self);
        }
      else
        {
          g_application_command_line_set_exit_status (req->command_line, 0);
        }

      app_sync_background_hold (self);
    }
}

static void
queue_import_file (NuvashaLauncherApplication *self, const char *path)
{
  if (self->instances_loaded)
    {
      NuvashaLauncherMainWindow *window = ensure_main_window (self);
      nuvashalauncher_main_window_import_file (window, path);
      return;
    }

  if (self->pending_imports == NULL)
    self->pending_imports = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (self->pending_imports, g_strdup (path));
  ensure_main_window (self);
}

static void
nuvashalauncher_application_startup (GApplication *app)
{
  NuvashaLauncherApplication *self = NUVASHALAUNCHER_APPLICATION (app);

  G_APPLICATION_CLASS (nuvashalauncher_application_parent_class)->startup (app);

  g_set_application_name ("Nuvasha Launcher");
  nuvashalauncher_ui_ensure_icons ();
  load_application_css ();

  g_action_map_add_action_entries (G_ACTION_MAP (self), app_entries,
                                   G_N_ELEMENTS (app_entries), self);

  const char *create[] = { "<primary>n", NULL };
  const char *settings[] = { "<primary>comma", NULL };
  const char *help[] = { "F1", NULL };
  const char *shortcuts[] = { "<primary>question", NULL };
  const char *quit[] = { "<primary>q", NULL };

  gtk_application_set_accels_for_action (GTK_APPLICATION (self), "win.create-instance", create);
  gtk_application_set_accels_for_action (GTK_APPLICATION (self), "win.settings", settings);
  gtk_application_set_accels_for_action (GTK_APPLICATION (self), "win.help", help);
  gtk_application_set_accels_for_action (GTK_APPLICATION (self), "win.shortcuts", shortcuts);
  gtk_application_set_accels_for_action (GTK_APPLICATION (self), "app.quit", quit);
}

static void
nuvashalauncher_application_activate (GApplication *app)
{
  ensure_main_window (NUVASHALAUNCHER_APPLICATION (app));
}

static void
nuvashalauncher_application_open (GApplication *app,
                                  GFile       **files,
                                  gint          n_files,
                                  const char   *hint G_GNUC_UNUSED)
{
  NuvashaLauncherApplication *self = NUVASHALAUNCHER_APPLICATION (app);
  gboolean imported = FALSE;

  for (gint i = 0; i < n_files; i++)
    {
      g_autofree char *path = g_file_get_path (files[i]);
      if (nuvashalauncher_modpack_has_archive_suffix (path))
        {
          queue_import_file (self, path);
          imported = TRUE;
        }
    }

  if (!imported)
    g_application_activate (app);
}

static gboolean
valid_launch_options (const PendingLaunch *req, gboolean importing)
{
  gboolean offline = req->offline || req->offline_username != NULL;
  if (req->launch_id == NULL)
    return !offline && !req->account_id && !req->server_address && !req->world_name;

  return !importing && !(offline && req->account_id) &&
         !(req->server_address && req->world_name) &&
         (!req->offline_username || nuvashalauncher_offline_username_is_valid (req->offline_username));
}

static int
nuvashalauncher_application_command_line (GApplication            *app,
                                          GApplicationCommandLine *command_line)
{
  NuvashaLauncherApplication *self = NUVASHALAUNCHER_APPLICATION (app);
  GVariantDict *options =
    g_application_command_line_get_options_dict (command_line);
  const char *import_path = NULL;
  g_autoptr (PendingLaunch) req = g_new0 (PendingLaunch, 1);
  g_auto (GStrv) arguments = NULL;
  int argument_count = 0;
  g_autoptr (GPtrArray) file_paths = g_ptr_array_new ();

  g_variant_dict_lookup (options, "import", "&s", &import_path);
  g_variant_dict_lookup (options, "launch", "s", &req->launch_id);
  g_variant_dict_lookup (options, "account", "s", &req->account_id);
  g_variant_dict_lookup (options, "offline", "b", &req->offline);
  if (g_variant_dict_lookup (options, "username", "s", &req->offline_username))
    g_strstrip (req->offline_username);
  g_variant_dict_lookup (options, "server", "s", &req->server_address);
  g_variant_dict_lookup (options, "world", "s", &req->world_name);

  arguments = g_application_command_line_get_arguments (command_line, &argument_count);
  if (import_path != NULL)
    g_ptr_array_add (file_paths, (gpointer) import_path);
  else
    for (int i = 1; i < argument_count; i++)
      if (arguments[i][0] != '-' && nuvashalauncher_modpack_has_archive_suffix (arguments[i]))
        g_ptr_array_add (file_paths, arguments[i]);

  if (!valid_launch_options (req, file_paths->len > 0))
    {
      g_application_command_line_printerr (
        command_line, "invalid combination of options; run with --help for usage.\n");
      return 2;
    }

  if (req->launch_id != NULL)
    {
      req->command_line = g_object_ref (command_line);
      if (self->pending_launches == NULL)
        self->pending_launches = g_ptr_array_new_with_free_func (pending_launch_free);
      g_ptr_array_add (self->pending_launches, g_steal_pointer (&req));

      ensure_instances_loading (self);
      try_flush_pending_work (self);
      return 0;
    }

  if (file_paths->len > 0)
    {
      for (guint i = 0; i < file_paths->len; i++)
        {
          const char *arg = g_ptr_array_index (file_paths, i);
          g_autoptr (GFile) arg_file =
            g_application_command_line_create_file_for_arg (command_line, arg);
          g_autofree char *resolved_path = g_file_get_path (arg_file);
          queue_import_file (self, resolved_path != NULL ? resolved_path : arg);
        }
      return 0;
    }

  g_application_activate (app);
  return 0;
}

static void
nuvashalauncher_application_window_removed (GtkApplication *app,
                                            GtkWindow      *window)
{
  GTK_APPLICATION_CLASS (nuvashalauncher_application_parent_class)->window_removed (app, window);

  if (gtk_application_get_windows (app) == NULL)
    {
      nuvashalauncher_icon_texture_cache_clear ();
      nuvashalauncher_users_avatar_cache_clear ();
#ifdef __GLIBC__
      malloc_trim (0);
#endif
    }
}

static void
nuvashalauncher_application_shutdown (GApplication *app)
{
  NuvashaLauncherApplication *self = NUVASHALAUNCHER_APPLICATION (app);

  g_clear_pointer (&self->pending_launches, g_ptr_array_unref);
  g_clear_pointer (&self->pending_imports, g_ptr_array_unref);

  if (self->model != NULL)
    {
      nuvashalauncher_skin_service_remove_idle_watch (on_skin_background_idle, self);
      nuvashalauncher_main_window_model_set_launcher_state_callback (
        self->model, NULL, NULL);
      g_clear_pointer (&self->model, nuvashalauncher_main_window_model_unref);
    }

  G_APPLICATION_CLASS (nuvashalauncher_application_parent_class)->shutdown (app);
}

static void
nuvashalauncher_application_class_init (NuvashaLauncherApplicationClass *klass)
{
  GApplicationClass *app_class = G_APPLICATION_CLASS (klass);
  GtkApplicationClass *gtk_app_class = GTK_APPLICATION_CLASS (klass);

  app_class->startup = nuvashalauncher_application_startup;
  app_class->activate = nuvashalauncher_application_activate;
  app_class->open = nuvashalauncher_application_open;
  app_class->command_line = nuvashalauncher_application_command_line;
  app_class->shutdown = nuvashalauncher_application_shutdown;
  gtk_app_class->window_removed = nuvashalauncher_application_window_removed;
}

static void
nuvashalauncher_application_init (NuvashaLauncherApplication *self)
{
  nuvashalauncher_cli_add_options (G_APPLICATION (self));
}

NuvashaLauncherApplication *
nuvashalauncher_application_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_APPLICATION,
                       "application-id", NUVASHALAUNCHER_APP_ID,
                       "flags", G_APPLICATION_HANDLES_COMMAND_LINE |
                                G_APPLICATION_HANDLES_OPEN,
                       NULL);
}

gboolean
nuvashalauncher_application_notify_if_inactive (GApplication *app,
                                                const char   *id,
                                                const char   *title,
                                                const char   *body)
{
  if (app == NULL || title == NULL || *title == '\0')
    return FALSE;

  if (GTK_IS_APPLICATION (app))
    {
      GtkWindow *active = gtk_application_get_active_window (GTK_APPLICATION (app));
      if (active != NULL && gtk_window_is_active (active))
        return FALSE;
    }

  if (!g_application_get_is_registered (app))
    return FALSE;

  g_autoptr (GNotification) notification = g_notification_new (title);
  if (body != NULL && *body != '\0')
    g_notification_set_body (notification, body);
  g_application_send_notification (app, id, notification);
  return TRUE;
}
