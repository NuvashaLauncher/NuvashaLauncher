/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "test-curseforge-pack.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include <gtk/gtk.h>
#include "test-common.h"
#include "curseforge/curseforge.h"
#include "download/downloads.h"
#include "pages/instance/instance-page-private.h"
#include <libsoup/soup.h>

static void
test_dialog_imports_and_installs (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json =
    pack_index ("Dialog Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherDownloadModpackDialog) dialog = NULL;
  g_autoptr (GtkWindow) window = NULL;
  GtkButton *anchor;
  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG,
      NULL },
    ZIP_FILE ("overrides/config/options.txt", "from overrides"),
    ZIP_FILE ("overrides/icon.png", "icon bytes"),
  };
  gboolean finished = FALSE;
  gint64 deadline = 0;

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));
  manager = manager_new (data_dir);

  dialog = nuvashalauncher_download_modpack_dialog_new_for_file (manager, zip_path);
  g_assert_nonnull (dialog);
  /* The constructor returns a floating dialog, as GTK widget constructors
   * do. Keep the reference owned by this test rather than relying on an
   * unrelated in-flight browser request to keep the dialog alive. */
  g_object_ref_sink (dialog);
  window = GTK_WINDOW (g_object_ref_sink (gtk_window_new ()));
  anchor = GTK_BUTTON (gtk_button_new ());
  gtk_window_set_child (window, GTK_WIDGET (anchor));
  gtk_widget_set_opacity (GTK_WIDGET (window), 0.0);
  gtk_widget_set_focusable (GTK_WIDGET (window), FALSE);
  gtk_window_present (window);
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (anchor));

  /* The import runs on the main loop: the pack is read, the install goes
     on, and both release the operations they started. */
  deadline = g_get_monotonic_time () + 30 * G_TIME_SPAN_SECOND;

  while (!finished && g_get_monotonic_time () < deadline)
    {
      if (manager_count (manager) > 0)
        finished = TRUE;

      g_main_context_iteration (NULL, FALSE);
    }

  g_assert_true (finished);
  g_assert_cmpuint (manager_count (manager), ==, 1);

  g_assert_true (adw_dialog_close (ADW_DIALOG (dialog)));
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  gtk_window_destroy (window);
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
  remove_recursive (dir);
  g_print ("ok - the dialog reads a pack and installs it in one go\n");
}

static void
write_local_pack (const char *path, const char *version, const char *override, const char *contents)
{
  g_autofree char *manifest = g_strdup_printf (
    "{\"manifestType\":\"minecraftModpack\",\"name\":\"Offline Pack\",\"version\":\"%s\","
    "\"minecraft\":{\"version\":\"1.20.1\",\"modLoaders\":[{\"id\":\"forge-47.2.0\","
    "\"primary\":true}]},\"files\":[],\"overrides\":\"overrides\"}", version);
  ZipEntry entries[] = {
    { "manifest.json", manifest, strlen (manifest), AE_IFREG, NULL },
    { override, contents, strlen (contents), AE_IFREG, NULL },
  };
  zip_write (path, entries, G_N_ELEMENTS (entries));
}

static void
wait_for_pack_download (GPtrArray *jobs, gboolean cancel)
{
  g_assert_cmpuint (jobs->len, ==, 1);
  if (cancel)
    nuvashalauncher_download_cancel (g_ptr_array_index (jobs, 0));
  gint64 until = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
  while (jobs->len && g_get_monotonic_time () < until)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  g_assert_cmpuint (jobs->len, ==, 0);
}

static void
test_remote_files (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *path = g_build_filename (root, "remote.zip", NULL);
  write_remote_pack (path);
  PackServer state = { 0 };
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_pack, &state, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *base = g_strdup_printf ("http://127.0.0.1:%d/v1", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (root);
  nuvashalauncher_download_modpack_import_curseforge_zip (manager, path);
  wait_for_pack_download (nuvashalauncher_downloads_get_all (), FALSE);
  g_assert_cmpuint (state.downloads, ==, 2);
  g_assert_cmpuint (manager_count (manager), ==, 1);
  g_autoptr (NuvashaLauncherInstance) instance = g_list_model_get_item (
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager)), 0);
  g_autofree char *dir = NULL;
  g_object_get (instance, "directory", &dir, NULL);
  check_item (dir, NUVASHALAUNCHER_CONTENT_MOD, "mods/example.jar", "mod", "11");
  check_item (dir, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK, "resourcepacks/textures.zip", "textures", "22");
  g_autoptr (NuvashaLauncherModpackMetadata) meta = nuvashalauncher_modpack_metadata_read (dir);
  g_assert_nonnull (meta);
  g_assert_cmpuint (meta->files->len, ==, 3);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  nuvashalauncher_curseforge_set_api_key (NULL);
  remove_recursive (root);
}

static GtkWidget *
find_picker_widget (GtkWidget *widget, GType type)
{
  if (g_type_is_a (G_OBJECT_TYPE (widget), type) &&
      (type != GTK_TYPE_BUTTON || gtk_widget_has_css_class (widget, "suggested-action")))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_picker_widget (child, type);
      if (match != NULL)
        return match;
    }
  return NULL;
}

static void
test_picker (NuvashaLauncherInstancePage *page)
{
  g_autoptr (GtkWidget) row = g_object_ref_sink (instance_page_modpack_action_new (page));
  g_signal_emit_by_name (row, "activated");
  g_assert_nonnull (page->modpack_picker);
  GtkWidget *dialog = GTK_WIDGET (page->modpack_picker);
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (!g_object_get_data (G_OBJECT (dialog), "modpack-picker") && g_get_monotonic_time () < deadline)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (1000);
    }
  GtkListBox *list = GTK_LIST_BOX (find_picker_widget (dialog, GTK_TYPE_LIST_BOX));
  GtkWidget *apply = find_picker_widget (dialog, GTK_TYPE_BUTTON);
  g_assert_nonnull (list);
  g_assert_nonnull (apply);
  g_assert_null (gtk_list_box_get_row_at_index (list, 2));
  GtkListBoxRow *next = gtk_list_box_get_row_at_index (list, 0);
  GtkListBoxRow *current = gtk_list_box_get_row_at_index (list, 1);
  gtk_list_box_select_row (list, current);
  g_assert_false (gtk_widget_get_sensitive (apply));
  gtk_list_box_select_row (list, next);
  g_assert_true (gtk_widget_get_sensitive (apply));
  g_signal_emit_by_name (apply, "clicked");
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_false (gtk_widget_get_sensitive (GTK_WIDGET (list)));
  wait_for_pack_download (nuvashalauncher_downloads_get_all (), FALSE);
  g_assert_true (gtk_widget_get_sensitive (GTK_WIDGET (list)));
  g_assert_false (gtk_widget_get_sensitive (apply));
  g_assert_true (gtk_widget_get_visible (g_object_get_data (G_OBJECT (next), "installed-label")));
  g_assert_false (gtk_widget_get_visible (g_object_get_data (G_OBJECT (current), "installed-label")));
  adw_dialog_force_close (ADW_DIALOG (dialog));
}

static void
serve_update (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *message,
              const char *path, GHashTable *query G_GNUC_UNUSED, gpointer data)
{
  if (g_str_equal (path, "/v1/mods/123/files"))
    {
      int port = g_uri_get_port (soup_server_message_get_uri (message));
      g_autofree char *json = g_strdup_printf (
        "{\"data\":[{\"id\":236,\"modId\":123,\"fileName\":\"blocked.zip\"},"
        "{\"id\":235,\"modId\":123,\"displayName\":\"New release\",\"fileName\":\"new.zip\","
        "\"downloadUrl\":\"http://127.0.0.1:%d/update.zip\",\"releaseType\":1},"
        "{\"id\":234,\"modId\":123,\"displayName\":\"Current\",\"fileName\":\"old.zip\","
        "\"downloadUrl\":\"http://127.0.0.1:%d/old.zip\",\"releaseType\":1}]}", port, port);
      soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
      soup_server_message_set_response (message, "application/json", SOUP_MEMORY_COPY, json, strlen (json));
      return;
    }
  g_assert_cmpstr (path, ==, "/update.zip");
  gsize length;
  const char *contents = g_bytes_get_data (data, &length);
  soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (message, "application/zip", SOUP_MEMORY_COPY, contents, length);
}

static void
test_instance_actions (NuvashaLauncherInstancePage *page)
{
  AdwWindow *window = ADW_WINDOW (adw_window_new ());
  adw_window_set_content (window, GTK_WIDGET (page));
  gtk_window_present (GTK_WINDOW (window));
  on_delete_clicked (NULL, page);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (adw_window_get_visible_dialog (window));
  g_assert_cmpstr (adw_alert_dialog_get_default_response (alert), ==, "cancel");
  g_assert_cmpint (adw_alert_dialog_get_response_appearance (alert, "delete"),
                   ==, ADW_RESPONSE_DESTRUCTIVE);
  adw_dialog_force_close (ADW_DIALOG (alert));

  on_create_shortcut_clicked (NULL, page);
  alert = ADW_ALERT_DIALOG (adw_window_get_visible_dialog (window));
  GtkWidget *name = adw_alert_dialog_get_extra_child (alert);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (name)), ==, "Offline Pack");
  adw_dialog_force_close (ADW_DIALOG (alert));

  g_assert_true (nuvashalauncher_settings_set_export_metadata (page->settings, TRUE, NULL));
  on_export_clicked (NULL, page);
  AdwDialog *export = adw_window_get_visible_dialog (window);
  GtkEditable *version = GTK_EDITABLE (gtk_widget_get_template_child (
    GTK_WIDGET (export), G_OBJECT_TYPE (export), "version_row"));
  GtkWidget *summary = GTK_WIDGET (gtk_widget_get_template_child (
    GTK_WIDGET (export), G_OBJECT_TYPE (export), "summary_row"));
  GtkToggleButton *zip = GTK_TOGGLE_BUTTON (gtk_widget_get_template_child (
    GTK_WIDGET (export), G_OBJECT_TYPE (export), "format_zip_btn"));
  g_assert_cmpstr (gtk_editable_get_text (version), ==, "3.0");
  g_assert_true (gtk_widget_get_visible (summary));
  gtk_toggle_button_set_active (zip, TRUE);
  g_assert_false (gtk_widget_get_visible (summary));
  adw_dialog_force_close (export);

  on_duplicate_clicked (NULL, page);
  alert = ADW_ALERT_DIALOG (adw_window_get_visible_dialog (window));
  GtkWidget *options = adw_alert_dialog_get_extra_child (alert);
  GtkWidget *entry = gtk_widget_get_first_child (options);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (entry)), ==, "Copy of Offline Pack");
  g_assert_true (gtk_check_button_get_active (GTK_CHECK_BUTTON (gtk_widget_get_next_sibling (entry))));
  g_assert_false (gtk_check_button_get_active (GTK_CHECK_BUTTON (gtk_widget_get_last_child (options))));
  adw_dialog_force_close (ADW_DIALOG (alert));
  while (g_main_context_iteration (NULL, FALSE))
    ;
  g_assert_cmpuint (manager_count (page->manager), ==, 1);
  test_picker (page);
  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_curseforge_update (NuvashaLauncherInstanceManager *manager,
                        NuvashaLauncherInstance *instance, const char *dir,
                        const char *directory)
{
  g_autoptr (AdwApplication) app = adw_application_new (NULL, G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncher) launcher = nuvashalauncher_launcher_new (instance, settings, NULL);
  g_autoptr (NuvashaLauncherInstancePage) page = g_object_ref_sink (
    nuvashalauncher_instance_page_new (manager, instance, settings, launcher));
  g_autofree char *update = g_build_filename (dir, "update.zip", NULL);
  write_local_pack (update, "3.0", "overrides/config/new.txt", "updated");
  g_autofree char *personal = g_build_filename (directory, "config", "mine.txt", NULL);
  g_assert_true (g_file_set_contents (personal, "custom", -1, NULL));
  g_autoptr (GFile) archive = g_file_new_for_path (update);
  g_autoptr (GBytes) bytes = g_file_load_bytes (archive, NULL, NULL, NULL);
  g_assert_nonnull (bytes);
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_update, bytes, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  g_autofree char *url = g_strdup_printf ("http://127.0.0.1:%d/update.zip", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_autofree char *sha1 = g_compute_checksum_for_bytes (G_CHECKSUM_SHA1, bytes);
  NuvashaLauncherCatalogFile file = { .url = url, .sha1 = sha1 };
  g_autoptr (GPtrArray) files = g_ptr_array_new ();
  g_ptr_array_add (files, &file);
  NuvashaLauncherCatalogVersion version = {
    .version_number = "3.0", .version_id = "234", .files = files
  };

  for (guint pass = 0; pass < 2; pass++)
    {
      instance_page_start_cf_modpack_update (page, "123", &version);
      g_assert_true (nuvashalauncher_instance_is_updating_modpack (instance));
      wait_for_pack_download (nuvashalauncher_downloads_get_all (), !pass);
      g_assert_false (nuvashalauncher_instance_is_updating_modpack (instance));
      g_autoptr (NuvashaLauncherModpackMetadata) meta =
        nuvashalauncher_modpack_metadata_read (directory);
      g_assert_nonnull (meta);
      g_assert_cmpstr (meta->version_name, ==, pass ? "3.0" : "2.1");
      g_assert_true (g_file_test (personal, G_FILE_TEST_IS_REGULAR));
    }
  g_autofree char *added = g_build_filename (directory, "config", "new.txt", NULL);
  g_autofree char *old = g_build_filename (directory, "config", "settings.txt", NULL);
  g_assert_true (g_file_test (added, G_FILE_TEST_IS_REGULAR));
  g_assert_false (g_file_test (old, G_FILE_TEST_EXISTS));
  g_autofree char *base = g_uri_resolve_relative (url, "/v1", 0, NULL);
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), base);
  nuvashalauncher_curseforge_set_api_key ("test-only");
  test_instance_actions (page);
  g_autoptr (NuvashaLauncherModpackMetadata) installed =
    nuvashalauncher_modpack_metadata_read (directory);
  g_assert_nonnull (installed);
  g_assert_cmpstr (installed->version_id, ==, "235");
  g_autofree char *preserved = NULL;
  g_assert_true (g_file_get_contents (personal, &preserved, NULL, NULL));
  g_assert_cmpstr (preserved, ==, "custom");
  nuvashalauncher_curseforge_client_set_base_url (
    nuvashalauncher_curseforge_client_get_default (), NULL);
  nuvashalauncher_curseforge_set_api_key (NULL);
}

static void
test_local_curseforge_import (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *path = g_build_filename (dir, "local.zip", NULL);
  write_local_pack (path, "2.1", "overrides/config/settings.txt", "local settings");
  guint32 fingerprint = 0;
  g_assert_true (nuvashalauncher_curseforge_fingerprint_file (path, &fingerprint, NULL));
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data_dir);

  /* Cancel the first import before its worker can publish an instance.
   * Reusing the same archive must then succeed without a network request. */
  for (guint pass = 0; pass < 2; pass++)
    {
      nuvashalauncher_download_modpack_import_curseforge_zip (manager, path);
      wait_for_pack_download (nuvashalauncher_downloads_get_all (), !pass);
      g_assert_cmpuint (manager_count (manager), ==, pass);
      g_assert_true (g_file_test (path, G_FILE_TEST_IS_REGULAR));
    }

  g_autoptr (NuvashaLauncherInstance) instance = g_list_model_get_item (
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager)), 0);
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *config = g_build_filename (directory, "config", "settings.txt", NULL);
  g_autofree char *contents = NULL;
  g_assert_true (g_file_get_contents (config, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "local settings");
  g_autoptr (NuvashaLauncherModpackMetadata) meta =
    nuvashalauncher_modpack_metadata_read (directory);
  g_assert_nonnull (meta);
  g_assert_cmpstr (meta->provider, ==, "CurseForge");
  g_assert_cmpstr (meta->version_name, ==, "2.1");
  g_assert_cmpuint (meta->archive_murmur2, ==, fingerprint);
  if (gtk_is_initialized ())
    test_curseforge_update (manager, instance, dir, directory);
  g_clear_object (&manager);
  remove_recursive (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  test_install_broadway_log_filter ();
  g_test_add_func ("/modpack/local-curseforge", test_local_curseforge_import);
  g_test_add_func ("/modpack/remote-files", test_remote_files);
  if (gtk_init_check ())
    g_test_add_func ("/modpack/dialog-import", test_dialog_imports_and_installs);
  return g_test_run ();
}
