/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "pages/content/content-page-private.h"
#include "instance/instance-manager.h"

#include <gtk/gtk.h>
#include <glib/gstdio.h>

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

  g_print ("ok - installed row toggles and search filter keep state consistent\n");
  g_clear_object (&page);
  g_remove (disabled_path);
  g_remove (mods);
  g_remove (instance_directory);
  g_remove (root);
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

  test_row_toggle_and_selection_keep_state_consistent ();
  return 0;
}
