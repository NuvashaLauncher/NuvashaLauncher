#include "test-modpack-common.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include "content/content-index.h"
#include "test-common.h"

static void
record_progress (guint64 done, guint64 total, const char *detail, gpointer data)
{
  guint64 *last = data;
  g_assert_cmpuint (done, >=, *last);
  g_assert_cmpuint (done, <=, total);
  g_assert_nonnull (detail);
  *last = done;
}

static void
test_export_import_round_trip (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *source_data = g_build_filename (root, "source-data", NULL);
  g_autofree char *target_data = g_build_filename (root, "target-data", NULL);
  g_autofree char *source_dir = g_build_filename (root, "source-instance", NULL);
  g_autofree char *icon_source = g_build_filename (root, "source-icon.jpg", NULL);
  g_autofree char *archive = g_build_filename (root, "round-trip.mrpack", NULL);
  g_autofree char *override = g_build_filename (source_dir, "config", "test.txt", NULL);
  g_autofree char *log = g_build_filename (source_dir, "logs", "latest.log", NULL);
  g_autofree char *index =
    g_build_filename (source_dir, "mods", ".index.json", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) source_manager = manager_new (source_data);
  g_autoptr (NuvashaLauncherInstanceManager) target_manager = manager_new (target_data);
  g_autoptr (NuvashaLauncherInstance) source = NULL;
  g_autoptr (NuvashaLauncherModpack) pack = NULL;
  g_autoptr (NuvashaLauncherInstance) imported = NULL;
  g_autofree char *imported_dir = NULL;
  g_autofree char *imported_icon = NULL;
  g_autofree char *imported_name = NULL;
  g_autofree char *imported_version = NULL;
  g_autofree char *imported_summary = NULL;
  g_autofree char *override_bytes = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

  source = nuvashalauncher_instance_manager_create (source_manager, "Round Trip",
                                        source_dir, "1.20.1", NUVASHALAUNCHER_LOADER_VANILLA,
                                        NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (source);
  g_autoptr (GdkPixbuf) artwork = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 32, 32);
  gdk_pixbuf_fill (artwork, 0x559966ff);
  g_assert_true (gdk_pixbuf_save (artwork, icon_source, "jpeg", &error, NULL));
  g_autofree char *old_icon = g_build_filename (source_dir, "icon.jpg", NULL);
  g_assert_true (g_file_set_contents (old_icon, "stale icon", -1, &error));
  g_assert_no_error (error);
  {
    g_autofree char *override_dir = g_path_get_dirname (override);

    g_assert_cmpint (g_mkdir_with_parents (override_dir, 0755), ==, 0);
  }
  g_assert_true (g_file_set_contents (override, "override bytes", -1, &error));
  g_assert_no_error (error);
  {
    g_autofree char *log_dir = g_path_get_dirname (log);

    g_assert_cmpint (g_mkdir_with_parents (log_dir, 0755), ==, 0);
  }
  g_assert_true (g_file_set_contents (log, "transient bytes", -1, &error));
  g_assert_no_error (error);
  {
    g_autofree char *index_dir = g_path_get_dirname (index);

    g_assert_cmpint (g_mkdir_with_parents (index_dir, 0755), ==, 0);
  }
  g_assert_true (g_file_set_contents (index, "internal index", -1, &error));
  g_assert_no_error (error);
  g_object_set (source, "icon", icon_source, NULL);
  {
    NuvashaLauncherModpackMetadata src_meta = {
      .provider = "Modrinth",
      .summary = "Round-trip metadata",
    };
    g_assert_true (nuvashalauncher_modpack_metadata_write (source_dir, &src_meta, &error));
    g_assert_no_error (error);
  }
  g_assert_true (nuvashalauncher_instance_manager_save (source_manager, &error));
  g_assert_no_error (error);

  AsyncWait wait = { 0 };
  guint64 progress = 0;
  wait.operation = nuvashalauncher_modpack_export_async (
    source, archive, NULL, NULL, NULL, FALSE, record_progress, &progress, export_done, &wait);
  async_wait_run (&wait);
  g_assert_no_error (wait.error);
  g_assert_true (wait.value);
  g_assert_cmpuint (progress, >, 0);
  g_assert_true (g_file_test (archive, G_FILE_TEST_IS_REGULAR));

  {
    struct archive *reader = archive_read_new ();
    struct archive_entry *entry = NULL;
    guint icon_entries = 0;

    g_assert_cmpint (archive_read_support_format_zip (reader), ==, ARCHIVE_OK);
    g_assert_cmpint (archive_read_open_filename (reader, archive, 10240), ==,
                     ARCHIVE_OK);
    while (archive_read_next_header (reader, &entry) == ARCHIVE_OK)
      {
        const char *name = archive_entry_pathname (entry);
        g_assert_cmpstr (name, !=, "overrides/icon.jpg");
        if (g_str_equal (name, "overrides/icon.png"))
          icon_entries++;
      }
    g_assert_cmpint (archive_read_free (reader), ==, ARCHIVE_OK);
    g_assert_cmpuint (icon_entries, ==, 1);
  }

  pack = nuvashalauncher_modpack_new_from_zip (archive, &error);
  g_assert_no_error (error);
  g_assert_nonnull (pack);
  g_assert_true (nuvashalauncher_modpack_resolve (pack, &error));
  g_assert_no_error (error);
  g_assert_cmpint (pack->loader, ==, NUVASHALAUNCHER_LOADER_VANILLA);

  imported = install_now (pack, target_manager, pack->name, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (imported);
  g_object_get (imported, "loader", &loader, "directory", &imported_dir,
                "icon", &imported_icon, "name", &imported_name,
                "minecraft-version", &imported_version, NULL);
  g_assert_cmpint (loader, ==, NUVASHALAUNCHER_LOADER_VANILLA);
  g_assert_cmpstr (imported_name, ==, "Round Trip");
  g_assert_cmpstr (imported_version, ==, "1.20.1");
  {
    g_autoptr (NuvashaLauncherModpackMetadata) imp_meta =
      nuvashalauncher_modpack_metadata_read (imported_dir);
    g_assert_nonnull (imp_meta);
    g_assert_cmpstr (imp_meta->summary, ==, "Round-trip metadata");
  }
  (void) imported_summary;
  g_assert_nonnull (imported_icon);
  int width, height;
  GdkPixbufFormat *format = gdk_pixbuf_get_file_info (imported_icon, &width, &height);
  g_assert_nonnull (format);
  g_autofree char *format_name = gdk_pixbuf_format_get_name (format);
  g_assert_cmpstr (format_name, ==, "png");
  g_assert_cmpint (width, ==, 32);
  g_assert_cmpint (height, ==, 32);

  {
    g_autofree char *imported_override =
      g_build_filename (imported_dir, "config", "test.txt", NULL);
    override_bytes = read_file (imported_override);
  }
  g_assert_cmpstr (override_bytes, ==, "override bytes");
  {
    g_autofree char *imported_log =
      g_build_filename (imported_dir, "logs", "latest.log", NULL);
    g_autofree char *imported_index =
      g_build_filename (imported_dir, "mods", ".index.json", NULL);

    g_assert_false (g_file_test (imported_log, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (imported_index, G_FILE_TEST_EXISTS));
  }

  remove_recursive (root);
  g_print ("ok - export and import preserve loader, icon and overrides\n");
}

static void
test_export_fabric_manifest (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *data = g_build_filename (root, "data", NULL);
  g_autofree char *directory = g_build_filename (root, "instance", NULL);
  g_autofree char *archive = g_build_filename (root, "fabric.mrpack", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data);
  g_autoptr (NuvashaLauncherInstance) instance = nuvashalauncher_instance_manager_create (
    manager, "Fabric Export", directory, "1.20.1", NUVASHALAUNCHER_LOADER_FABRIC,
    "0.15.11", &error);

  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_assert_true (export_now (instance, archive, FALSE, &error));
  g_assert_no_error (error);
  g_autoptr (NuvashaLauncherModpack) pack = nuvashalauncher_modpack_new_from_zip (archive, &error);
  g_assert_no_error (error);
  g_assert_nonnull (pack);
  g_assert_true (nuvashalauncher_modpack_resolve (pack, &error));
  g_assert_no_error (error);
  g_assert_cmpint (pack->loader, ==, NUVASHALAUNCHER_LOADER_FABRIC);
  g_assert_nonnull (strstr (pack->loader_version, "0.15.11"));
  remove_recursive (root);
}

static void
write_nested_file (const char *base, const char *rel, const char *content)
{
  g_autofree char *path = g_build_filename (base, rel, NULL);
  g_autofree char *parent = g_path_get_dirname (path);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir_with_parents (parent, 0755), ==, 0);
  g_assert_true (g_file_set_contents (path, content, -1, &error));
  g_assert_no_error (error);
}

static void
test_export_atomic_failure_and_exclusions (void)
{
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (root, "data", NULL);
  g_autofree char *inst_dir = g_build_filename (root, "inst", NULL);
  g_autofree char *bad_dest = g_build_filename (root, "missing-dir", "out.mrpack", NULL);
  g_autofree char *good_dest = g_build_filename (root, "out.mrpack", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data_dir);
  g_autoptr (NuvashaLauncherInstance) inst = NULL;

  inst = nuvashalauncher_instance_manager_create (
    manager, "ExportCheck", inst_dir, "1.21.1",
    NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (inst);

  write_nested_file (inst_dir, "mods/keep.jar", "mod-data");
  g_autofree char *sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "old-data", -1);
  g_autofree char *sha512 = g_compute_checksum_for_string (G_CHECKSUM_SHA512, "old-data", -1);
  g_autofree char *indexed_file = g_build_filename (inst_dir, "mods", "keep.jar", NULL);
  GStatBuf info;
  g_assert_cmpint (g_stat (indexed_file, &info), ==, 0);
  gint64 mtime = (gint64) info.st_mtime * G_USEC_PER_SEC + info.st_mtim.tv_nsec / 1000;
  g_autofree char *indexed = g_strdup_printf (
    "{\"schema_version\":1,\"entries\":{\"keep.jar\":{"
    "\"filename\":\"keep.jar\",\"size\":8,\"mtime_usec\":%" G_GINT64_FORMAT
    ",\"hash\":\"%s\",\"hash512\":\"%s\","
    "\"download_url\":\"https://cdn.modrinth.com/data/example/versions/example/keep.jar\"}}}",
    mtime, sha1, sha512);
  write_nested_file (inst_dir, "mods/.index.json", indexed);
  g_autoptr (GPtrArray) entries = nuvashalauncher_content_index_load_sync (
    inst_dir, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (entries->len, ==, 1);
  write_nested_file (inst_dir, "screenshots/shot.png", "png-data");
  write_nested_file (inst_dir, "crash-reports/crash-1.txt", "crash-data");
  write_nested_file (inst_dir, "servers.dat", "private");
  write_nested_file (inst_dir, "servers.dat_old", "backup");
  write_nested_file (inst_dir, "config/servers.dat", "nested");
  write_nested_file (inst_dir, "mods/.index.json.corrupt", "metadata");
  write_nested_file (inst_dir, "logs/latest.log", "log-data");
  write_nested_file (inst_dir, "cache/tmp.bin", "cache-data");

  /* Exporting to a nonexistent parent directory must fail cleanly without leaving artifacts. */
  g_assert_false (export_now (inst, bad_dest, FALSE, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_false (g_file_test (bad_dest, G_FILE_TEST_EXISTS));

  const char *transient[] = {
    "overrides/servers.dat", "overrides/servers.dat_old", "overrides/screenshots/shot.png",
    "overrides/crash-reports/crash-1.txt", "overrides/logs/latest.log", "overrides/cache/tmp.bin"
  };
  for (guint pass = 0; pass < 2; pass++)
    {
      gboolean include_transient = pass == 1;
      g_assert_true (export_now (inst, good_dest, include_transient, &error));
      g_assert_no_error (error);
      g_assert_true (g_file_test (good_dest, G_FILE_TEST_IS_REGULAR));

      struct archive *reader = archive_read_new ();
      struct archive_entry *entry = NULL;
      gboolean saw_mod = FALSE;
      gboolean saw_nested = FALSE;
      gboolean found[G_N_ELEMENTS (transient)] = { FALSE };

      g_assert_cmpint (archive_read_support_format_zip (reader), ==, ARCHIVE_OK);
      g_assert_cmpint (archive_read_open_filename (reader, good_dest, 10240), ==, ARCHIVE_OK);
      while (archive_read_next_header (reader, &entry) == ARCHIVE_OK)
        {
          const char *name = archive_entry_pathname (entry);
          if (g_str_equal (name, "overrides/mods/keep.jar"))
            saw_mod = TRUE;
          if (g_str_equal (name, "overrides/config/servers.dat"))
            saw_nested = TRUE;
          g_assert_false (g_str_has_suffix (name, "/.index.json.corrupt"));
          for (guint i = 0; i < G_N_ELEMENTS (transient); i++)
            if (g_str_equal (name, transient[i]))
              found[i] = TRUE;
        }
      g_assert_cmpint (archive_read_free (reader), ==, ARCHIVE_OK);
      g_assert_true (saw_mod);
      g_assert_true (saw_nested);
      for (guint i = 0; i < G_N_ELEMENTS (transient); i++)
        g_assert_cmpint (found[i], ==, include_transient);
    }

  remove_recursive (root);
  g_print ("ok - export failure is atomic and excludes transient directories\n");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  test_install_broadway_log_filter ();
  g_test_add_func ("/modpack/export-import-round-trip", test_export_import_round_trip);
  g_test_add_func ("/modpack/export-fabric-manifest", test_export_fabric_manifest);
  g_test_add_func ("/modpack/export-exclusions-and-failure",
                   test_export_atomic_failure_and_exclusions);
  return g_test_run ();
}
