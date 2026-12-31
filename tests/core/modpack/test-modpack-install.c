#include "test-modpack-common.h"
#include "download/download.h"
#include "util/fs.h"
#include "util/settings.h"
#include <libsoup/soup.h>

static NuvashaLauncherModpack *
load_resolved_pack (const char *path)
{
  g_autoptr (GError) error = NULL;
  NuvashaLauncherModpack *pack = nuvashalauncher_modpack_new_from_zip (path, &error);
  g_assert_no_error (error);
  g_assert_nonnull (pack);
  g_assert_cmpstr (pack->archive_path, ==, path);
  g_assert_true (nuvashalauncher_modpack_resolve (pack, &error));
  g_assert_no_error (error);
  return pack;
}

/* Keep the real provider URL through manifest validation and index generation.
 * Only this test executable redirects the transport to a local server. */
static char *mirror_base;
extern __typeof__ (nuvashalauncher_download_file_dual_hash_async)
  __real_nuvashalauncher_download_file_dual_hash_async;
extern __typeof__ (nuvashalauncher_download_file_dual_hash_async)
  __wrap_nuvashalauncher_download_file_dual_hash_async;

NuvashaLauncherTaskScope *
__wrap_nuvashalauncher_download_file_dual_hash_async (
  NuvashaLauncherDownloadService *service, const char *url, const char *dest,
  const char *hash, GChecksumType type, const char *hash2, GChecksumType type2,
  goffset limit, NuvashaLauncherDownloadProgressFunc progress,
  GAsyncReadyCallback callback, gpointer data)
{
  g_autofree char *local = NULL;
  if (mirror_base != NULL)
    {
      g_assert_true (g_str_has_prefix (url, "https://cdn.modrinth.com/data/"));
      local = g_strconcat (mirror_base, url + strlen ("https://cdn.modrinth.com"), NULL);
    }
  return __real_nuvashalauncher_download_file_dual_hash_async (
    service, local ? local : url, dest, hash, type, hash2, type2, limit, progress, callback, data);
}

typedef struct {
  guint primary_requests, fallback_requests;
  gboolean corrupt;
} Mirror;

static void
serve_mirror (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *message,
              const char *path, GHashTable *query G_GNUC_UNUSED, gpointer data)
{
  Mirror *mirror = data;
  if (g_str_has_suffix (path, "/bad.jar"))
    mirror->primary_requests++;
  else
    mirror->fallback_requests++;
  const char *body = mirror->corrupt || g_str_has_suffix (path, "/bad.jar") ? "wrong" : "valid";
  if (g_str_has_suffix (path, ".txt"))
    body = "small";
  soup_server_message_set_status (message, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (message, "application/octet-stream", SOUP_MEMORY_STATIC, body, 5);
}

static SoupServer *
start_mirror (Mirror *mirror)
{
  g_autoptr (SoupServer) server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve_mirror, mirror, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  mirror_base = g_strdup_printf ("http://127.0.0.1:%d", g_uri_get_port (uris->data));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  return g_steal_pointer (&server);
}

static void
test_download_reservations (void)
{
  /* Two reservations fill the budget, but the actual files are tiny. */
  g_autoptr (GSettings) settings = nuvashalauncher_settings_open_modpack_downloads ();
  g_assert_true (g_settings_set_uint (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY, 32));
  Mirror mirror = { 0 };
  g_autoptr (SoupServer) server = start_mirror (&mirror);
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *archive = g_build_filename (root, "test.mrpack", NULL);
  g_autofree char *sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "small", -1);
  g_autofree char *sha512 = g_compute_checksum_for_string (G_CHECKSUM_SHA512, "small", -1);
  g_autoptr (GString) files = g_string_new (NULL);
  for (guint i = 0; i < 3; i++)
    g_string_append_printf (files,
      "%s{\"path\":\"config/%u.txt\",\"hashes\":{\"sha1\":\"%s\",\"sha512\":\"%s\"},"
      "\"downloads\":[\"https://cdn.modrinth.com/data/project/versions/release/%u.txt\"]}",
      i ? "," : "", i, sha1, sha512, i);
  g_autofree char *index = pack_index ("Mirrors", files->str, "\"minecraft\":\"1.20.1\"");
  ZipEntry entries[] = { { "modrinth.index.json", index, strlen (index), AE_IFREG, NULL } };
  zip_write (archive, entries, G_N_ELEMENTS (entries));
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (root);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = load_resolved_pack (archive);
  g_autoptr (NuvashaLauncherInstance) instance = install_now (pack, manager, "Budget", NULL, &error);
  g_settings_reset (settings, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  for (guint i = 0; i < 3; i++)
    {
      g_autofree char *name = g_strdup_printf ("%u.txt", i);
      g_autofree char *path = g_build_filename (directory, "config", name, NULL);
      g_autofree char *contents = read_file (path);
      g_assert_cmpstr (contents, ==, "small");
    }
  g_clear_pointer (&mirror_base, g_free);
  remove_recursive (root);
}

static void
test_mirror_retry (void)
{
  Mirror mirror = { .corrupt = TRUE };
  g_autoptr (SoupServer) server = start_mirror (&mirror);
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *archive = g_build_filename (root, "test.mrpack", NULL);
  g_autofree char *sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "valid", -1);
  g_autofree char *sha512 = g_compute_checksum_for_string (G_CHECKSUM_SHA512, "valid", -1);
  const char *good = "https://cdn.modrinth.com/data/project/versions/release/good.jar";
  g_autofree char *files = g_strdup_printf (
    "{\"path\":\"mods/game.jar\",\"hashes\":{\"sha1\":\"%s\",\"sha512\":\"%s\"},"
    "\"fileSize\":5,\"downloads\":[\"https://cdn.modrinth.com/data/old/versions/old/bad.jar\",\"%s\"]}",
    sha1, sha512, good);
  g_autofree char *index = pack_index ("Mirrors", files, "\"minecraft\":\"1.20.1\"");
  ZipEntry entries[] = { { "modrinth.index.json", index, strlen (index), AE_IFREG, NULL } };
  zip_write (archive, entries, G_N_ELEMENTS (entries));
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (root);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = load_resolved_pack (archive);
  g_autoptr (NuvashaLauncherInstance) instance = install_now (pack, manager, "Retry", NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_HASH);
  g_clear_error (&error);
  g_assert_cmpuint (manager_count (manager), ==, 0);
  g_assert_cmpuint (mirror.primary_requests, >, 0);
  g_assert_cmpuint (mirror.fallback_requests, >, 0);
  mirror.primary_requests = mirror.fallback_requests = 0;
  mirror.corrupt = FALSE;
  instance = install_now (pack, manager, "Retry", NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_assert_cmpuint (mirror.primary_requests, >, 0);
  g_assert_cmpuint (mirror.fallback_requests, ==, 1);
  g_autofree char *dir = NULL;
  g_object_get (instance, "directory", &dir, NULL);
  g_autofree char *path = g_build_filename (dir, "mods", "game.jar", NULL);
  g_autofree char *contents = NULL;
  g_assert_true (g_file_get_contents (path, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, "valid");
  g_autoptr (GPtrArray) items = nuvashalauncher_content_index_load_sync (
    dir, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (items->len, ==, 1);
  NuvashaLauncherContentIndexEntry *entry = g_ptr_array_index (items, 0);
  g_assert_cmpstr (entry->project_id, ==, "project");
  g_assert_cmpstr (entry->version_id, ==, "release");
  g_assert_cmpstr (entry->download_url, ==, good);
  g_assert_cmpstr (entry->hash, ==, sha1);
  g_assert_cmpstr (entry->hash512, ==, sha512);
  g_assert_cmpuint (entry->size, ==, 5);
  g_clear_pointer (&mirror_base, g_free);
  remove_recursive (root);
}


static void
test_install_offline (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json =
    pack_index ("Offline Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autofree char *instances_dir = g_build_filename (data_dir, "instances", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autofree char *instance_dir = NULL;
  g_autofree char *name = NULL;
  g_autofree char *minecraft = NULL;
  g_autofree char *icon = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_autofree char *options = NULL;
  g_autofree char *client = NULL;
  g_autofree char *server = NULL;

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG,
      NULL },
    ZIP_FILE ("overrides/config/options.txt", "from overrides"),
    ZIP_FILE ("overrides/config/mods.toml", "only overrides"),
    ZIP_FILE ("overrides/icon.png", "icon bytes"),
    ZIP_FILE ("overrides/mods/.index.json", "internal index"),
    ZIP_FILE ("client-overrides/config/options.txt", "from client"),
    ZIP_FILE ("server-overrides/config/server.txt", "from server"),
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  manager = manager_new (data_dir);

  pack = load_resolved_pack (zip_path);

  /* An unregistered directory can remain from an earlier import. */
  g_autofree char *orphan = nuvashalauncher_instance_manager_default_directory (
    manager, "Offline Pack");
  g_assert_cmpint (g_mkdir_with_parents (orphan, 0700), ==, 0);
  g_autofree char *marker = g_build_filename (orphan, "existing-save", NULL);
  g_assert_true (g_file_set_contents (marker, "existing data", -1, &error));
  g_assert_no_error (error);
  instance = install_now (pack, manager, "Offline Pack", NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_object_get (instance, "directory", &instance_dir, "name", &name,
                "minecraft-version", &minecraft, "loader", &loader,
                "icon", &icon, NULL);
  g_assert_cmpstr (name, ==, "Offline Pack");
  g_assert_cmpstr (instance_dir, !=, orphan);
  g_autofree char *existing = read_file (marker);
  g_assert_cmpstr (existing, ==, "existing data");
  g_assert_cmpstr (minecraft, ==, "1.20.1");
  g_assert_cmpint (loader, ==, NUVASHALAUNCHER_LOADER_VANILLA);
  g_assert_true (g_str_has_prefix (instance_dir, instances_dir));
  g_assert_true (g_file_test (instance_dir, G_FILE_TEST_IS_DIR));
  g_assert_nonnull (icon);
  {
    g_autofree char *icon_name = g_path_get_basename (icon);
    g_autofree char *icon_data = read_file (icon);

    g_assert_cmpstr (icon_name, ==, "icon.png");
    g_assert_cmpstr (icon_data, ==, "icon bytes");
  }
  {
    g_autofree char *imported_index =
      g_build_filename (instance_dir, "mods", ".index.json", NULL);

    g_assert_false (g_file_test (imported_index, G_FILE_TEST_EXISTS));
  }

  {
    g_autofree char *options_path =
      g_build_filename (instance_dir, "config", "options.txt", NULL);
    g_autofree char *mods_path =
      g_build_filename (instance_dir, "config", "mods.toml", NULL);
    g_autofree char *server_path =
      g_build_filename (instance_dir, "config", "server.txt", NULL);

    options = read_file (options_path);
    g_assert_cmpstr (options, ==, "from client");

    client = read_file (mods_path);
    g_assert_cmpstr (client, ==, "only overrides");

    server = g_steal_pointer (&server_path);
    g_assert_false (g_file_test (server, G_FILE_TEST_EXISTS));
  }

  /* The instance is registered, and no temporary directory is left
   * next to it. */
  g_assert_cmpuint (manager_count (manager), ==, 1);
  g_assert_false (has_temp_dir (instances_dir));

  /* The override extraction opens the archive separately from the index
   * read above. Repeating the whole operation catches descriptors that are
   * left behind by that path. */
  guint before = open_fd_count ();
  for (guint i = 0; i < 16; i++)
    {
      g_autofree char *repeat_name = g_strdup_printf ("Offline Pack %u", i);
      g_autofree char *repeat_directory =
        g_build_filename (instances_dir, repeat_name, NULL);
      g_autoptr (NuvashaLauncherInstance) repeat =
        install_now (pack, manager, repeat_name, repeat_directory, &error);

      g_assert_no_error (error);
      g_assert_nonnull (repeat);
    }
  g_assert_cmpuint (open_fd_count (), ==, before);

  remove_recursive (dir);
  g_print ("ok - a pack with no files installs from its overrides\n");
}

static void
test_install_rolls_back (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *target =
    g_build_filename (data_dir, "instances", "rollback", NULL);
  g_autofree char *parent = g_path_get_dirname (target);
  g_autofree char *files_json = g_strdup_printf (
    "{\"path\":\"mods/x.jar\","
    "\"hashes\":{\"sha1\":\"aa\",\"sha512\":\"bb\"},"
    "\"fileSize\":10,"
    "\"downloads\":[\"https://evil.example/x.jar\"]}");
  g_autofree char *index_json =
    pack_index ("Bad Pack", files_json, "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG,
      NULL },
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  manager = manager_new (data_dir);

  pack = load_resolved_pack (zip_path);

  instance = install_now (pack, manager, "Bad Pack", target, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_URL);
  g_clear_error (&error);

  /* Nothing of the pack is where it wanted to go, nothing of it is
   * next to where it wanted to go, and nothing lists an instance. */
  g_assert_false (g_file_test (target, G_FILE_TEST_EXISTS));
  g_assert_false (has_temp_dir (parent));
  g_assert_cmpuint (manager_count (manager), ==, 0);

  remove_recursive (dir);
  g_print ("ok - a pack whose URLs are refused leaves nothing behind\n");
}

static void
test_install_leaves_user_data (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *target =
    g_build_filename (data_dir, "instances", "taken", NULL);
  g_autofree char *parent = g_path_get_dirname (target);
  g_autofree char *world = g_build_filename (target, "world", "level.dat", NULL);
  g_autofree char *index_json =
    pack_index ("Taken Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG,
      NULL },
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  /* What is in the place already is user data, not ours to touch. */
  g_autofree char *world_dir = g_path_get_dirname (world);

  g_assert_cmpint (g_mkdir_with_parents (world_dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (world, "precious", -1, &error));
  g_assert_no_error (error);

  manager = manager_new (data_dir);

  pack = load_resolved_pack (zip_path);

  instance = install_now (pack, manager, "Taken Pack", target, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_IO);
  g_clear_error (&error);

  /* The user data is as it was, and no temporary directory was even
   * made: the refusal happens in front of any tree. */
  g_autofree char *kept = read_file (world);

  g_assert_cmpstr (kept, ==, "precious");
  g_assert_false (has_temp_dir (parent));
  g_assert_cmpuint (manager_count (manager), ==, 0);

  remove_recursive (dir);
  g_print ("ok - a place that is taken is left as it is\n");
}

static void
test_install_needs_resolve (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *index_json =
    pack_index ("Unread Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  manager = manager_new (data_dir);

  pack = nuvashalauncher_modpack_new_from_json (index_json, -1, &error);
  g_assert_no_error (error);
  g_assert_nonnull (pack);

  /* The dependencies were never read: the install says so instead of
   * guessing a Minecraft version. */
  instance = install_now (pack, manager, "Unread Pack", NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_LOADER);
  g_clear_error (&error);

  g_assert_cmpuint (manager_count (manager), ==, 0);

  remove_recursive (dir);
  g_print ("ok - an install whose dependencies were never read is refused\n");
}

static void
test_install_invalid_arguments (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json =
    pack_index ("Valid Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG, NULL },
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  manager = manager_new (data_dir);
  pack = load_resolved_pack (zip_path);

  /* NULL pack */
  instance = install_now (NULL, manager, "Pack", NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_FORMAT);
  g_clear_error (&error);

  /* NULL manager */
  instance = install_now (pack, NULL, "Pack", NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_FORMAT);
  g_clear_error (&error);

  /* Empty name */
  instance = install_now (pack, manager, "", NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_FORMAT);
  g_clear_error (&error);

  remove_recursive (dir);
}

static void
test_install_with_content_types (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json =
    pack_index ("Full Content Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autofree char *instance_dir = NULL;

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG, NULL },
    ZIP_FILE ("overrides/resourcepacks/cool.zip", "resource pack data"),
    ZIP_FILE ("overrides/shaderpacks/fancy.zip", "shader pack data"),
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  manager = manager_new (data_dir);
  pack = load_resolved_pack (zip_path);

  instance = install_now (pack, manager, "Full Content Pack", NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_object_get (instance, "directory", &instance_dir, NULL);
  g_assert_nonnull (instance_dir);

  g_autofree char *rp_file = g_build_filename (instance_dir, "resourcepacks", "cool.zip", NULL);
  g_autofree char *sp_file = g_build_filename (instance_dir, "shaderpacks", "fancy.zip", NULL);

  g_assert_true (g_file_test (rp_file, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (sp_file, G_FILE_TEST_EXISTS));

  remove_recursive (dir);
}

static void
test_install_icon_and_remove_archive (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "pack.mrpack", NULL);
  g_autofree char *index_json = pack_index ("Icon Pack", "", "\"minecraft\":\"1.20.1\"");
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autofree char *src_icon = g_build_filename (dir, "source-icon.png", NULL);

  ZipEntry entries[] = {
    { "modrinth.index.json", index_json, strlen (index_json), AE_IFREG, NULL },
  };
  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  manager = manager_new (data_dir);
  pack = load_resolved_pack (zip_path);

  instance = install_now (pack, manager, "Icon Pack", NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  /* Write a source icon */
  g_file_set_contents (src_icon, "custom icon data", -1, &error);
  g_assert_no_error (error);

  /* Test nuvashalauncher_modpack_install_icon */
  g_assert_true (nuvashalauncher_modpack_install_icon (manager, instance, src_icon, &error));
  g_assert_no_error (error);

  g_assert_true (nuvashalauncher_fs_unlink (zip_path, &error));
  g_assert_no_error (error);
  g_assert_false (g_file_test (zip_path, G_FILE_TEST_EXISTS));

  remove_recursive (dir);
}

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherInstance *instance;
  GError *error;
  NuvashaLauncherTaskScope *scope;
} CancelInstallWait;

static void
on_cancel_install_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  CancelInstallWait *wait = user_data;
  wait->instance = nuvashalauncher_modpack_install_finish (result, &wait->error);
  nuvashalauncher_task_scope_unref (wait->scope);
  wait->scope = NULL;
  g_main_loop_quit (wait->loop);
}

static void
test_install_cancellation_cleans_up (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *target_dir = g_build_filename (dir, "cancelled-inst", NULL);
  g_autofree char *zip_path = g_build_filename (dir, "cancel.mrpack", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data_dir);
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (GCancellable) cancellable = g_cancellable_new ();
  static const char index[] =
    "{"
    "  \"formatVersion\": 1,"
    "  \"game\": \"minecraft\","
    "  \"versionId\": \"1.0\","
    "  \"name\": \"Cancel Pack\","
    "  \"files\": [],"
    "  \"dependencies\": { \"minecraft\": \"1.20.1\" }"
    "}";
  const ZipEntry entries[] = {
    ZIP_FILE ("modrinth.index.json", index),
    ZIP_FILE ("overrides/config/a.txt", "abc")
  };

  zip_write (zip_path, entries, G_N_ELEMENTS (entries));
  pack = load_resolved_pack (zip_path);

  CancelInstallWait wait = { .loop = g_main_loop_new (NULL, FALSE) };
  wait.scope = nuvashalauncher_modpack_install_async (
    pack, manager, "Cancel Pack", target_dir, NULL, NULL,
    on_cancel_install_done, &wait);
  nuvashalauncher_task_scope_follow_cancellable (wait.scope, cancellable);
  g_cancellable_cancel (cancellable);
  g_main_loop_run (wait.loop);

  g_assert_null (wait.instance);
  g_assert_nonnull (wait.error);
  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);

  g_assert_cmpuint (
    g_list_model_get_n_items (
      G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager))),
    ==, 0);
  g_assert_false (g_file_test (target_dir, G_FILE_TEST_EXISTS));

  remove_recursive (dir);
}

typedef struct
{
  GMainLoop *loop;
  char *stage;
  GError *error;
} StageWait;

static void
on_stage_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  StageWait *wait = user_data;
  wait->stage = g_task_propagate_pointer (G_TASK (result), &wait->error);
  g_main_loop_quit (wait->loop);
}

static void
test_update_preserves_instance_data (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (dir, "data", NULL);
  g_autofree char *old_zip = g_build_filename (dir, "old.mrpack", NULL);
  g_autofree char *new_zip = g_build_filename (dir, "new.mrpack", NULL);
  g_autofree char *old_index = pack_index ("Upgrade Pack", "", "\"minecraft\":\"1.20.1\"");
  const char new_index[] =
    "{\"formatVersion\":1,\"game\":\"minecraft\",\"versionId\":\"1.2\","
    "\"name\":\"Upgrade Pack\",\"files\":[],\"dependencies\":{\"minecraft\":\"1.21.1\"}}";
  const ZipEntry old_entries[] = {
    { "modrinth.index.json", old_index, strlen (old_index), AE_IFREG, NULL },
    ZIP_FILE ("overrides/config/managed.cfg", "old config"),
    ZIP_FILE ("overrides/mods/old.jar", "old mod")
  };
  const ZipEntry new_entries[] = {
    ZIP_FILE ("modrinth.index.json", new_index),
    ZIP_FILE ("overrides/config/managed.cfg", "new config"),
    ZIP_FILE ("overrides/mods/new.jar", "new mod")
  };
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data_dir);

  zip_write (old_zip, old_entries, G_N_ELEMENTS (old_entries));
  zip_write (new_zip, new_entries, G_N_ELEMENTS (new_entries));
  g_autoptr (NuvashaLauncherModpack) old = load_resolved_pack (old_zip);
  g_autoptr (NuvashaLauncherInstance) instance =
    install_now (old, manager, "Upgrade Pack", NULL, &error);
  g_assert_no_error (error);

  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *id = g_strdup (nuvashalauncher_instance_get_id (instance));
  g_autofree char *save_dir = g_build_filename (directory, "saves", "My World", NULL);
  g_assert_cmpint (g_mkdir_with_parents (save_dir, 0700), ==, 0);
  g_autofree char *save = g_build_filename (save_dir, "level.dat", NULL);
  g_autofree char *user_mod = g_build_filename (directory, "mods", "custom.jar", NULL);
  g_autofree char *user_config = g_build_filename (directory, "config", "custom.cfg", NULL);
  g_autofree char *managed_config = g_build_filename (directory, "config", "managed.cfg", NULL);
  g_autofree char *removed_mod = g_build_filename (directory, "mods", "old.jar", NULL);
  g_assert_true (g_file_set_contents (save, "my world", -1, &error));
  g_assert_true (g_file_set_contents (user_mod, "my mod", -1, &error));
  g_assert_true (g_file_set_contents (user_config, "my config", -1, &error));
  g_assert_true (g_file_set_contents (managed_config, "edited config", -1, &error));

  g_autoptr (NuvashaLauncherModpack) next = load_resolved_pack (new_zip);
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  g_autofree char *bad_index = pack_index ("Unreachable Pack",
    "{\"path\":\"mods/new.jar\",\"hashes\":{\"sha1\":\"aa\",\"sha512\":\"bb\"},"
    "\"downloads\":[\"https://example.invalid/mod.jar\"]}", "\"minecraft\":\"1.21.1\"");
  g_autoptr (NuvashaLauncherModpack) bad =
    nuvashalauncher_modpack_new_from_json (bad_index, -1, &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_modpack_resolve (bad, &error));
  StageWait failure = { .loop = loop };
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_stage_async (bad, directory, NULL, on_stage_ready, &failure), NULL);
  g_main_loop_run (loop);
  g_assert_null (failure.stage);
  g_assert_error (failure.error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_URL);
  g_clear_error (&failure.error);
  g_assert_true (g_file_test (removed_mod, G_FILE_TEST_IS_REGULAR));
  g_autofree char *after_fail = read_file (managed_config);
  g_assert_cmpstr (after_fail, ==, "edited config");

  StageWait wait = { .loop = loop };
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_modpack_stage_async (next, directory, NULL, on_stage_ready, &wait), NULL);
  g_main_loop_run (loop);
  g_assert_no_error (wait.error);
  g_autofree char *stage = wait.stage;
  g_assert_nonnull (stage);
  g_assert_true (nuvashalauncher_modpack_merge_instance (directory, stage, NULL, &error));
  g_assert_no_error (error);

  g_autofree char *before = read_file (managed_config);
  g_assert_cmpstr (before, ==, "edited config");
  g_assert_true (g_file_test (removed_mod, G_FILE_TEST_IS_REGULAR));

  int lock_fd = nuvashalauncher_instance_lock_directory (instance, &error);
  g_assert_no_error (error);
  g_assert_cmpint (lock_fd, >=, 0);
  g_assert_cmpint (nuvashalauncher_instance_lock_directory (instance, &error), ==, -1);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_BUSY);
  g_clear_error (&error);

  nuvashalauncher_instance_set_updating_modpack (instance, TRUE);
  g_assert_true (nuvashalauncher_modpack_commit_update (
    manager, instance, next, directory, stage, &error));
  nuvashalauncher_instance_set_updating_modpack (instance, FALSE);
  g_assert_true (g_clear_fd (&lock_fd, NULL));
  lock_fd = nuvashalauncher_instance_lock_directory (instance, &error);
  g_assert_cmpint (lock_fd, >=, 0);
  g_assert_true (g_clear_fd (&lock_fd, NULL));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (manager), ==, 1);
  g_assert_cmpstr (nuvashalauncher_instance_get_id (instance), ==, id);
  g_assert_false (g_file_test (removed_mod, G_FILE_TEST_EXISTS));

  g_autofree char *new_mod = g_build_filename (directory, "mods", "new.jar", NULL);
  g_autofree char *new_mod_bytes = read_file (new_mod);
  g_autofree char *managed_config_bytes = read_file (managed_config);
  g_autofree char *user_mod_bytes = read_file (user_mod);
  g_autofree char *user_config_bytes = read_file (user_config);
  g_autofree char *save_bytes = read_file (save);
  g_assert_cmpstr (new_mod_bytes, ==, "new mod");
  g_assert_cmpstr (managed_config_bytes, ==, "new config");
  g_assert_cmpstr (user_mod_bytes, ==, "my mod");
  g_assert_cmpstr (user_config_bytes, ==, "my config");
  g_assert_cmpstr (save_bytes, ==, "my world");

  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  NuvashaLauncherInstance *reloaded = nuvashalauncher_instance_manager_find (manager, id, &error);
  g_assert_no_error (error);
  g_autofree char *minecraft = NULL;
  g_object_get (reloaded, "minecraft-version", &minecraft, NULL);
  g_assert_cmpstr (minecraft, ==, "1.21.1");
  g_autoptr (NuvashaLauncherModpackMetadata) mp =
    nuvashalauncher_modpack_metadata_read (directory);
  g_assert_nonnull (mp);
  g_assert_cmpstr (mp->version_name, ==, "1.2");

  remove_recursive (dir);
}

static void
test_modpack_metadata_roundtrip (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) files = g_ptr_array_new ();
  g_ptr_array_add (files, (gpointer) "mods/zeta.jar");
  g_ptr_array_add (files, (gpointer) "config/alpha.toml");

  NuvashaLauncherModpackMetadata src = {
    .provider = "CurseForge",
    .name = "RLCraft",
    .summary = "Hardcore survival",
    .project_id = "285109",
    .version_id = "4612990",
    .version_name = "v2.9.3",
    .channel = "release",
    .published_usec = 1700000000LL * G_USEC_PER_SEC,
    .archive_sha1 = "deadbeef",
    .archive_murmur2 = 0x12345678u,
    .files = files,
  };
  g_assert_true (nuvashalauncher_modpack_metadata_write (dir, &src, &error));
  g_assert_no_error (error);

  g_autofree char *json_path = g_build_filename (dir, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
  g_autofree char *raw = read_file (json_path);
  g_assert_nonnull (strstr (raw, "\"schema_version\" : 1"));
  g_assert_nonnull (strstr (raw, "\"provider\" : \"CurseForge\""));
  g_assert_nonnull (strstr (raw, "\"published_at\" : \"2023-"));

  g_autoptr (NuvashaLauncherModpackMetadata) dst = nuvashalauncher_modpack_metadata_read (dir);
  g_assert_nonnull (dst);
  g_assert_cmpstr (dst->provider, ==, "CurseForge");
  g_assert_cmpstr (dst->name, ==, "RLCraft");
  g_assert_cmpstr (dst->summary, ==, "Hardcore survival");
  g_assert_cmpstr (dst->project_id, ==, "285109");
  g_assert_cmpstr (dst->version_id, ==, "4612990");
  g_assert_cmpstr (dst->version_name, ==, "v2.9.3");
  g_assert_cmpstr (dst->channel, ==, "release");
  g_assert_cmpint (dst->published_usec, ==, 1700000000LL * G_USEC_PER_SEC);
  g_assert_cmpstr (dst->archive_sha1, ==, "deadbeef");
  g_assert_cmpuint (dst->archive_murmur2, ==, 0x12345678u);
  g_assert_nonnull (dst->files);
  g_assert_cmpuint (dst->files->len, ==, 2);
  /* files[] must be sorted alphabetically on write. */
  g_assert_cmpstr (g_ptr_array_index (dst->files, 0), ==, "config/alpha.toml");
  g_assert_cmpstr (g_ptr_array_index (dst->files, 1), ==, "mods/zeta.jar");

  remove_recursive (dir);
}

#include <utime.h>

static void
test_cleanup_abandoned_staging (void)
{
  g_autofree char *tmp_root = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  const struct {
    const char *name;
    gboolean directory;
    gboolean old;
    gboolean removed;
  } cases[] = {
    { "nuvasha-pack-old123", FALSE, TRUE, TRUE },
    { "nuvasha-pack-new456", FALSE, FALSE, FALSE },
    { "nuvasha-prism-old123", TRUE, TRUE, TRUE },
    { "nuvasha-cfpack-old123", TRUE, TRUE, TRUE },
    { "nuvasha-cfupdate-old123", TRUE, TRUE, TRUE },
    { "nuvasha-cfpack-new456", TRUE, FALSE, FALSE },
    { "other-file.tmp", FALSE, TRUE, FALSE },
  };
  const time_t old = (time_t) (g_get_real_time () / G_USEC_PER_SEC - 7200);
  const struct utimbuf old_times = { .actime = old, .modtime = old };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *path = g_build_filename (tmp_root, cases[i].name, NULL);
      if (cases[i].directory)
        g_assert_cmpint (g_mkdir_with_parents (path, 0700), ==, 0);
      g_autofree char *file = cases[i].directory ? g_build_filename (path, "nested.txt", NULL)
                                                : g_strdup (path);
      g_assert_true (g_file_set_contents (file, "data", -1, &error));
      g_assert_no_error (error);
      if (cases[i].old)
        g_assert_cmpint (utime (path, &old_times), ==, 0);
    }

  guint removed = nuvashalauncher_modpack_cleanup_abandoned_staging_in_dir (tmp_root, 3600);
  g_assert_cmpuint (removed, ==, 4);
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *path = g_build_filename (tmp_root, cases[i].name, NULL);
      g_assert_cmpint (g_file_test (path, G_FILE_TEST_EXISTS), ==, !cases[i].removed);
    }

  remove_recursive (tmp_root);
}

static void
test_update_protects_personal_files (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (root, "instance", NULL);
  g_autofree char *stage_dir = g_build_filename (root, "stage", NULL);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir_with_parents (inst_dir, 0700), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (stage_dir, 0700), ==, 0);

  /* Old pack inventory claimed options.txt and config/pack.cfg. */
  g_autoptr (GPtrArray) old_files = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (old_files, g_strdup ("options.txt"));
  g_ptr_array_add (old_files, g_strdup ("config/pack.cfg"));
  NuvashaLauncherModpackMetadata meta = {
    .provider = (char *) "Modrinth",
    .name = (char *) "Pack",
    .version_name = (char *) "1.0",
    .files = old_files,
  };
  g_assert_true (nuvashalauncher_modpack_metadata_write (inst_dir, &meta, &error));
  g_assert_no_error (error);

  /* Player's personal files + edited pack config in existing instance. */
  g_autofree char *inst_opts = g_build_filename (inst_dir, "options.txt", NULL);
  g_autofree char *inst_servers = g_build_filename (inst_dir, "servers.dat", NULL);
  g_autofree char *inst_save_dir = g_build_filename (inst_dir, "saves", "MyWorld", NULL);
  g_autofree char *inst_save = g_build_filename (inst_save_dir, "level.dat", NULL);
  g_autofree char *inst_cfg_dir = g_build_filename (inst_dir, "config", NULL);
  g_autofree char *inst_cfg = g_build_filename (inst_cfg_dir, "pack.cfg", NULL);
  g_assert_cmpint (g_mkdir_with_parents (inst_save_dir, 0700), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (inst_cfg_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (inst_opts, "player-keybinds", -1, NULL));
  g_assert_true (g_file_set_contents (inst_servers, "player-servers", -1, NULL));
  g_assert_true (g_file_set_contents (inst_save, "player-world-data", -1, NULL));
  g_assert_true (g_file_set_contents (inst_cfg, "old-pack-cfg", -1, NULL));

  /* New pack stage ships colliding files at all of those paths. */
  g_autofree char *stage_opts = g_build_filename (stage_dir, "options.txt", NULL);
  g_autofree char *stage_servers = g_build_filename (stage_dir, "servers.dat", NULL);
  g_autofree char *stage_save_dir = g_build_filename (stage_dir, "saves", "MyWorld", NULL);
  g_autofree char *stage_save = g_build_filename (stage_save_dir, "level.dat", NULL);
  g_autofree char *stage_cfg_dir = g_build_filename (stage_dir, "config", NULL);
  g_autofree char *stage_cfg = g_build_filename (stage_cfg_dir, "pack.cfg", NULL);
  g_assert_cmpint (g_mkdir_with_parents (stage_save_dir, 0700), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (stage_cfg_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (stage_opts, "pack-default-options", -1, NULL));
  g_assert_true (g_file_set_contents (stage_servers, "pack-default-servers", -1, NULL));
  g_assert_true (g_file_set_contents (stage_save, "pack-default-world", -1, NULL));
  g_assert_true (g_file_set_contents (stage_cfg, "new-pack-cfg", -1, NULL));

  g_autofree char *inst_extra = g_build_filename (inst_cfg_dir, "user-extra.cfg", NULL);
  g_autofree char *stage_extra = g_build_filename (stage_cfg_dir, "user-extra.cfg", NULL);
  g_assert_true (g_file_set_contents (inst_extra, "user-version", -1, NULL));
  g_assert_true (g_file_set_contents (stage_extra, "pack-version", -1, NULL));

  g_autoptr (GPtrArray) collisions =
    nuvashalauncher_modpack_list_collisions (inst_dir, stage_dir, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (collisions);
  g_assert_cmpuint (collisions->len, ==, 1);
  g_assert_cmpstr (g_ptr_array_index (collisions, 0), ==, "config/user-extra.cfg");

  g_assert_true (nuvashalauncher_modpack_merge_instance (inst_dir, stage_dir, NULL, &error));
  g_assert_no_error (error);

  g_autofree char *merged_opts = read_file (stage_opts);
  g_autofree char *merged_servers = read_file (stage_servers);
  g_autofree char *merged_save = read_file (stage_save);
  g_autofree char *merged_cfg = read_file (stage_cfg);
  g_assert_cmpstr (merged_opts, ==, "player-keybinds");
  g_assert_cmpstr (merged_servers, ==, "player-servers");
  g_assert_cmpstr (merged_save, ==, "player-world-data");
  g_assert_cmpstr (merged_cfg, ==, "new-pack-cfg");

  remove_recursive (root);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/modpack/install/reservations", test_download_reservations);
  g_test_add_func ("/modpack/install/mirror-retry", test_mirror_retry);
  g_test_add_func ("/modpack/install-offline", test_install_offline);
  g_test_add_func ("/modpack/install-rollback", test_install_rolls_back);
  g_test_add_func ("/modpack/install-existing", test_install_leaves_user_data);
  g_test_add_func ("/modpack/install-unresolved", test_install_needs_resolve);
  g_test_add_func ("/modpack/install-invalid-args", test_install_invalid_arguments);
  g_test_add_func ("/modpack/install-content-types", test_install_with_content_types);
  g_test_add_func ("/modpack/install-icon-and-remove", test_install_icon_and_remove_archive);
  g_test_add_func ("/modpack/install-cancel", test_install_cancellation_cleans_up);
  g_test_add_func ("/modpack/update-preserves-instance-data", test_update_preserves_instance_data);
  g_test_add_func ("/modpack/update-protects-personal-files", test_update_protects_personal_files);
  g_test_add_func ("/modpack/metadata-roundtrip", test_modpack_metadata_roundtrip);
  g_test_add_func ("/modpack/cleanup-abandoned-staging", test_cleanup_abandoned_staging);
  return g_test_run ();
}
