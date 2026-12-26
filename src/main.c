/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* nuvashalauncher, nuvashalauncher. GTK chooses the available display
 * backend at startup. */

#include "config.h"

#include <adwaita.h>
#include <gtk/gtk.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "accounts/skin-service.h"
#include "cli.h"
#include "instance/instance-manager.h"
#include "users/users-popover.h"
#include "util/i18n.h"
#include "window/main-window.h"
#include "util/settings.h"
#include "app/errors.h"
#include "widgets/icons.h"
#include "widgets/ui-feedback.h"

typedef struct
{
  GApplication                   *app;
  NuvashaLauncherMainWindowModel *model;
  gboolean                        instances_loaded;
  gboolean                        instances_loading;
  gboolean                        holding;
} AppState;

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
use_development_schema (void)
{
  /* Plain g_settings_new() calls use the process-wide default schema source.
   * Make relocated installs see their bundled schema without overriding an
   * explicitly configured GSETTINGS_SCHEMA_DIR (e.g. from meson devenv). */
  if (g_getenv ("GSETTINGS_SCHEMA_DIR") != NULL)
    return;

  const char *candidates[] = {
    NUVASHALAUNCHER_DATA_DIR "/../glib-2.0/schemas",
  };

  for (gsize i = 0; i < G_N_ELEMENTS (candidates); i++)
    {
      if (candidates[i] != NULL && g_file_test (candidates[i], G_FILE_TEST_IS_DIR))
        {
          g_autofree char *compiled = g_build_filename (candidates[i], "gschemas.compiled", NULL);
          if (g_file_test (compiled, G_FILE_TEST_EXISTS))
            {
              g_setenv ("GSETTINGS_SCHEMA_DIR", candidates[i], FALSE);
              return;
            }
        }
    }
}

static void
load_application_css (void)
{
  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    provider, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (
    gdk_display_get_default (), GTK_STYLE_PROVIDER (provider),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static NuvashaLauncherMainWindow *
find_main_window (GApplication *app)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  if (window != NULL && NUVASHALAUNCHER_IS_MAIN_WINDOW (window))
    return NUVASHALAUNCHER_MAIN_WINDOW (window);

  for (GList *l = gtk_application_get_windows (GTK_APPLICATION (app));
       l != NULL; l = l->next)
    if (NUVASHALAUNCHER_IS_MAIN_WINDOW (l->data))
      return NUVASHALAUNCHER_MAIN_WINDOW (l->data);

  return NULL;
}

static void
app_sync_background_hold (AppState *state)
{
  gboolean active;

  if (state == NULL || state->model == NULL)
    return;

  active = nuvashalauncher_main_window_model_has_background_work (state->model);
  if (active && !state->holding)
    {
      state->holding = TRUE;
      g_application_hold (state->app);
    }
  else if (!active && state->holding)
    {
      state->holding = FALSE;
      g_application_release (state->app);
    }
}

static void
on_background_activity_changed (gpointer emitter G_GNUC_UNUSED,
                                gpointer user_data)
{
  app_sync_background_hold ((AppState *) user_data);
}

static void
on_skin_background_idle (gpointer user_data)
{
  app_sync_background_hold ((AppState *) user_data);
}

static gboolean
on_window_close_request_after (GtkWindow *window G_GNUC_UNUSED,
                               gpointer   user_data)
{
  /* Acquire a background hold before GTK destroys the window if a game,
   * download, skin upload, or pending save is still in flight. */
  app_sync_background_hold ((AppState *) user_data);
  return FALSE;
}

static NuvashaLauncherMainWindow *create_main_window (AppState *state,
                                                      gboolean  load_sync,
                                                      gboolean  present);

static void
on_launcher_state (NuvashaLauncher            *launcher,
                   NuvashaLauncherLaunchState  state,
                   const char                 *detail,
                   gpointer                    user_data)
{
  AppState *app_state = user_data;
  NuvashaLauncherMainWindow *window = find_main_window (app_state->app);

  if (state == NUVASHALAUNCHER_LAUNCH_CRASHED)
    {
      if (window == NULL)
        window = create_main_window (app_state, FALSE, TRUE);
      nuvashalauncher_main_window_handle_launcher_state (
        window, launcher, state, detail);
    }
  else if (window != NULL)
    {
      nuvashalauncher_main_window_handle_launcher_state (
        window, launcher, state, detail);
    }
  else if (!nuvashalauncher_launch_state_is_busy (state) &&
           app_state->model != NULL &&
           app_state->model->manager != NULL &&
           nuvashalauncher_instance_manager_has_pending_saves (
             app_state->model->manager))
    {
      nuvashalauncher_instance_manager_flush_async (
        app_state->model->manager, NULL, NULL, NULL);
    }

  app_sync_background_hold (app_state);
}

static void
ensure_session_model (AppState *state)
{
  if (state->model != NULL)
    return;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  nuvashalauncher_instance_manager_set_deferred_save (manager, TRUE);

  state->model = nuvashalauncher_main_window_model_new ();
  nuvashalauncher_main_window_model_set_manager (state->model, manager);
  nuvashalauncher_main_window_model_set_launcher_state_callback (
    state->model, on_launcher_state, state);

  g_signal_connect (nuvashalauncher_context_get_downloads (state->model->context),
                    "changed", G_CALLBACK (on_background_activity_changed), state);
  if (state->model->accounts != NULL)
    g_signal_connect (state->model->accounts, "writes-idle",
                      G_CALLBACK (on_background_activity_changed), state);
  g_signal_connect (state->model->manager, "saves-idle",
                    G_CALLBACK (on_background_activity_changed), state);
  nuvashalauncher_skin_service_add_idle_watch (on_skin_background_idle, state);
}

static void
ensure_instances_loaded_sync (AppState *state)
{
  g_autoptr (GError) error = NULL;

  ensure_session_model (state);
  while (state->instances_loading)
    g_main_context_iteration (NULL, TRUE);
  if (state->instances_loaded)
    return;

  if (!nuvashalauncher_instance_manager_load (state->model->manager, &error))
    g_warning ("%s", nuvashalauncher_error_message (error));

  state->instances_loaded = TRUE;
  state->instances_loading = FALSE;
}

static NuvashaLauncherMainWindow *
create_main_window (AppState *state, gboolean load_sync, gboolean present)
{
  NuvashaLauncherMainWindow *window;

  ensure_session_model (state);
  if (load_sync)
    ensure_instances_loaded_sync (state);

  window = nuvashalauncher_main_window_new_with_model (
    ADW_APPLICATION (state->app), state->model);
  g_signal_connect_after (window, "close-request",
                          G_CALLBACK (on_window_close_request_after), state);
  if (state->instances_loading)
    nuvashalauncher_main_window_set_loading (window, TRUE);
  if (present)
    gtk_window_present (GTK_WINDOW (window));

  return window;
}

static void
on_instances_loaded (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  AppState *state = user_data;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherMainWindow *window;

  if (!nuvashalauncher_instance_manager_load_finish (
        NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &error))
    g_warning ("%s", nuvashalauncher_error_message (error));

  state->instances_loaded = TRUE;
  state->instances_loading = FALSE;

  window = find_main_window (state->app);
  if (window != NULL)
    nuvashalauncher_main_window_set_loading (window, FALSE);
}

static void
on_activate (GApplication *app, gpointer user_data)
{
  AppState *state = user_data;
  NuvashaLauncherMainWindow *existing = find_main_window (app);

  /* Reuse the existing application window on subsequent activations. */
  if (existing != NULL)
    {
      gtk_window_present (GTK_WINDOW (existing));
      return;
    }

  ensure_session_model (state);
  if (state->instances_loaded || state->instances_loading)
    {
      create_main_window (state, FALSE, TRUE);
      return;
    }

  state->instances_loading = TRUE;
  create_main_window (state, FALSE, TRUE);
  nuvashalauncher_instance_manager_load_async (
    state->model->manager, NULL, on_instances_loaded, state);
}

static NuvashaLauncherMainWindow *
ensure_main_window (AppState *state, gboolean present)
{
  NuvashaLauncherMainWindow *existing = find_main_window (state->app);

  if (existing != NULL)
    {
      if (present)
        gtk_window_present (GTK_WINDOW (existing));
      return existing;
    }

  return create_main_window (state, TRUE, present);
}

static gboolean
has_mrpack_suffix (const char *path)
{
  gsize len;

  if (path == NULL)
    return FALSE;
  len = strlen (path);
  return (len >= 7 && g_ascii_strcasecmp (path + len - 7, ".mrpack") == 0) ||
         (len >= 4 && g_ascii_strcasecmp (path + len - 4, ".zip") == 0);
}

static void
on_open (GApplication *app,
         GFile       **files,
         gint          n_files,
         const char   *hint G_GNUC_UNUSED,
         gpointer      user_data)
{
  AppState *state = user_data;

  for (gint i = 0; i < n_files; i++)
    {
      g_autofree char *path = g_file_get_path (files[i]);
      if (has_mrpack_suffix (path))
        {
          NuvashaLauncherMainWindow *window = ensure_main_window (state, TRUE);
          nuvashalauncher_main_window_import_file (window, path);
          return;
        }
    }

  g_application_activate (app);
}

static gboolean
main_username_is_valid (const char *name)
{
  if (name == NULL || name[0] == '\0')
    return FALSE;
  g_autofree char *copy = g_strdup (name);
  g_strstrip (copy);
  gsize len = strlen (copy);
  if (len == 0 || len > 16)
    return FALSE;
  for (gsize i = 0; i < len; i++)
    {
      if (!g_ascii_isalnum (copy[i]) && copy[i] != '_')
        return FALSE;
    }
  return TRUE;
}

static int
on_command_line (GApplication *app, GApplicationCommandLine *command_line,
                 gpointer user_data)
{
  AppState *state = user_data;
  GVariantDict *options =
    g_application_command_line_get_options_dict (command_line);
  const char *import_path = NULL;
  const char *file_path = NULL;
  const char *launch_id = NULL;
  const char *account_id = NULL;
  const char *offline_username = NULL;
  gboolean offline = FALSE;
  const char *server_address = NULL;
  const char *world_name = NULL;
  g_auto (GStrv) arguments = NULL;
  int argument_count = 0;
  g_autoptr (GError) error = NULL;

  g_variant_dict_lookup (options, "import", "&s", &import_path);
  g_variant_dict_lookup (options, "launch", "&s", &launch_id);
  g_variant_dict_lookup (options, "account", "&s", &account_id);
  g_variant_dict_lookup (options, "offline", "b", &offline);
  g_variant_dict_lookup (options, "username", "&s", &offline_username);
  g_variant_dict_lookup (options, "server", "&s", &server_address);
  g_variant_dict_lookup (options, "world", "&s", &world_name);

  arguments = g_application_command_line_get_arguments (command_line,
                                                        &argument_count);
  for (int i = 1; i < argument_count; i++)
    if (arguments[i][0] != '-' && has_mrpack_suffix (arguments[i]))
      {
        file_path = arguments[i];
        break;
      }

  {
    guint actions = (launch_id != NULL) + (import_path != NULL || file_path != NULL);

    if (actions > 1 ||
        (account_id != NULL && launch_id == NULL) ||
        ((offline || offline_username != NULL) && launch_id == NULL) ||
        (account_id != NULL && (offline || offline_username != NULL)) ||
        (offline_username != NULL && !main_username_is_valid (offline_username)) ||
        ((server_address != NULL || world_name != NULL) && launch_id == NULL) ||
        (server_address != NULL && world_name != NULL))
      {
        g_application_command_line_printerr (
          command_line,
          "invalid combination of options; run with --help for usage.\n");
        return 2;
      }
  }

  if (launch_id != NULL)
    {
      /* Launch through the session model without constructing a window unless
       * the launch fails immediately or later crashes. */
      ensure_instances_loaded_sync (state);
      while (state->model->accounts != NULL && !state->model->accounts_loaded)
        g_main_context_iteration (NULL, TRUE);

      if (!nuvashalauncher_main_window_model_launch_instance_full (
            state->model, launch_id, account_id, offline, offline_username,
            world_name, server_address, &error))
        {
          g_application_command_line_printerr (command_line, "%s\n",
                                               nuvashalauncher_error_message (error));
          ensure_main_window (state, TRUE);
          return 1;
        }

      app_sync_background_hold (state);
      return 0;
    }

  if (import_path != NULL)
    {
      g_autoptr (GFile) import_file =
        g_application_command_line_create_file_for_arg (command_line, import_path);
      g_autofree char *resolved_path = g_file_get_path (import_file);
      NuvashaLauncherMainWindow *window = ensure_main_window (state, TRUE);
      nuvashalauncher_main_window_import_file (
        window, resolved_path != NULL ? resolved_path : import_path);
      return 0;
    }

  if (file_path != NULL)
    {
      g_autoptr (GFile) arg_file =
        g_application_command_line_create_file_for_arg (command_line, file_path);
      g_autofree char *resolved_path = g_file_get_path (arg_file);
      NuvashaLauncherMainWindow *window = ensure_main_window (state, TRUE);
      nuvashalauncher_main_window_import_file (
        window, resolved_path != NULL ? resolved_path : file_path);
      return 0;
    }

  g_application_activate (app);
  return 0;
}

static void
on_window_removed (GtkApplication *app,
                   GtkWindow      *window G_GNUC_UNUSED,
                   gpointer        user_data G_GNUC_UNUSED)
{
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
on_shutdown (GApplication *app G_GNUC_UNUSED, gpointer user_data)
{
  AppState *state = user_data;

  if (state->model == NULL)
    return;

  nuvashalauncher_skin_service_remove_idle_watch (on_skin_background_idle, state);
  g_signal_handlers_disconnect_by_data (
    nuvashalauncher_context_get_downloads (state->model->context), state);
  if (state->model->accounts != NULL)
    g_signal_handlers_disconnect_by_data (state->model->accounts, state);
  if (state->model->manager != NULL)
    g_signal_handlers_disconnect_by_data (state->model->manager, state);
  nuvashalauncher_main_window_model_set_launcher_state_callback (
    state->model, NULL, NULL);
  g_clear_pointer (&state->model, nuvashalauncher_main_window_model_unref);
}

int
main (int argc, char **argv)
{
  g_autoptr (AdwApplication) app = NULL;
  AppState state = { 0 };

  g_autofree char *program_name = g_path_get_basename (argv[0]);
  g_set_prgname (program_name);
  use_development_schema ();
  {
    g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
    nuvashalauncher_i18n_init (nuvashalauncher_settings_get_language (settings));
  }

  int cli_exit = 0;
  if (nuvashalauncher_cli_try_run (&argc, &argv, &cli_exit))
    return cli_exit;

  if (!gtk_init_check ())
    {
       g_printerr ("Nuvasha Launcher could not open a display.\n");
      return 1;
    }

  g_set_application_name ("Nuvasha Launcher");
  nuvashalauncher_ui_ensure_icons ();
  load_application_css ();

  app = adw_application_new ("io.github.nuvashalauncher.nuvashalauncher",
                             G_APPLICATION_HANDLES_COMMAND_LINE |
                             G_APPLICATION_HANDLES_OPEN);
  state.app = G_APPLICATION (app);
  g_action_map_add_action_entries (G_ACTION_MAP (app), app_entries,
                                   G_N_ELEMENTS (app_entries), app);
  nuvashalauncher_cli_add_options (G_APPLICATION (app));
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), &state);
  g_signal_connect (app, "open", G_CALLBACK (on_open), &state);
  g_signal_connect (app, "command-line", G_CALLBACK (on_command_line), &state);
  g_signal_connect (app, "window-removed", G_CALLBACK (on_window_removed), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), &state);

  int status = g_application_run (G_APPLICATION (app), argc, argv);
  return status;
}
