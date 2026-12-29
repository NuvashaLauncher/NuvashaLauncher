/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "app/application.h"
#include "window/main-window.h"
#include "test-common.h"

static gboolean
check_activation (gpointer data)
{
  GtkApplication *app = GTK_APPLICATION (data);
  GList *windows = gtk_application_get_windows (app);
  if (!windows || !gtk_widget_get_mapped (windows->data))
    return G_SOURCE_CONTINUE;

  g_assert_cmpuint (g_list_length (windows), ==, 1);
  GtkWindow *first = windows->data;
  g_assert_true (NUVASHALAUNCHER_IS_MAIN_WINDOW (first));
  g_application_activate (G_APPLICATION (app));
  windows = gtk_application_get_windows (app);
  g_assert_cmpuint (g_list_length (windows), ==, 1);
  g_assert_true (windows->data == first);
  g_auto (GStrv) help = gtk_application_get_accels_for_action (app, "win.help");
  g_assert_true (g_strv_contains ((const char *const *) help, "F1"));
  g_assert_true (g_action_group_has_action (G_ACTION_GROUP (first), "help"));
  g_auto (GStrv) accels = gtk_application_get_accels_for_action (app, "app.quit");
  g_assert_nonnull (accels[0]);
  g_assert_true (g_action_group_has_action (G_ACTION_GROUP (app), "quit"));
  g_object_set_data (G_OBJECT (app), "checked", GINT_TO_POINTER (1));
  g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
  return G_SOURCE_REMOVE;
}

int
main (int argc, char **argv)
{
  test_install_broadway_log_filter ();
  if (!gtk_init_check ())
    return 77;
  g_autoptr (NuvashaLauncherApplication) app = nuvashalauncher_application_new ();
  GApplication *application = G_APPLICATION (app);
  /* Always run locally, even if a launcher is already running. */
  g_application_set_flags (application, g_application_get_flags (application) |
                           G_APPLICATION_NON_UNIQUE);
  if (argc > 1)
    return g_application_run (application, argc, argv);

  /* GApplication may be run only once. Exercise the forwarded option
   * checks in fresh processes with no session bus registration. */
  char *invalid[][5] = {
    { argv[0], "--launch=Test", "file.mrpack", NULL },
    { argv[0], "--offline", NULL },
    { argv[0], "--account=Example", NULL },
    { argv[0], "--launch=Test", "--username=bad name", NULL },
    { argv[0], "--launch=Test", "--account=Example", "--offline", NULL },
    { argv[0], "--launch=Test", "--server=localhost", "--world=Example", NULL },
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autofree char *diagnostic = NULL;
      gint status;
      g_assert_true (g_spawn_sync (NULL, invalid[i], NULL, G_SPAWN_DEFAULT, NULL, NULL,
                                   NULL, &diagnostic, &status, NULL));
      g_autoptr (GError) error = NULL;
      g_assert_false (g_spawn_check_wait_status (status, &error));
      g_assert_error (error, G_SPAWN_EXIT_ERROR, 2);
      g_assert_nonnull (strstr (diagnostic, "invalid combination of options"));
    }
  g_timeout_add (50, check_activation, app);
  g_assert_cmpint (g_application_run (application, argc, argv), ==, 0);
  g_assert_nonnull (g_object_get_data (G_OBJECT (app), "checked"));
  g_assert_null (gtk_application_get_windows (GTK_APPLICATION (app)));
  return 0;
}
