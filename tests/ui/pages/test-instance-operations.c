/* SPDX-License-Identifier: GPL-3.0-only */

#include "launcher/launcher-private.h"
#include "pages/instance/instance-page-private.h"
#include "modpack/modpack-curseforge.h"
#include "test-modpack-common.h"

static void
wait_for_count (NuvashaLauncherInstanceManager *manager, guint expected)
{
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (manager_count (manager) != expected && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpuint (manager_count (manager), ==, expected);
}

static AdwAlertDialog *
visible_alert (AdwWindow *window)
{
  AdwDialog *dialog = adw_window_get_visible_dialog (window);
  g_assert_true (ADW_IS_ALERT_DIALOG (dialog));
  return ADW_ALERT_DIALOG (dialog);
}

static GtkButton *
find_button (GtkWidget *widget, const char *label)
{
  if (GTK_IS_BUTTON (widget) &&
      (g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0 ||
       g_strcmp0 (gtk_widget_get_tooltip_text (widget), label) == 0))
    return GTK_BUTTON (widget);

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkButton *button = find_button (child, label);
      if (button != NULL)
        return button;
    }
  return NULL;
}

static void
click_response (AdwAlertDialog *dialog, const char *response)
{
  GtkButton *button = find_button (GTK_WIDGET (dialog),
                                 adw_alert_dialog_get_response_label (dialog, response));
  g_assert_nonnull (button);
  g_signal_emit_by_name (button, "clicked");
}

/* Replace only the native chooser. The dialog responses, export workers,
 * archive writers and completion callbacks all run normally. */
static GTask *chooser;
extern __typeof__ (gtk_file_dialog_save) __wrap_gtk_file_dialog_save;
extern __typeof__ (gtk_file_dialog_save_finish) __wrap_gtk_file_dialog_save_finish;

void
__wrap_gtk_file_dialog_save (GtkFileDialog *dialog, GtkWindow *parent G_GNUC_UNUSED,
                             GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  g_assert_null (chooser);
  chooser = g_task_new (dialog, cancellable, callback, data);
}

GFile *
__wrap_gtk_file_dialog_save_finish (GtkFileDialog *dialog, GAsyncResult *result, GError **error)
{
  g_assert_true (g_task_is_valid (result, dialog));
  return g_task_propagate_pointer (G_TASK (result), error);
}

static void
test_exports (AdwWindow *window, NuvashaLauncherInstancePage *page, const char *root)
{
  g_assert_true (nuvashalauncher_settings_set_export_metadata (page->settings, FALSE, NULL));
  const char *formats[] = { "zip", "mrpack", "mrpack", "zip" };
  for (guint i = 0; i < G_N_ELEMENTS (formats); i++)
    {
      on_export_clicked (NULL, page);
      AdwAlertDialog *format = visible_alert (window);
      g_assert_cmpstr (adw_alert_dialog_get_default_response (format), ==, "mrpack");
      click_response (format, formats[i]);
      if (g_str_equal (formats[i], "mrpack"))
        {
          gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
          while (g_get_monotonic_time () < deadline)
            {
              AdwDialog *current = adw_window_get_visible_dialog (window);
              if (ADW_IS_ALERT_DIALOG (current) &&
                  adw_alert_dialog_has_response (ADW_ALERT_DIALOG (current), "clean"))
                break;
              g_main_context_iteration (NULL, FALSE);
              g_usleep (1000);
            }
          AdwAlertDialog *policy = visible_alert (window);
          g_assert_cmpstr (adw_alert_dialog_get_default_response (policy), ==, "clean");
          click_response (policy, i == 1 ? "clean" : "include");
        }
      gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
      while (chooser == NULL && g_get_monotonic_time () < deadline)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_nonnull (chooser);
      GtkFileDialog *dialog = g_task_get_source_object (chooser);
      g_autofree char *suggestion = g_strconcat ("Original.", formats[i], NULL);
      g_assert_cmpstr (gtk_file_dialog_get_initial_name (dialog), ==, suggestion);
      g_assert_cmpuint (g_list_model_get_n_items (gtk_file_dialog_get_filters (dialog)), ==, 1);
      g_autofree char *filename = g_strdup_printf ("export-%u.%s", i, formats[i]);
      g_autofree char *path = g_build_filename (root, filename, NULL);
      on_export_clicked (NULL, page);
      g_assert_null (adw_window_get_visible_dialog (window));
      if (i == 0)
        g_task_return_new_error (chooser, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED, "dismissed");
      else
        g_task_return_pointer (chooser, g_file_new_for_path (path), g_object_unref);
      g_clear_object (&chooser);
      deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
      while ((page->export_chooser_pending || page->export_operation) &&
             g_get_monotonic_time () < deadline)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_false (page->export_chooser_pending);
      g_assert_null (page->export_operation);
      g_assert_null (page->export_download);
      if (i == 0)
        {
          g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
          continue;
        }
      if (i == 3)
        {
          g_assert_true (nuvashalauncher_modpack_is_curseforge_zip (path));
          continue;
        }
      g_assert_true (g_file_test (path, G_FILE_TEST_IS_REGULAR));
      struct archive *reader = archive_read_new ();
      struct archive_entry *entry;
      gboolean config = FALSE, logs = FALSE, index = FALSE;
      archive_read_support_format_zip (reader);
      g_assert_cmpint (archive_read_open_filename (reader, path, 10240), ==, ARCHIVE_OK);
      int status;
      while ((status = archive_read_next_header (reader, &entry)) == ARCHIVE_OK)
        {
          const char *name = archive_entry_pathname (entry);
          config |= g_str_equal (name, "overrides/config/marker.txt");
          logs |= g_str_equal (name, "overrides/logs/marker.txt");
          index |= g_str_equal (name, "modrinth.index.json");
        }
      g_assert_cmpint (status, ==, ARCHIVE_EOF);
      archive_read_free (reader);
      g_assert_true (config && index);
      g_assert_cmpint (logs, ==, i == 2);
    }
}

static char *
create_shortcut (AdwWindow *window, NuvashaLauncherInstancePage *page,
                 NuvashaLauncherInstance *instance)
{
  on_create_shortcut_clicked (NULL, page);
  AdwAlertDialog *dialog = visible_alert (window);
  GtkWidget *entry = adw_alert_dialog_get_extra_child (dialog);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (entry)), ==, "Original");
  gtk_editable_set_text (GTK_EDITABLE (entry), "My Game & Tools");
  click_response (dialog, "create");

  g_autofree char *applications = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_autofree char *path = NULL;
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (path == NULL && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_autoptr (GDir) dir = g_dir_open (applications, 0, NULL);
      const char *filename;
      while (dir != NULL && (filename = g_dir_read_name (dir)) != NULL)
        if (g_str_has_suffix (filename, ".desktop"))
          {
            path = g_build_filename (applications, filename, NULL);
            break;
          }
      if (path == NULL)
        g_usleep (1000);
    }

  g_assert_nonnull (path);
  g_autoptr (GKeyFile) desktop = g_key_file_new ();
  g_assert_true (g_key_file_load_from_file (desktop, path, G_KEY_FILE_NONE, NULL));
  g_autofree char *name = g_key_file_get_string (desktop, "Desktop Entry", "Name", NULL);
  g_autofree char *command = g_key_file_get_string (desktop, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (name, ==, "My Game & Tools");
  g_assert_nonnull (strstr (command, " --launch "));
  g_assert_nonnull (strstr (command, nuvashalauncher_instance_get_id (instance)));
  return g_steal_pointer (&path);
}

static void
test_duplicate_delete (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (root);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) original =
    nuvashalauncher_instance_manager_create (manager, "Original", NULL, "1.21.1",
                                            NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (original);
  g_autofree char *dir = NULL;
  g_object_get (original, "directory", &dir, NULL);

  g_autofree char *patches = g_build_filename (dir, "patches", NULL);
  g_autofree char *patch = g_build_filename (patches, "example.json", NULL);
  g_assert_cmpint (g_mkdir_with_parents (patches, 0700), ==, 0);
  g_assert_true (g_file_set_contents (patch, "{}", -1, NULL));

  const char *folders[] = { "saves", "screenshots", "mods", "resourcepacks",
                           "shaderpacks", "config", "logs" };
  for (guint i = 0; i < G_N_ELEMENTS (folders); i++)
    {
      g_autofree char *folder = g_build_filename (dir, folders[i], NULL);
      g_assert_cmpint (g_mkdir_with_parents (folder, 0700), ==, 0);
      g_autofree char *file = g_build_filename (folder, "marker.txt", NULL);
      g_assert_true (g_file_set_contents (file, folders[i], -1, NULL));
    }

  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (original, settings, NULL);
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  NuvashaLauncherInstancePage *page =
    nuvashalauncher_instance_page_new (manager, original, settings, launcher);
  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));

  GtkButton *remove = find_button (GTK_WIDGET (page), "Remove Patch");
  g_assert_nonnull (remove);
  g_signal_emit_by_name (remove, "clicked");
  click_response (visible_alert (window), "cancel");
  g_assert_true (g_file_test (patch, G_FILE_TEST_EXISTS));
  g_signal_emit_by_name (remove, "clicked");
  click_response (visible_alert (window), "delete");
  g_assert_false (g_file_test (patch, G_FILE_TEST_EXISTS));

  test_exports (window, page, root);
  on_duplicate_clicked (NULL, page);
  AdwAlertDialog *dialog = visible_alert (window);
  GtkWidget *entry = gtk_widget_get_first_child (adw_alert_dialog_get_extra_child (dialog));
  g_assert_true (GTK_IS_ENTRY (entry));
  gtk_editable_set_text (GTK_EDITABLE (entry), "  Imported copy  ");
  guint index = 0;
  for (GtkWidget *child = gtk_widget_get_next_sibling (entry); child != NULL;
       child = gtk_widget_get_next_sibling (child), index++)
    {
      g_assert_true (GTK_IS_CHECK_BUTTON (child));
      g_assert_cmpint (gtk_check_button_get_active (GTK_CHECK_BUTTON (child)), ==, index < 6);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (child), index != 1);
    }
  g_assert_cmpuint (index, ==, 8);
  click_response (dialog, "duplicate");
  wait_for_count (manager, 2);

  GListModel *instances = G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager));
  g_autoptr (NuvashaLauncherInstance) copy = g_list_model_get_item (instances, 0);
  if (copy == original)
    {
      g_clear_object (&copy);
      copy = g_list_model_get_item (instances, 1);
    }
  g_autofree char *copy_dir = NULL;
  g_autofree char *copy_name = NULL;
  g_object_get (copy, "directory", &copy_dir, "name", &copy_name, NULL);
  g_assert_cmpstr (copy_name, ==, "Imported copy");
  for (guint i = 0; i < G_N_ELEMENTS (folders); i++)
    {
      g_autofree char *file = g_build_filename (copy_dir, folders[i], "marker.txt", NULL);
      if (i == 1)
        g_assert_false (g_file_test (file, G_FILE_TEST_EXISTS));
      else
        {
          g_autofree char *contents = NULL;
          g_assert_true (g_file_get_contents (file, &contents, NULL, NULL));
          g_assert_cmpstr (contents, ==, folders[i]);
        }
    }

  g_autofree char *shortcut = NULL;
  if (!g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS))
    shortcut = create_shortcut (window, page, original);

  set_state (launcher, NUVASHALAUNCHER_LAUNCH_RUNNING, NULL);
  on_delete_clicked (NULL, page);
  g_assert_null (adw_window_get_visible_dialog (window));

  set_state (launcher, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
  on_delete_clicked (NULL, page);
  set_state (launcher, NUVASHALAUNCHER_LAUNCH_STOPPING, NULL);
  click_response (visible_alert (window), "delete");
  while (g_main_context_iteration (NULL, FALSE))
    ;
  g_assert_cmpuint (manager_count (manager), ==, 2);
  g_assert_true (g_file_test (dir, G_FILE_TEST_IS_DIR));

  set_state (launcher, NUVASHALAUNCHER_LAUNCH_STOPPED, NULL);
  on_delete_clicked (NULL, page);
  g_assert_cmpstr (adw_alert_dialog_get_default_response (visible_alert (window)), ==, "cancel");
  adw_dialog_force_close (ADW_DIALOG (visible_alert (window)));
  while (g_main_context_iteration (NULL, FALSE))
    ;
  g_assert_cmpuint (manager_count (manager), ==, 2);
  g_assert_true (g_file_test (dir, G_FILE_TEST_IS_DIR));

  on_delete_clicked (NULL, page);
  click_response (visible_alert (window), "delete");
  wait_for_count (manager, 1);
  g_assert_false (g_file_test (dir, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (copy_dir, G_FILE_TEST_IS_DIR));
  if (shortcut != NULL)
    g_assert_false (g_file_test (shortcut, G_FILE_TEST_EXISTS));
  gtk_window_destroy (GTK_WINDOW (window));
  remove_recursive (root);
}

static GtkWidget *
find_preferences_row_by_title (GtkWidget *root, const char *title)
{
  if (ADW_IS_PREFERENCES_ROW (root) &&
      g_strcmp0 (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (root)), title) == 0)
    return root;

  for (GtkWidget *child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_preferences_row_by_title (child, title);
      if (found != NULL)
        return found;
    }

  return NULL;
}

static void
test_independent_overrides (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (root);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (
      manager, "Overrides", NULL, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncher) launcher =
    nuvashalauncher_launcher_new (instance, settings, NULL);
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  NuvashaLauncherInstancePage *page =
    nuvashalauncher_instance_page_new (manager, instance, settings, launcher);
  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));

  GtkWidget *fullscreen_row = find_preferences_row_by_title (GTK_WIDGET (page), "Start in fullscreen");
  GtkWidget *width_row = find_preferences_row_by_title (GTK_WIDGET (page), "Window width");
  GtkWidget *gpu_row = find_preferences_row_by_title (GTK_WIDGET (page), "Use dedicated GPU");
  g_assert_true (ADW_IS_SWITCH_ROW (fullscreen_row));
  g_assert_true (ADW_IS_SPIN_ROW (width_row));
  g_assert_true (ADW_IS_SWITCH_ROW (gpu_row));

  gboolean next_fullscreen = !adw_switch_row_get_active (ADW_SWITCH_ROW (fullscreen_row));
  adw_switch_row_set_active (ADW_SWITCH_ROW (fullscreen_row), next_fullscreen);

  guint width = 999, height = 999;
  gint fullscreen = -1;
  g_object_get (instance,
                "game-width", &width,
                "game-height", &height,
                "game-fullscreen", &fullscreen,
                NULL);
  g_assert_cmpint (fullscreen, ==, next_fullscreen ? 1 : 0);
  g_assert_cmpuint (width, ==, 0);
  g_assert_cmpuint (height, ==, 0);

  adw_spin_row_set_value (ADW_SPIN_ROW (width_row), 1024);
  g_object_get (instance,
                "game-width", &width,
                "game-height", &height,
                NULL);
  g_assert_cmpuint (width, ==, 1024);
  g_assert_cmpuint (height, ==, 0);

  gboolean next_gpu = !adw_switch_row_get_active (ADW_SWITCH_ROW (gpu_row));
  adw_switch_row_set_active (ADW_SWITCH_ROW (gpu_row), next_gpu);

  gint gpu = -1, gamemode = 99, mangohud = 99;
  g_object_get (instance,
                "use-dedicated-gpu", &gpu,
                "use-gamemode", &gamemode,
                "use-mangohud", &mangohud,
                NULL);
  g_assert_cmpint (gpu, ==, next_gpu ? 1 : 0);
  g_assert_cmpint (gamemode, ==, -1);
  g_assert_cmpint (mangohud, ==, -1);

  gtk_window_destroy (GTK_WINDOW (window));
  remove_recursive (root);
}

int
main (int argc, char **argv)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_setenv ("XDG_DATA_HOME", data_dir, TRUE);
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ())
    {
      remove_recursive (data_dir);
      return 77;
    }
  adw_init ();
  g_test_add_func ("/instance-page/duplicate-delete", test_duplicate_delete);
  g_test_add_func ("/instance-page/independent-overrides", test_independent_overrides);
  int status = g_test_run ();
  remove_recursive (data_dir);
  return status;
}
