/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "pages/content/content-page-private.h"
#include "instance/instance-manager.h"

#include <gtk/gtk.h>
#include <libsoup/soup.h>
#include "modrinth/modrinth.h"
#include "curseforge/curseforge.h"
#include <glib/gstdio.h>

typedef struct {
  GMainLoop *loop;
  NuvashaLauncherContentPage *page;
  gboolean timed_out;
} Wait;

static gboolean
page_settled (gpointer user_data)
{
  Wait *wait = user_data;

  if (wait->page->installed.loaded &&
      !gtk_widget_get_visible (GTK_WIDGET (wait->page->installed.loading)) &&
      !wait->page->installed.identifying)
    {
      g_main_loop_quit (wait->loop);
      return G_SOURCE_REMOVE;
    }

  return G_SOURCE_CONTINUE;
}

static gboolean
wait_timeout (gpointer user_data)
{
  Wait *wait = user_data;

  wait->timed_out = TRUE;
  g_main_loop_quit (wait->loop);
  return G_SOURCE_REMOVE;
}

static void
wait_for_page (NuvashaLauncherContentPage *page)
{
  Wait wait = {
    .loop = g_main_loop_new (NULL, FALSE),
    .page = page,
  };
  guint settle_source = g_timeout_add (10, page_settled, &wait);
  guint timeout_source = g_timeout_add_seconds (5, wait_timeout, &wait);

  g_main_loop_run (wait.loop);

  if (wait.timed_out)
    {
      g_source_remove (settle_source);
      g_error ("content page did not settle");
    }
  else
    g_source_remove (timeout_source);

  g_main_loop_unref (wait.loop);
}

static NuvashaLauncherInstanceManager *
make_manager (char **root_out, char **instance_directory_out,
              NuvashaLauncherInstance **instance_out)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *root =
    g_dir_make_tmp ("nuvashalauncher-content-identify-XXXXXX", &error);
  g_autofree char *data = g_build_filename (root, "data", NULL);
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data);
  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (
      manager, "Identify", NULL, "1.21.1", NUVASHALAUNCHER_LOADER_FABRIC,
      "0.15.0", &error);

  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_object_get (instance, "directory", instance_directory_out, NULL);
  *root_out = g_steal_pointer (&root);
  *instance_out = instance;
  return g_steal_pointer (&manager);
}

static void
test_empty_folder_finishes_identification (void)
{
  g_autofree char *root = NULL;
  g_autofree char *instance_directory = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autofree char *mods = NULL;
  g_autoptr (NuvashaLauncherContentPage) page = NULL;
  g_autoptr (GError) error = NULL;

  manager = make_manager (&root, &instance_directory, &instance);
  mods = g_build_filename (instance_directory, "mods", NULL);
  g_assert_cmpint (g_mkdir_with_parents (mods, 0700), ==, 0);

  page = g_object_ref_sink (nuvashalauncher_content_page_new (
    instance, NUVASHALAUNCHER_CONTENT_MOD));
  reload_installed (page);
  wait_for_page (page);

  g_assert_cmpuint (page->installed.files->len, ==, 0);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (page->installed.status)));
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (page->installed.scroller)));
  g_assert_false (page->installed.identifying);

  g_print ("ok - an empty content folder settles with an empty model\n");
  g_clear_object (&page);
  g_clear_object (&instance);
  g_clear_object (&manager);
  g_remove (mods);
  g_remove (instance_directory);
  g_remove (root);
}

static void
test_unreadable_folder_shows_failure_state (void)
{
  g_autofree char *root = NULL;
  g_autofree char *instance_directory = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autofree char *mods = NULL;
  g_autoptr (NuvashaLauncherContentPage) page = NULL;

  manager = make_manager (&root, &instance_directory, &instance);
  mods = g_build_filename (instance_directory, "mods", NULL);
  g_assert_true (g_file_set_contents (mods, "not a directory", -1, NULL));

  page = g_object_ref_sink (nuvashalauncher_content_page_new (
    instance, NUVASHALAUNCHER_CONTENT_MOD));
  reload_installed (page);
  wait_for_page (page);

  g_assert_null (page->installed.files);
  g_assert_true (gtk_widget_get_visible (GTK_WIDGET (page->installed.status)));
  g_assert_false (gtk_widget_get_visible (GTK_WIDGET (page->installed.loading)));
  g_assert_false (page->installed.identifying);

  g_print ("ok - a content scan failure leaves a stable failure state\n");
  g_clear_object (&page);
  g_clear_object (&instance);
  g_clear_object (&manager);
  g_remove (mods);
  g_remove (instance_directory);
  g_remove (root);
}

typedef struct {
  guint count;
  char *hashes[2];
  guint32 fingerprint;
  guint lookups;
  guint titles;
} Catalog;

static void
identify_handler (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *msg,
                  const char *path, GHashTable *query, gpointer data)
{
  Catalog *catalog = data;
  gboolean batch = catalog->count > 1;
  g_autoptr (GString) json = g_string_new (NULL);
  if (catalog->fingerprint)
    {
      if (g_str_equal (path, "/v2/version_files"))
        g_string_append (json, "{}");
      else if (g_str_equal (path, "/v2/fingerprints/432"))
        {
          catalog->lookups++;
          SoupMessageBody *body = soup_server_message_get_request_body (msg);
          g_autoptr (JsonParser) parser = json_parser_new ();
          g_assert_true (json_parser_load_from_data (parser, body->data, body->length, NULL));
          JsonObject *request = json_node_get_object (json_parser_get_root (parser));
          JsonArray *fingerprints = json_object_get_array_member (request, "fingerprints");
          g_assert_nonnull (fingerprints);
          g_assert_cmpuint (json_array_get_length (fingerprints), ==, 1);
          g_assert_cmpuint (json_array_get_int_element (fingerprints, 0), ==, catalog->fingerprint);
          g_string_append_printf (json,
            "{\"data\":{\"exactMatches\":[{\"id\":12345,\"file\":{\"id\":67890,\"modId\":12345,"
            "\"displayName\":\"First\",\"fileName\":\"pack.zip\",\"fileFingerprint\":%u,"
            "\"releaseType\":1}}]}}", catalog->fingerprint);
        }
      else
        {
          catalog->titles++;
          g_assert_cmpstr (path, ==, "/v2/mods");
          g_string_append (json, "{\"data\":[{\"id\":12345,\"name\":\"Shared pack\",\"slug\":\"shared\"}]}");
        }
    }
  else if (g_str_has_prefix (path, "/v2/version_file"))
    {
      catalog->lookups++;
      if (batch)
        {
          g_assert_cmpstr (path, ==, "/v2/version_files");
          g_string_append_c (json, '{');
        }
      else
        {
          g_assert_true (g_str_has_suffix (path, catalog->hashes[0]));
          g_assert_cmpstr (g_hash_table_lookup (query, "algorithm"), ==, "sha1");
        }
      for (guint i = 0; i < catalog->count; i++)
        {
          if (batch)
            {
              SoupMessageBody *body = soup_server_message_get_request_body (msg);
              g_assert_nonnull (g_strstr_len (body->data, body->length, catalog->hashes[i]));
              g_string_append_printf (json, "%s\"%s\":", i ? "," : "", catalog->hashes[i]);
            }
          g_string_append_printf (json,
            "{\"id\":\"rev%u\",\"project_id\":\"pack%u\",\"name\":\"First\","
            "\"version_number\":\"1.0\",\"dependencies\":["
            "{\"project_id\":\"base\",\"dependency_type\":\"required\"},"
            "{\"project_id\":\"extra\",\"dependency_type\":\"optional\"},"
            "{\"project_id\":\"old\",\"dependency_type\":\"incompatible\"}],"
            "\"files\":[{\"url\":\"https://example.invalid/file.zip\","
            "\"filename\":\"file.zip\",\"primary\":true,\"hashes\":{\"sha1\":\"%s\"}}]}",
            i, i, catalog->hashes[i]);
        }
      if (batch)
        g_string_append_c (json, '}');
    }
  else
    {
      catalog->titles++;
      g_assert_cmpstr (path, ==, batch ? "/v2/projects" : "/v2/project/pack0");
      g_string_append (json, batch
        ? "[{\"id\":\"pack1\",\"title\":\"Pack 1\"},{\"id\":\"pack0\",\"title\":\"Pack 0\"}]"
        : "{\"id\":\"pack0\",\"title\":\"Pack 0\"}");
    }
  soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY,
                                    json->str, json->len);
}

static void
test_identification (guint count, gboolean fallback)
{
  Catalog catalog = { .count = count };
  g_autofree char *root = NULL;
  g_autofree char *directory = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    make_manager (&root, &directory, &instance);
  g_autofree char *folder = g_build_filename (directory, "resourcepacks", NULL);
  g_assert_cmpint (g_mkdir_with_parents (folder, 0700), ==, 0);
  for (guint i = 0; i < count; i++)
    {
      g_autofree char *name = g_strdup_printf ("%u.zip", i);
      g_autofree char *path = g_build_filename (folder, name, NULL);
      g_assert_true (g_file_set_contents (path, fallback ? "same" : name, -1, NULL));
      if (fallback)
        g_assert_true (nuvashalauncher_curseforge_fingerprint_file (path, &catalog.fingerprint, NULL));
      catalog.hashes[i] = g_compute_checksum_for_string (G_CHECKSUM_SHA1, name, -1);
    }
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, identify_handler, &catalog, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *url = g_strdup_printf ("http://127.0.0.1:%d/v2", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  nuvashalauncher_modrinth_client_set_base_url (
    nuvashalauncher_modrinth_client_get_default (), url);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), url);
  if (fallback)
    nuvashalauncher_curseforge_set_api_key ("test-only");
  g_autoptr (NuvashaLauncherContentPage) page = g_object_ref_sink (
    nuvashalauncher_content_page_new (instance, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK));
  reload_installed (page);
  wait_for_page (page);
  g_assert_cmpuint (page->installed.files->len, ==, count);
  g_assert_cmpuint (catalog.lookups, ==, 1);
  gint64 until = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  for (guint i = 0; i < count; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (page->installed.files, i);
      guint index = file->filename[0] - '0';
      g_assert_cmpuint (index, <, count);
      g_autofree char *title = fallback ? g_strdup ("Shared pack") : g_strdup_printf ("Pack %u", index);
      g_autofree char *id = g_strdup_printf ("rev%u", index);
      while (g_strcmp0 (file->project_name, title) && g_get_monotonic_time () < until)
        {
          g_main_context_iteration (NULL, FALSE);
          g_usleep (1000);
        }
      g_assert_cmpstr (file->project_name, ==, title);
      if (fallback)
        {
          g_assert_cmpuint (file->murmur2, ==, catalog.fingerprint);
          g_assert_cmpstr (file->version_id, ==, "67890");
          g_assert_cmpstr (file->provider, ==, "CurseForge");
          continue;
        }
      g_assert_cmpstr (file->version_id, ==, id);
      g_assert_cmpstr (file->provider, ==, "Modrinth");
      g_assert_nonnull (file->required_dependencies);
      g_assert_nonnull (file->optional_dependencies);
      g_assert_nonnull (file->incompatible_dependencies);
      g_assert_cmpstr (g_ptr_array_index (file->required_dependencies, 0), ==, "base");
      g_assert_cmpstr (g_ptr_array_index (file->optional_dependencies, 0), ==, "extra");
      g_assert_cmpstr (g_ptr_array_index (file->incompatible_dependencies, 0), ==, "old");
    }
  g_assert_cmpuint (catalog.titles, ==, 1);
  flush_dirty_index_files (page);
  g_clear_object (&page);
  nuvashalauncher_modrinth_client_set_base_url (
    nuvashalauncher_modrinth_client_get_default (), NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  if (fallback)
    nuvashalauncher_curseforge_set_api_key (NULL);
  for (guint i = 0; i < count; i++)
    g_free (catalog.hashes[i]);
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  if (!gtk_init_check ())
    {
      g_print ("skipped - no display, cannot build the content page\n");
      return 77;
    }

  test_identification (1, FALSE);
  test_identification (2, FALSE);
  test_identification (2, TRUE);
  test_empty_folder_finishes_identification ();
  test_unreadable_folder_shows_failure_state ();
  return 0;
}
