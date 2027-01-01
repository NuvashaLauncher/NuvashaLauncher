#include "test-instance-manager-common.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include "instance/instance-manager-private.h"

static void
test_create_and_persist (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);
  g_assert_nonnull (nuvashalauncher_instance_manager_get_instances (manager));
  g_assert_cmpuint (manager_count (manager), ==, 0);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Pack One", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_FABRIC, "0.16.9", &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_assert_cmpuint (manager_count (manager), ==, 1);

   /* The default directory lives below <data>/instances/ and matches the
   * sanitized instance name. */
   g_autofree char *directory = prop_string (instance, "directory");
   g_autofree char *directory_name = g_path_get_basename (directory);
   g_autofree char *instances_root =
     g_build_filename (data_dir, "instances", NULL);
   g_assert_true (g_str_has_prefix (directory, instances_root));
   g_assert_cmpstr (directory_name, ==, "Pack One");
  g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));

  /* The per-instance metadata file carries schema_version 1 and omits directory. */
  g_autofree char *metadata_path =
    g_build_filename (directory, "instance.json", NULL);
  g_assert_true (g_file_test (metadata_path, G_FILE_TEST_EXISTS));

  g_autofree char *text = read_file (metadata_path);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_assert_true (json_parser_load_from_data (parser, text, -1, &error));
  g_assert_no_error (error);

  JsonNode *root = json_parser_get_root (parser);
  g_assert_true (JSON_NODE_HOLDS_OBJECT (root));

  JsonObject *object = json_node_get_object (root);
  JsonNode *version = json_object_get_member (object, "schema_version");
  g_assert_nonnull (version);
  g_assert_cmpint (json_node_get_value_type (version), ==, G_TYPE_INT64);
  g_assert_cmpint (json_node_get_int (version), ==, 1);
  g_assert_false (json_object_has_member (object, "directory"));

  /* A fresh manager reads the same instance back. */
  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 1);

  g_autoptr (NuvashaLauncherInstance) loaded =
    g_list_model_get_item (
      G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (fresh)), 0);
  g_assert_cmpstr (nuvashalauncher_instance_get_id (loaded), ==,
                   nuvashalauncher_instance_get_id (instance));

  g_autofree char *loaded_name = prop_string (loaded, "name");
  g_autofree char *loaded_version = prop_string (loaded, "minecraft-version");
  g_autofree char *loaded_loader_version =
    prop_string (loaded, "loader-version");
  g_autofree char *loaded_directory = prop_string (loaded, "directory");

  g_assert_cmpstr (loaded_name, ==, "Pack One");
  g_assert_cmpstr (loaded_version, ==, "1.21.1");
  g_assert_cmpstr (loaded_loader_version, ==, "0.16.9");
  g_assert_cmpstr (loaded_directory, ==, directory);

  g_assert_true (nuvashalauncher_instance_manager_get_by_id (
    fresh, nuvashalauncher_instance_get_id (instance)) == loaded);

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - create and persistence\n");
}


static void
test_create_explicit_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *chosen = g_build_filename (data_dir, "chosen", NULL);
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Chosen", chosen, "1.20.4",
                                 NUVASHALAUNCHER_LOADER_QUILT, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_assert_cmpstr (directory, ==, chosen);
  g_assert_true (g_file_test (chosen, G_FILE_TEST_IS_DIR));

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - explicit directory\n");
}


static void
test_create_sanitized_name (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  /* A name that cannot be used as a directory component is rejected rather
   * than silently changed. */
  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "../../evil", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (instance);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_assert_cmpstr (error->message, ==,
                   "Instances cannot contain / in their name");
  g_clear_error (&error);
  remove_recursive (data_dir);

  g_print ("ok - unusable instance names are refused\n");
}


static void
test_create_unicode_names (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (GError) error = NULL;
  g_autoptr (GString) name = g_string_new (NULL);
  for (guint i = 0; i < 64; i++)
    g_string_append (name, "界");

  for (guint i = 0; i < 2; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        nuvashalauncher_instance_manager_create (manager, name->str, NULL, "1.21.1",
                                                NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
      g_assert_no_error (error);
      g_assert_nonnull (instance);
      g_autofree char *display = prop_string (instance, "name");
      g_autofree char *directory = prop_string (instance, "directory");
      g_assert_cmpint (g_utf8_strlen (display, -1), ==, 64);
      if (i == 0)
        g_assert_cmpstr (display, ==, name->str);
      else
        g_assert_true (g_str_has_suffix (display, " 1"));
      g_assert_true (g_utf8_validate (directory, -1, NULL));
      g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));
    }

  g_string_append (name, "界");
  g_assert_null (nuvashalauncher_instance_manager_create (
    manager, name->str, NULL, "1.21.1", NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  remove_recursive (data_dir);
}

static void
test_create_duplicate_names (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *first =
    nuvashalauncher_instance_manager_create (manager, "test", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (first);

  NuvashaLauncherInstance *second =
    nuvashalauncher_instance_manager_create (manager, "test", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (second);

  NuvashaLauncherInstance *third =
    nuvashalauncher_instance_manager_create (manager, "test", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (third);

  g_autofree char *first_name = prop_string (first, "name");
  g_autofree char *second_name = prop_string (second, "name");
  g_autofree char *third_name = prop_string (third, "name");
  g_autofree char *first_directory = prop_string (first, "directory");
  g_autofree char *second_directory = prop_string (second, "directory");
  g_autofree char *third_directory = prop_string (third, "directory");
  g_autofree char *first_leaf = g_path_get_basename (first_directory);
  g_autofree char *second_leaf = g_path_get_basename (second_directory);
  g_autofree char *third_leaf = g_path_get_basename (third_directory);

  g_assert_cmpstr (first_name, ==, "test");
   g_assert_cmpstr (second_name, ==, "test 1");
   g_assert_cmpstr (third_name, ==, "test 2");
  g_assert_cmpstr (first_leaf, ==, first_name);
  g_assert_cmpstr (second_leaf, ==, second_name);
  g_assert_cmpstr (third_leaf, ==, third_name);

  g_object_unref (first);
  g_object_unref (second);
  g_object_unref (third);
  remove_recursive (data_dir);

  g_print ("ok - duplicate names get numeric suffixes\n");
}


static void
test_path_validation (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *first = create_test_instance (manager, "One");

  g_autofree char *first_directory = prop_string (first, "directory");

  /* A relative path is refused. */
  g_autoptr (NuvashaLauncherInstance) relative =
    nuvashalauncher_instance_manager_create (manager, "Two", "relative/path", "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (relative);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  /* A path with ".." inside is refused and never created. */
  g_autofree char *escape =
    g_build_filename (data_dir, "instances", "..", "escape", NULL);
  g_autoptr (NuvashaLauncherInstance) escaping =
    nuvashalauncher_instance_manager_create (manager, "Three", escape, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (escaping);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  g_autofree char *escape_canonical = g_canonicalize_filename (escape, NULL);
  g_assert_false (g_file_test (escape_canonical, G_FILE_TEST_EXISTS));

  /* The filesystem root is refused. */
  g_autoptr (NuvashaLauncherInstance) root =
    nuvashalauncher_instance_manager_create (manager, "Four", G_DIR_SEPARATOR_S, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (root);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  /* The directory of an existing instance is refused. */
  g_autoptr (NuvashaLauncherInstance) same =
    nuvashalauncher_instance_manager_create (manager, "Five", first_directory, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (same);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE);
  g_clear_error (&error);

  /* A directory containing an existing instance is refused. */
  g_autofree char *parent = g_path_get_dirname (first_directory);
  g_autoptr (NuvashaLauncherInstance) containing =
    nuvashalauncher_instance_manager_create (manager, "Six", parent, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (containing);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  /* A directory inside an existing instance is refused too. */
  g_autofree char *inside =
    g_build_filename (first_directory, "nested", NULL);
  g_autoptr (NuvashaLauncherInstance) nested =
    nuvashalauncher_instance_manager_create (manager, "Seven", inside, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_null (nested);
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);
  g_assert_false (g_file_test (inside, G_FILE_TEST_EXISTS));

  /* None of the refused paths changed the list. */
  g_assert_cmpuint (manager_count (manager), ==, 1);

  g_object_unref (first);
  remove_recursive (data_dir);

  g_print ("ok - path validation\n");
}


static void
test_load_missing_file (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  /* First run: no file at all is a success with an empty list. */
  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (manager), ==, 0);

  remove_recursive (data_dir);

  g_print ("ok - missing metadata file\n");
}


static void
test_load_removes_missing_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Removed", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_autofree char *directory = prop_string (instance, "directory");
  g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));

  remove_recursive (directory);

  g_autoptr (NuvashaLauncherInstanceManager) fresh =
    nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 0);

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - missing instance directories are removed\n");
}

static void
assert_quarantined_file (const char *file_path, const char *original_text)
{
  g_autofree char *corrupt_path = g_strconcat (file_path, ".corrupt", NULL);

  /* The unreadable file is kept, never deleted, and the real file is
   * gone so the next start starts clean. */
  g_assert_false (g_file_test (file_path, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (corrupt_path, G_FILE_TEST_EXISTS));

  g_autofree char *kept = read_file (corrupt_path);
  g_assert_cmpstr (kept, ==, original_text);
}


static void
test_registry_removal_failure (void)
{
  g_autofree char *dir = make_tmp_dir ();
  g_autofree char *path = g_build_filename (dir, "external-instances.json", NULL);
  g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (dir);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir (path, 0700), ==, 0);
  g_assert_false (nuvashalauncher_instance_manager_save (manager, &error));
  g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_ISDIR);
  g_clear_error (&error);
  g_assert_cmpint (g_rmdir (path), ==, 0);
  g_assert_true (nuvashalauncher_instance_manager_save (manager, &error));
  g_assert_no_error (error);
  remove_recursive (dir);
}

static void
test_invalid_external_registry (void)
{
  const char *invalid[] = {
    "{", "[]", "{\"schema_version\":\"1\",\"directories\":[]}",
    "{\"schema_version\":1,\"directories\":false}"
  };
  for (guint i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autofree char *dir = make_tmp_dir ();
      g_autofree char *path = g_build_filename (dir, "external-instances.json", NULL);
      write_file (path, invalid[i]);
      g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (dir);
      g_autoptr (GError) error = NULL;
      g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
      g_assert_no_error (error);
      g_assert_cmpuint (manager_count (manager), ==, 0);
      assert_quarantined_file (path, invalid[i]);
      remove_recursive (dir);
    }

  /* Unsupported external-instances.json schema_version must stay intact even after saving. */
  {
    g_autofree char *dir = make_tmp_dir ();
    g_autofree char *path = g_build_filename (dir, "external-instances.json", NULL);
    g_autofree char *corrupt_path = g_strconcat (path, ".corrupt", NULL);
    const char *future = "{\"schema_version\":99,\"directories\":[\"/tmp/future\"]}";
    write_file (path, future);

    g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (dir);
    g_autoptr (GError) error = NULL;
    g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
    g_assert_no_error (error);
    g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (corrupt_path, G_FILE_TEST_EXISTS));

    g_autoptr (NuvashaLauncherInstance) created =
      nuvashalauncher_instance_manager_create (manager, "Local", NULL, "1.21.1",
                                               NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
    g_assert_no_error (error);
    g_assert_nonnull (created);
    g_autofree char *kept = read_file (path);
    g_assert_cmpstr (kept, ==, future);
    remove_recursive (dir);
  }
}

static void
test_corrupt_file (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (data_dir, "instances", "CorruptPack", NULL);
  g_autofree char *metadata_path = g_build_filename (inst_dir, "instance.json", NULL);
  const char *garbage = "this is { not json";
  g_mkdir_with_parents (inst_dir, 0755);
  write_file (metadata_path, garbage);

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);

  g_assert_cmpuint (manager_count (manager), ==, 0);
  assert_quarantined_file (metadata_path, garbage);

  remove_recursive (data_dir);

  g_print ("ok - corrupt per-instance metadata is quarantined\n");
}

static void
review_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  GAsyncResult **completed = data;
  *completed = g_object_ref (result);
}

static void
test_corrupt_recovers_from_backup (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (NuvashaLauncherInstance) inst =
    nuvashalauncher_instance_manager_create (manager, "BackupTest", NULL, "1.21.4",
                                             NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (inst);
  /* Second save produces instance.json.bak from the first valid file. */
  g_assert_true (nuvashalauncher_instance_manager_save (manager, &error));
  g_assert_no_error (error);

  g_autofree char *inst_dir = NULL;
  g_object_get (inst, "directory", &inst_dir, NULL);
  g_autofree char *meta_path = g_build_filename (inst_dir, "instance.json", NULL);
  g_autofree char *bak_path = g_strconcat (meta_path, ".bak", NULL);
  g_autofree char *corrupt_path = g_strconcat (meta_path, ".corrupt", NULL);
  g_assert_true (g_file_test (bak_path, G_FILE_TEST_IS_REGULAR));

  /* Corrupt instance.json and reload: must quarantine .corrupt and recover from .bak. */
  write_file (meta_path, "{corrupt json");
  g_autoptr (GAsyncResult) review = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) preview = nuvashalauncher_instance_manager_new (data_dir);
  nuvashalauncher_instance_manager_load_review_async (preview, review_ready, &review);
  while (!review)
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (nuvashalauncher_instance_manager_load_finish (preview, review, &error));
  g_assert_nonnull (strstr (nuvashalauncher_instance_manager_recovery_offer (review), meta_path));
  g_autofree char *damaged = read_file (meta_path);
  g_assert_cmpstr (damaged, ==, "{corrupt json");
  g_assert_false (g_file_test (corrupt_path, G_FILE_TEST_EXISTS));
  g_autoptr (NuvashaLauncherInstanceManager) reloaded =
    nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (reloaded, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (reloaded), ==, 1);
  g_assert_true (g_file_test (corrupt_path, G_FILE_TEST_IS_REGULAR));
  g_assert_true (g_file_test (meta_path, G_FILE_TEST_IS_REGULAR));

  remove_recursive (data_dir);
  g_print ("ok - corrupt instance.json recovers from .bak while keeping .corrupt\n");
}


static void
assert_invalid_metadata_quarantined (const char *name, const char *text)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (data_dir, "instances", name, NULL);
  g_autofree char *metadata_path = g_build_filename (inst_dir, "instance.json", NULL);
  g_mkdir_with_parents (inst_dir, 0755);
  write_file (metadata_path, text);

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);

  g_assert_cmpuint (manager_count (manager), ==, 0);
  assert_quarantined_file (metadata_path, text);

  remove_recursive (data_dir);
}

static void
test_missing_field_file (void)
{
  const char *text =
    "{\"schema_version\": 1,"
    "\"id\": \"11111111-2222-3333-4444-555555555555\","
    "\"name\": \"Broken\"}";
  assert_invalid_metadata_quarantined ("Broken", text);
  g_print ("ok - instance with missing fields\n");
}


static void
test_version_mismatch (void)
{
  const char *text =
    "{\"schema_version\": 99,"
    "\"id\": \"11111111-2222-3333-4444-555555555555\","
    "\"name\": \"BadVersion\","
    "\"minecraft_version\": \"1.21.1\","
    "\"loader\": \"vanilla\"}";
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (data_dir, "instances", "BadVersion", NULL);
  g_autofree char *metadata_path = g_build_filename (inst_dir, "instance.json", NULL);
  g_autofree char *corrupt_path = g_strconcat (metadata_path, ".corrupt", NULL);
  g_mkdir_with_parents (inst_dir, 0755);
  write_file (metadata_path, text);

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (manager), ==, 0);
  g_assert_true (g_file_test (metadata_path, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (corrupt_path, G_FILE_TEST_EXISTS));
  g_autofree char *kept = read_file (metadata_path);
  g_assert_cmpstr (kept, ==, text);

  remove_recursive (data_dir);
  g_print ("ok - unsupported metadata schema_version stays intact\n");
}

static void
test_duplicate_metadata_entries_are_quarantined (void)
{
  const char *ids[] = {
    "{\"schema_version\":1,\"id\":\"11111111-2222-3333-4444-555555555555\",\"name\":\"One\","
    "\"minecraft_version\":\"1.21.1\",\"loader\":\"vanilla\"}",
    "{\"schema_version\":1,\"id\":\"11111111-2222-3333-4444-555555555555\",\"name\":\"Two\","
    "\"minecraft_version\":\"1.21.1\",\"loader\":\"vanilla\"}"
  };
  const char *names[] = {
    "{\"schema_version\":1,\"id\":\"11111111-2222-3333-4444-555555555555\",\"name\":\"Pack\","
    "\"minecraft_version\":\"1.21.1\",\"loader\":\"vanilla\"}",
    "{\"schema_version\":1,\"id\":\"66666666-7777-8888-9999-000000000000\",\"name\":\" pack \","
    "\"minecraft_version\":\"1.21.1\",\"loader\":\"vanilla\"}"
  };

  for (guint case_index = 0; case_index < 2; case_index++)
    {
      g_autofree char *data_dir = make_tmp_dir ();
      g_autofree char *dir_a = g_build_filename (data_dir, "instances", "A", NULL);
      g_autofree char *dir_b = g_build_filename (data_dir, "instances", "B", NULL);
      g_autofree char *meta_a = g_build_filename (dir_a, "instance.json", NULL);
      g_autofree char *meta_b = g_build_filename (dir_b, "instance.json", NULL);
      g_autoptr (GError) error = NULL;
      g_autoptr (NuvashaLauncherInstanceManager) manager =
        nuvashalauncher_instance_manager_new (data_dir);

      g_mkdir_with_parents (dir_a, 0755);
      g_mkdir_with_parents (dir_b, 0755);
      write_file (meta_a, case_index == 0 ? ids[0] : names[0]);
      write_file (meta_b, case_index == 0 ? ids[1] : names[1]);

      g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
      g_assert_no_error (error);
      g_assert_cmpuint (manager_count (manager), ==, 1);
      remove_recursive (data_dir);
    }

  g_print ("ok - duplicate ids and normalized names are deduplicated on load\n");
}


static void
test_atomic_save_failure (void)
{
  if (geteuid () == 0)
    {
      g_print ("skip - a read only directory does not stop root\n");
      return;
    }

  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Durable", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_autofree char *metadata_path =
    g_build_filename (directory, "instance.json", NULL);
  g_autofree char *before = read_file (metadata_path);
  guint entries_before = count_entries (directory);

  /* Without write permission on the instance directory the save must fail
   * without touching the old file and without leaving a temporary
   * file behind. */
  g_assert_cmpint (g_chmod (directory, 0500), ==, 0);

  g_assert_false (nuvashalauncher_instance_manager_save (manager, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);

  /* A failed deferred write must settle instead of spinning on a read-only
   * directory. Queue a second edit while the first completion is pending. */
  nuvashalauncher_instance_manager_set_deferred_save (manager, TRUE);
  for (guint i = 0; i < 2; i++)
    {
      g_assert_true (nuvashalauncher_instance_manager_save (manager, &error));
      g_assert_no_error (error);
      nuvashalauncher_instance_manager_request_flush (manager);
    }
  while (nuvashalauncher_instance_manager_has_pending_saves (manager))
    g_main_context_iteration (NULL, TRUE);
  g_assert_true (manager->save_failed);
  g_assert_false (manager->flush_requested);

  g_assert_cmpint (g_chmod (directory, 0700), ==, 0);

  g_autofree char *after = read_file (metadata_path);
  g_assert_cmpstr (after, ==, before);
  g_assert_cmpuint (count_entries (directory), ==, entries_before);
  g_assert_true (nuvashalauncher_instance_manager_flush_sync (manager, &error));
  g_assert_no_error (error);
  g_assert_false (manager->save_failed);

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - failed save leaves the old file intact\n");
}

static void
test_migrated_instance_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *instances_root = g_build_filename (data_dir, "instances", NULL);
  g_autofree char *target_dir = g_build_filename (instances_root, "PortablePack", NULL);
  g_mkdir_with_parents (target_dir, 0755);

  /* Drop a self-contained portable instance folder with relative icon and ISO-8601 timestamp */
  g_autofree char *metadata_path = g_build_filename (target_dir, "instance.json", NULL);
  const char *json_text =
    "{\n"
    "  \"schema_version\": 1,\n"
    "  \"id\": \"30eef7f3-eeb8-4ef7-bca9-59ebfcbc908c\",\n"
    "  \"name\": \"PortablePack\",\n"
    "  \"minecraft_version\": \"1.21.1\",\n"
    "  \"loader\": \"vanilla\",\n"
    "  \"icon\": \"icon.png\",\n"
    "  \"created_at\": \"2026-01-15T12:30:00Z\"\n"
    "}\n";
  g_assert_true (g_file_set_contents (metadata_path, json_text, -1, NULL));

  g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (GError) error = NULL;
  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (manager), ==, 1);

  NuvashaLauncherInstance *instance =
    g_list_model_get_item (G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager)), 0);
  g_autofree char *loaded_dir = prop_string (instance, "directory");
  g_autofree char *loaded_icon = prop_string (instance, "icon");
  g_autofree char *expected_icon = g_build_filename (target_dir, "icon.png", NULL);
  g_assert_cmpstr (loaded_dir, ==, target_dir);
  g_assert_cmpstr (loaded_icon, ==, expected_icon);
  gint64 created_at = 0;
  g_object_get (instance, "created-at", &created_at, NULL);
  g_assert_cmpint (created_at, >, 0);
  g_object_unref (instance);

  /* check_instance_directories should not delete this portable instance */
  check_instance_directories_async (manager);
  while (manager->dir_check_in_flight)
    g_main_context_iteration (NULL, TRUE);
  g_assert_cmpuint (manager_count (manager), ==, 1);

  remove_recursive (data_dir);
  g_print ("ok - portable instance folder with relative icon and ISO-8601 timestamp loads cleanly\n");
}

static void
test_relative_instance_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autofree char *ext_dir = g_build_filename (data_dir, "custom-external", NULL);
  g_mkdir_with_parents (ext_dir, 0755);

  /* External instance registered via external-instances.json */
  g_autofree char *inst_meta = g_build_filename (ext_dir, "instance.json", NULL);
  const char *inst_json =
    "{\"schema_version\": 1,"
    "\"id\": \"5f73f8ad-7d72-46ce-aee7-4d989f66bb6b\","
    "\"name\": \"ExternalPack\","
    "\"minecraft_version\": \"1.21.1\","
    "\"loader\": \"vanilla\"}";
  g_assert_true (g_file_set_contents (inst_meta, inst_json, -1, NULL));

  g_autofree char *ext_registry = g_build_filename (data_dir, "external-instances.json", NULL);
  g_autofree char *reg_json = g_strdup_printf (
    "{\"schema_version\": 1, \"directories\": [\"%s\"]}", ext_dir);
  g_assert_true (g_file_set_contents (ext_registry, reg_json, -1, NULL));

  g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (GError) error = NULL;
  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (manager), ==, 1);

  NuvashaLauncherInstance *instance =
    g_list_model_get_item (G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager)), 0);
  g_autofree char *loaded_dir = prop_string (instance, "directory");
  g_assert_cmpstr (loaded_dir, ==, ext_dir);
  g_object_unref (instance);

  g_assert_true (nuvashalauncher_instance_manager_save (manager, &error));
  g_assert_true (nuvashalauncher_instance_manager_flush_sync (manager, &error));
  g_autofree char *away = g_build_filename (data_dir, "detached", NULL);
  g_assert_cmpint (g_rename (ext_dir, away), ==, 0);
  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_autoptr (NuvashaLauncherInstance) missing =
    g_list_model_get_item (G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (fresh)), 0);
  g_assert_nonnull (missing);
  g_assert_true (nuvashalauncher_instance_is_unavailable (missing));
  g_assert_true (nuvashalauncher_instance_manager_save (fresh, &error));
  g_assert_true (nuvashalauncher_instance_manager_flush_sync (fresh, &error));
  g_assert_false (g_file_test (ext_dir, G_FILE_TEST_EXISTS));
  g_assert_false (nuvashalauncher_instance_manager_reconnect (fresh, missing, NULL, &error));
  g_clear_error (&error);
  g_assert_cmpint (g_mkdir (ext_dir, 0700), ==, 0);
  g_autofree char *unrelated = g_strdup (inst_json);
  *strstr (unrelated, "5f73f8ad") = '6';
  write_file (inst_meta, unrelated);
  g_assert_false (nuvashalauncher_instance_manager_reconnect (fresh, missing, NULL, &error));
  g_clear_error (&error);
  g_assert_true (nuvashalauncher_instance_manager_reconnect (fresh, missing, away, &error));
  g_autofree char *kept = read_file (inst_meta);
  g_assert_cmpstr (kept, ==, unrelated);
  g_assert_no_error (error);
  g_assert_false (nuvashalauncher_instance_is_unavailable (
    nuvashalauncher_instance_manager_get_by_id (fresh, nuvashalauncher_instance_get_id (missing))));
  remove_recursive (data_dir);
  g_print ("ok - external instance directory in external-instances.json loads properly\n");
}

static void
assert_icon_matches (NuvashaLauncherInstance *instance, const char *source)
{
  g_autofree char *path = prop_string (instance, "icon");
  g_autoptr (GdkPixbuf) actual = gdk_pixbuf_new_from_file (path, NULL);
  g_autoptr (GdkPixbuf) expected = gdk_pixbuf_new_from_file (source, NULL);
  g_assert_nonnull (actual);
  g_assert_nonnull (expected);
  g_assert_cmpmem (gdk_pixbuf_get_pixels (actual), gdk_pixbuf_get_byte_length (actual),
                   gdk_pixbuf_get_pixels (expected), gdk_pixbuf_get_byte_length (expected));
}

static void
test_icon_collection (void)
{
  g_autofree char *data = make_tmp_dir ();
  g_autofree char *icons = g_build_filename (data, "icons", NULL);
  g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (data);
  g_autoptr (GPtrArray) paths = instance_manager_icon_paths (data);
  g_assert_cmpuint (paths->len, ==, 25);
  for (guint i = 0; i < paths->len; i++)
    g_assert_cmpint (g_unlink (g_ptr_array_index (paths, i)), ==, 0);

  g_clear_object (&manager);
  manager = nuvashalauncher_instance_manager_new (data);
  g_assert_cmpuint (count_entries (icons), ==, 0);
  g_autofree char *extra = g_build_filename (icons, "notes.txt", NULL);
  write_file (extra, "ignore me");
  g_autoptr (NuvashaLauncherInstance) empty = nuvashalauncher_instance_manager_create (
    manager, "Empty", NULL, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, NULL);
  assert_icon_matches (empty, NUVASHALAUNCHER_SOURCE_DATA_DIR "/resources/fallback.png");

  g_autofree char *broken = g_build_filename (icons, "broken.png", NULL);
  write_file (broken, "not an image");
  g_autoptr (NuvashaLauncherInstance) invalid = nuvashalauncher_instance_manager_create (
    manager, "Invalid", NULL, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, NULL);
  assert_icon_matches (invalid, NUVASHALAUNCHER_SOURCE_DATA_DIR "/resources/fallback.png");
  g_assert_cmpint (g_unlink (broken), ==, 0);

  const char *fox = NUVASHALAUNCHER_SOURCE_DATA_DIR "/instance-icons/fox.png";
  g_autofree char *custom = g_build_filename (icons, "My icon.PNG", NULL);
  g_autofree char *bytes = NULL;
  gsize size;
  g_assert_true (g_file_get_contents (fox, &bytes, &size, NULL));
  g_assert_true (g_file_set_contents (custom, bytes, size, NULL));
  g_autoptr (NuvashaLauncherInstance) added = nuvashalauncher_instance_manager_create (
    manager, "Added", NULL, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, NULL);
  nuvashalauncher_instance_manager_set_deferred_save (manager, TRUE);
  g_autoptr (NuvashaLauncherInstance) deferred = nuvashalauncher_instance_manager_create (
    manager, "Deferred", NULL, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, NULL);
  g_assert_nonnull (deferred);
  g_autofree char *pending = prop_string (deferred, "icon");
  g_assert_false (g_file_test (pending, G_FILE_TEST_EXISTS));
  nuvashalauncher_instance_manager_request_flush (manager);
  while (nuvashalauncher_instance_manager_has_pending_saves (manager))
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (manager->save_failed);
  nuvashalauncher_instance_manager_set_deferred_save (manager, FALSE);

  g_assert_cmpint (g_unlink (custom), ==, 0);
  assert_icon_matches (added, fox);
  assert_icon_matches (deferred, fox);

  g_autofree char *pack = g_build_filename (data, "Pack", NULL);
  g_autofree char *pack_icon = g_build_filename (pack, "icon.png", NULL);
  g_assert_cmpint (g_mkdir (pack, 0755), ==, 0);
  g_assert_true (g_file_set_contents (pack_icon, bytes, size, NULL));
  g_autoptr (NuvashaLauncherInstance) imported = nuvashalauncher_instance_manager_create (
    manager, "Pack", pack, "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA, NULL, NULL);
  assert_icon_matches (imported, fox);
  remove_recursive (data);
}

int
main (int argc, char **argv)
{
  (void) argc; (void) argv;
  test_icon_collection ();
  test_create_and_persist ();
  test_create_explicit_directory ();
  test_create_sanitized_name ();
  test_create_unicode_names ();
  test_create_duplicate_names ();
  test_path_validation ();
  test_load_missing_file ();
  test_load_removes_missing_directory ();
  test_corrupt_file ();
  test_corrupt_recovers_from_backup ();
  test_registry_removal_failure ();
  test_invalid_external_registry ();
  test_missing_field_file ();
  test_version_mismatch ();
  test_duplicate_metadata_entries_are_quarantined ();
  test_atomic_save_failure ();
  test_migrated_instance_directory ();
  test_relative_instance_directory ();
  return 0;
}
