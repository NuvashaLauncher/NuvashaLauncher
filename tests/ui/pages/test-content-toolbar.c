/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <gtk/gtk.h>
#include <libadwaita-1/adwaita.h>

#include "pages/content/content-page-install-private.h"
#include "instance/instance-manager.h"
#include "modrinth/modrinth.h"

static GtkWidget *
find_toolbar_button (GtkWidget *w, const char *label)
{
  if (w == NULL)
    return NULL;

  if (GTK_IS_BUTTON (w) && g_strcmp0 (gtk_widget_get_tooltip_text (w), label) == 0)
    return w;

  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL;
       c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_toolbar_button (c, label);

      if (found != NULL)
        return found;
    }

  return NULL;
}

typedef struct {
  guint finished;
  guint destroyed;
} PlanResult;

static void
plan_rejected (gboolean success, gpointer user_data)
{
  PlanResult *result = user_data;
  g_assert_false (success);
  g_assert_cmpuint (result->destroyed, ==, 0);
  result->finished++;
}

static void
plan_result_released (gpointer user_data)
{
  PlanResult *result = user_data;
  result->destroyed++;
}

static void
assert_plan_rejected (NuvashaLauncherContentPage *page, NuvashaLauncherCatalogVersion *version)
{
  PlanResult result = { 0 };
  start_plan_direct (page, version, "Example", plan_rejected, &result, plan_result_released);
  g_assert_cmpuint (result.finished, ==, 1);
  g_assert_cmpuint (result.destroyed, ==, 1);
}

static void
test_direct_install (NuvashaLauncherContentPage *page)
{
  g_autoptr (NuvashaLauncherCatalogVersion) version = g_new0 (NuvashaLauncherCatalogVersion, 1);
  version->project_id = g_strdup ("example");
  version->version_id = g_strdup ("release");
  version->game_versions = g_ptr_array_new_with_free_func (g_free);
  version->loaders = g_ptr_array_new_with_free_func (g_free);
  version->dependencies = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_catalog_dependency_free);
  version->files = g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_catalog_file_free);
  /* A rejected picker request must leave an unrelated update in progress. */
  nuvashalauncher_content_install_model_start_updates (page->install_model, g_ptr_array_new ());
  assert_plan_rejected (page, nuvashalauncher_catalog_version_copy (version));
  g_assert_true (page->install_model->updating);
  nuvashalauncher_content_install_model_finish_updates (page->install_model);

  NuvashaLauncherCatalogFile *file = g_new0 (NuvashaLauncherCatalogFile, 1);
  file->filename = g_strdup ("new.jar");
  file->url = g_strdup ("https://example.invalid/new.jar");
  g_ptr_array_add (version->files, file);

  InstallFile *update = content_install_file_of (version, "/mods/old.jar.disabled", TRUE, "Example");
  g_assert_nonnull (update);
  g_assert_cmpstr (update->filename, ==, "new.jar.disabled");
  g_assert_cmpstr (update->replaces, ==, "/mods/old.jar.disabled");
  content_install_file_free (update);
  update = content_install_file_of (version, "/mods/new.jar.disabled", TRUE, "Example");
  g_assert_null (update->replaces);
  content_install_file_free (update);

  g_autoptr (NuvashaLauncherCatalogVersion) conflict = nuvashalauncher_catalog_version_copy (version);
  for (guint i = 0; i < 2; i++)
    {
      NuvashaLauncherCatalogDependency *dep = g_new0 (NuvashaLauncherCatalogDependency, 1);
      dep->type = NUVASHALAUNCHER_DEPENDENCY_REQUIRED;
      dep->project_id = g_strdup ("library");
      dep->version_id = g_strdup (i == 0 ? "v1" : "v2");
      g_ptr_array_add (conflict->dependencies, dep);
    }
  assert_plan_rejected (page, g_steal_pointer (&conflict));

  g_cancellable_cancel (page->browse.model->cancellable);
  assert_plan_rejected (page, g_steal_pointer (&version));
}

int
main (int argc, char **argv)
{
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherInstance *instance = NULL;

  (void) argc;
  (void) argv;

  g_print ("# Content toolbar actions\n");

  if (!gtk_init_check ())
    {
      g_print ("skipped - no display, cannot build the widgets\n");
      return 77;
    }

  g_autofree char *tmp = g_dir_make_tmp ("nuvashalauncher-content-toolbar-XXXXXX", &error);
  g_assert_no_error (error);
  g_autofree char *data_dir = g_build_filename (tmp, "data", NULL);
  manager = nuvashalauncher_instance_manager_new (data_dir);

  instance = nuvashalauncher_instance_manager_create (manager, "Content", NULL, "1.21.1",
                                          NUVASHALAUNCHER_LOADER_FABRIC, "0.15.0", &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  const NuvashaLauncherContentType types[] = {
    NUVASHALAUNCHER_CONTENT_MOD,
    NUVASHALAUNCHER_CONTENT_RESOURCE_PACK,
    NUVASHALAUNCHER_CONTENT_SHADER_PACK,
    NUVASHALAUNCHER_CONTENT_DATAPACK,
  };

  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    {
      g_autoptr (NuvashaLauncherContentPage) page = g_object_ref_sink (
        nuvashalauncher_content_page_new (instance, types[i]));
      GtkWidget *widget = GTK_WIDGET (page);
      GtkWidget *menu = GTK_WIDGET (page->installed.actions_popover);
      GMenuModel *model = gtk_popover_menu_get_menu_model (GTK_POPOVER_MENU (menu));
      gboolean mods = types[i] == NUVASHALAUNCHER_CONTENT_MOD;
      GtkWidget *search = find_toolbar_button (widget, "Search");
      g_autoptr (AdwHeaderBar) header =
        g_object_ref_sink (ADW_HEADER_BAR (adw_header_bar_new ()));

      g_assert_true (gtk_widget_is_ancestor (menu, page->installed.search_bar));
      g_assert_cmpint (g_menu_model_get_n_items (model), ==, mods ? 3 : 2);
      const char *mod_actions[] = { "add", "open-folder", "refresh", "update",
                                    "enable", "disable" };
      const char *other_actions[] = { "add", "open-folder", "refresh", "update" };
      const char **actions = mods ? mod_actions : other_actions;
      guint expected_count = mods ? G_N_ELEMENTS (mod_actions) : G_N_ELEMENTS (other_actions);
      guint index = 0;
      for (int j = 0; j < g_menu_model_get_n_items (model); j++)
        {
          g_autoptr (GMenuModel) section = g_menu_model_get_item_link (model, j, G_MENU_LINK_SECTION);
          g_assert_nonnull (section);
          for (int k = 0; k < g_menu_model_get_n_items (section); k++)
            {
              g_autofree char *name = NULL;
              g_assert_cmpuint (index, <, expected_count);
              g_autofree char *expected = g_strconcat ("installed.", actions[index], NULL);
              g_assert_true (g_menu_model_get_item_attribute (section, k, G_MENU_ATTRIBUTE_ACTION,
                                                              "s", &name));
              g_assert_cmpstr (name, ==, expected);
              g_assert_true (g_action_group_has_action (G_ACTION_GROUP (page->installed.actions),
                                                        actions[index]));
              index++;
            }
        }
      g_assert_cmpuint (index, ==, expected_count);
      g_assert_nonnull (search);
      g_assert_true (gtk_widget_get_parent (search) == GTK_WIDGET (page->bar));
      nuvashalauncher_content_page_attach_header (page, header);
      g_assert_false (gtk_widget_get_visible (search));
      nuvashalauncher_content_page_detach_header (page, header);
      g_assert_true (gtk_widget_get_visible (search));
      g_assert_true (gtk_widget_get_prev_sibling (GTK_WIDGET (page->search_stack)) == search);
      g_assert_true (nuvashalauncher_content_page_is_installed_search_visible (page));
      page->browse.model->searched = TRUE;
      gtk_toggle_button_set_active (page->switcher_browse, TRUE);
      g_assert_true (nuvashalauncher_content_page_is_installed_search_visible (page));
      g_assert_false (gtk_widget_is_ancestor (menu, page->browse.search_bar));
      if (mods)
        test_direct_install (page);
    }

  g_object_unref (instance);
  return EXIT_SUCCESS;
}
