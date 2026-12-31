/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "pages/content/content-page-private.h"
#include "instance/instance-manager.h"
#include "util/fs.h"
#include "content/content-index.h"

#include <gtk/gtk.h>
#include <glib/gstdio.h>

static void
test_dependent_closure (NuvashaLauncherContentPage *page, NuvashaLauncherContentFile *base)
{
  /* The leaf appears before its provider. Include a cycle, a pinned
   * dependency and a lookalike ID that must not match by prefix. */
  const char *ids[] = { "leaf", "middle", "direct", "local", "other" };
  const char *needs[] = { "middle", "alias\tv2", "remote", "base", "base-extra" };
  base->project_id = g_strdup ("remote");
  base->local_id = g_strdup ("base");
  base->provided_ids = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (base->provided_ids, g_strdup ("alias"));
  base->required_dependencies = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (base->required_dependencies, g_strdup ("leaf"));
  for (guint i = 0; i < G_N_ELEMENTS (ids); i++)
    {
      NuvashaLauncherContentFile *file = g_new0 (NuvashaLauncherContentFile, 1);
      file->local_id = g_strdup (ids[i]);
      file->required_dependencies = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (file->required_dependencies, g_strdup (needs[i]));
      g_ptr_array_add (page->installed.files, file);
    }
  g_autoptr (GPtrArray) dependents =
    nuvashalauncher_content_page_find_dependents (page, base);
  g_assert_cmpuint (dependents->len, ==, 4);
  for (guint i = 1; i <= 4; i++)
    g_assert_true (g_ptr_array_find (dependents, g_ptr_array_index (page->installed.files, i), NULL));
  g_ptr_array_set_size (page->installed.files, 1);
}

static AdwActionRow *
find_detail (GtkWidget *widget, const char *title)
{
  if (ADW_IS_ACTION_ROW (widget) &&
      g_strcmp0 (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (widget)), title) == 0)
    return ADW_ACTION_ROW (widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      AdwActionRow *row = find_detail (child, title);
      if (row != NULL)
        return row;
    }
  return NULL;
}

static void
test_installed_details (NuvashaLauncherContentPage *page, NuvashaLauncherContentFile *file,
                        const char *enabled_path, const char *disabled_path)
{
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));
  file->description = g_strdup ("A & B. More <details>. Last sentence.");
  file->homepage = g_strdup ("file:///invalid");
  file->version_name = g_strdup ("Release 1.2");
  file->size = 9;
  for (guint i = 0; i < 2; i++)
    {
      g_set_str (&file->project_id, i ? "12345" : "remote");
      g_signal_emit_by_name (page->installed.list_view, "activate", 0u);
      GtkWidget *dialog = GTK_WIDGET (adw_window_get_visible_dialog (window));
      g_assert_true (ADW_IS_PREFERENCES_DIALOG (dialog));
      g_assert_cmpstr (adw_dialog_get_title (ADW_DIALOG (dialog)), ==, file->project_name);
      g_assert_cmpstr (adw_action_row_get_subtitle (find_detail (dialog, "Provider")),
                       ==, i ? "CurseForge" : "Modrinth");
      g_assert_cmpstr (adw_action_row_get_subtitle (find_detail (dialog, "Project page")), ==,
                       i ? "https://www.curseforge.com/projects/12345" :
                           "https://modrinth.com/project/remote");
      g_assert_cmpstr (adw_action_row_get_subtitle (find_detail (dialog, "Version")),
                       ==, file->version_name);
      g_assert_cmpstr (adw_action_row_get_subtitle (find_detail (dialog, "Description")),
                       ==, file->description);
      g_assert_cmpstr (adw_action_row_get_subtitle (find_detail (dialog, "Dependencies")),
                       ==, "leaf");
      AdwSwitchRow *enabled = ADW_SWITCH_ROW (find_detail (dialog, "Enable mod"));
      g_assert_false (adw_switch_row_get_active (enabled));
      adw_switch_row_set_active (enabled, TRUE);
      g_assert_true (g_file_test (enabled_path, G_FILE_TEST_IS_REGULAR));
      g_assert_false (g_file_test (disabled_path, G_FILE_TEST_EXISTS));
      AdwSwitchRow *locked = ADW_SWITCH_ROW (find_detail (dialog, "Lock updates"));
      adw_switch_row_set_active (locked, TRUE);
      g_assert_true (file->update_locked);
      adw_switch_row_set_active (locked, FALSE);
      g_assert_false (file->update_locked);
      adw_switch_row_set_active (enabled, FALSE);
      g_assert_true (g_file_test (disabled_path, G_FILE_TEST_IS_REGULAR));
      adw_dialog_force_close (ADW_DIALOG (dialog));
    }
  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_row_toggle_and_selection_keep_state_consistent (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *root =
    g_dir_make_tmp ("nuvashalauncher-content-installed-XXXXXX", &error);
  g_autofree char *data = g_build_filename (root, "data", NULL);
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data);
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (
      manager, "Installed", NULL, "1.21.1", NUVASHALAUNCHER_LOADER_FABRIC,
      "0.15.0", &error);
  g_autofree char *instance_directory = NULL;
  g_autofree char *mods = NULL;
  g_autofree char *enabled_path = NULL;
  g_autofree char *disabled_path = NULL;
  g_autoptr (NuvashaLauncherContentPage) page = NULL;
  NuvashaLauncherContentFile *file = NULL;
  gpointer item = NULL;

  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_object_get (instance, "directory", &instance_directory, NULL);
  mods = g_build_filename (instance_directory, "mods", NULL);
  g_assert_cmpint (g_mkdir_with_parents (mods, 0700), ==, 0);
  enabled_path = g_build_filename (mods, "example.jar", NULL);
  disabled_path = g_strconcat (enabled_path,
                               NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX, NULL);
  g_assert_true (g_file_set_contents (enabled_path, "jar bytes", -1, NULL));

  page = g_object_ref_sink (nuvashalauncher_content_page_new (
    instance, NUVASHALAUNCHER_CONTENT_MOD));
  page->installed.files = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_content_file_free);
  file = g_new0 (NuvashaLauncherContentFile, 1);
  file->path = g_strdup (enabled_path);
  file->filename = g_strdup ("example.jar");
  file->enabled = TRUE;
  file->project_name = g_strdup ("Example Mod");
  g_ptr_array_add (page->installed.files, file);

  nuvashalauncher_content_page_populate_installed_items (page);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (page->installed.store)), ==, 1);
  item = g_hash_table_lookup (page->installed.items, enabled_path);
  g_assert_nonnull (item);

  g_assert_true (nuvashalauncher_content_page_toggle_file (page, file));
  g_assert_false (file->enabled);
  g_assert_false (g_file_test (enabled_path, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (disabled_path, G_FILE_TEST_IS_REGULAR));
  g_assert_null (g_hash_table_lookup (page->installed.items, enabled_path));
  g_assert_true (g_hash_table_lookup (page->installed.items, disabled_path) == item);

  gtk_editable_set_text (GTK_EDITABLE (page->installed.search_entry), "example");
  g_assert_cmpuint (
    g_list_model_get_n_items (G_LIST_MODEL (page->installed.filter_model)), ==, 1);

  gtk_editable_set_text (GTK_EDITABLE (page->installed.search_entry), "nomatch");
  g_assert_cmpuint (
    g_list_model_get_n_items (G_LIST_MODEL (page->installed.filter_model)), ==, 0);

  gtk_editable_set_text (GTK_EDITABLE (page->installed.search_entry), "");
  g_assert_cmpuint (
    g_list_model_get_n_items (G_LIST_MODEL (page->installed.filter_model)), ==, 1);

  g_set_str (&file->project_id, "123");
  g_set_str (&file->version_id, "456");
  g_set_str (&file->provider, "Modrinth");
  g_assert_false (content_file_can_update (file));
  g_set_str (&file->provider, "CurseForge");
  g_assert_true (content_file_can_update (file));
  file->update_locked = TRUE;
  g_assert_false (content_file_can_update (file));
  file->update_locked = FALSE;
  g_clear_pointer (&file->provider, g_free);
  g_clear_pointer (&file->project_id, g_free);
  g_clear_pointer (&file->version_id, g_free);

  test_dependent_closure (page, file);
  test_installed_details (page, file, enabled_path, disabled_path);
  g_print ("ok - installed row toggles and search filter keep state consistent\n");
  /* Closing immediately after locking must keep the pending edit. */
  file->update_locked = TRUE;
  queue_persist_identified_file (page, file);
  g_clear_object (&page);
  gboolean saved = FALSE;
  gint64 until = g_get_monotonic_time () + 3 * G_TIME_SPAN_SECOND;
  while (!saved && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_autoptr (GPtrArray) entries = nuvashalauncher_content_index_load_sync (
        instance_directory, NUVASHALAUNCHER_CONTENT_MOD, NULL);
      for (guint i = 0; entries && i < entries->len; i++)
        {
          NuvashaLauncherContentIndexEntry *entry = g_ptr_array_index (entries, i);
          if (g_str_equal (entry->filename, "example.jar") && entry->update_locked)
            saved = TRUE;
        }
      g_usleep (1000);
    }
  g_assert_true (saved);
  nuvashalauncher_fs_remove_tree (root);
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  if (!gtk_init_check ())
    {
      g_print ("skipped - no display, cannot build installed content rows\n");
      return 77;
    }

  adw_init ();
  test_row_toggle_and_selection_keep_state_consistent ();
  return 0;
}
