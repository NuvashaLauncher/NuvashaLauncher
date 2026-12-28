/* SPDX-License-Identifier: GPL-3.0-only */

#include "test-curseforge-pack.h"
#include "app/context.h"
#include "cli-private.h"

int
main (void)
{
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
  g_autofree char *root = make_tmp_dir ();
  g_setenv ("XDG_DATA_HOME", root, TRUE);
  g_autofree char *archive = g_build_filename (root, "input.zip", NULL);
  write_remote_pack (archive);
  PackServer state = { .fail = TRUE };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_pack, &state, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *base = g_strdup_printf ("http://127.0.0.1:%d/v1", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_assert_true (nuvashalauncher_settings_set_curseforge_api_key (settings, "test-only", NULL));

  /* A partially downloaded pack must leave no registration or destination
   * that prevents the same import from succeeding on retry. */
  g_assert_cmpint (cli_import_modpack (archive, "Retry", TRUE), ==, 1);
  g_assert_cmpuint (state.downloads, >, 0);
  state.fail = FALSE;
  g_assert_cmpint (cli_import_modpack (archive, "Retry", TRUE), ==, 0);
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  g_assert_true (nuvashalauncher_instance_manager_load (manager, NULL));
  g_assert_cmpuint (manager_count (manager), ==, 1);
  g_autoptr (NuvashaLauncherInstance) instance = g_list_model_get_item (
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager)), 0);
  g_autofree char *dir = NULL;
  g_autofree char *name = NULL;
  g_object_get (instance, "directory", &dir, "name", &name, NULL);
  g_assert_cmpstr (name, ==, "Retry");
  check_item (dir, NUVASHALAUNCHER_CONTENT_MOD, "mods/example.jar", "mod", "11");
  check_item (dir, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, "resourcepacks/textures.zip", "textures", "22");
  g_autoptr (GPtrArray) mods =
    nuvashalauncher_content_index_load_sync (dir, NUVASHALAUNCHER_CONTENT_MOD, NULL);
  NuvashaLauncherContentIndexEntry *mod = g_ptr_array_index (mods, 0);
  g_assert_cmpuint (mod->required_dependencies->len, ==, 1);
  g_assert_cmpstr (g_ptr_array_index (mod->required_dependencies, 0), ==, "cf:9");
  g_autoptr (NuvashaLauncherModpackMetadata) meta = nuvashalauncher_modpack_metadata_read (dir);
  g_assert_nonnull (meta);
  g_assert_nonnull (meta->files);
  g_assert_cmpuint (meta->files->len, ==, 3);
  g_assert_true (g_file_test (archive, G_FILE_TEST_IS_REGULAR));
  g_clear_object (&ctx);
  remove_recursive (root);
  return 0;
}
