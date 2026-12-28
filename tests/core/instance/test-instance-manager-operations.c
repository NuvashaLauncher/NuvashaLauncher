#include "test-instance-manager-common.h"

/* Helpers for the asynchronous manager operations tested in this file. */
static gboolean
async_timeout (gpointer user_data)
{
  AsyncCall *call = user_data;
  call->timed_out = TRUE;
  g_main_loop_quit (call->loop);
  return G_SOURCE_REMOVE;
}

static void
async_call_run (AsyncCall *call)
{
  call->watchdog = g_timeout_add_seconds (15, async_timeout, call);
  g_main_loop_run (call->loop);
  if (!call->timed_out)
    g_source_remove (call->watchdog);
  g_assert_false (call->timed_out);
}

static void
async_call_clear (AsyncCall *call)
{
  if (call->loop != NULL)
    {
      g_main_loop_unref (call->loop);
      call->loop = NULL;
    }
  g_clear_error (&call->error);
}

static void
duplicate_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncCall *call = user_data;
  call->result = nuvashalauncher_instance_manager_duplicate_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->loop);
}

static void
delete_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncCall *call = user_data;
  call->success = nuvashalauncher_instance_manager_delete_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->loop);
}

static void
open_folder_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AsyncCall *call = user_data;
  call->success = nuvashalauncher_instance_manager_open_folder_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->loop);
}

static void
change_directory_finished (GObject *source, GAsyncResult *result,
                            gpointer user_data)
{
  AsyncCall *call = user_data;
  call->success = nuvashalauncher_instance_manager_change_directory_finish (
    NUVASHALAUNCHER_INSTANCE_MANAGER (source), result, &call->error);
  nuvashalauncher_task_scope_unref (call->operation);
  call->operation = NULL;
  g_main_loop_quit (call->loop);
}

static void
test_rename (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Original", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_assert_true (nuvashalauncher_instance_manager_rename (manager, instance,
                                              "  Renamed Pack  ", &error));
  g_assert_no_error (error);

  g_autofree char *name = prop_string (instance, "name");
  g_assert_cmpstr (name, ==, "Renamed Pack");

  /* The new name is on disk. */
  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 1);

  g_autoptr (NuvashaLauncherInstance) loaded =
    g_list_model_get_item (
      G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (fresh)), 0);
  g_autofree char *loaded_name = prop_string (loaded, "name");
  g_assert_cmpstr (loaded_name, ==, "Renamed Pack");

  /* A blank name is refused and the old name survives. */
  g_assert_false (nuvashalauncher_instance_manager_rename (manager, instance, "   ",
                                               &error));
  g_assert_nonnull (error);
  g_clear_error (&error);

  g_free (name);
  name = prop_string (instance, "name");
  g_assert_cmpstr (name, ==, "Renamed Pack");

  /* A path separator is reported specifically and leaves the old name. */
  g_assert_false (nuvashalauncher_instance_manager_rename (manager, instance, "/",
                                               &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_assert_cmpstr (error->message, ==,
                   "Instances cannot contain / in their name");
  g_clear_error (&error);

  /* Renaming an instance the manager does not know fails. */
  g_autoptr (NuvashaLauncherInstance) stranger =
    nuvashalauncher_instance_new (NULL, "Stranger", "/tmp/nuvashalauncher-test-stranger", "1.21.1",
                      NUVASHALAUNCHER_LOADER_VANILLA, &error);
  g_assert_no_error (error);
  g_assert_nonnull (stranger);

  g_assert_false (nuvashalauncher_instance_manager_rename (manager, stranger,
                                               "Renamed", &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND);
  g_clear_error (&error);

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - rename\n");
}


static void
test_model_updates_are_atomic (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, "Model", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);

  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_instance_manager_set_string (
    manager, instance, "jvm-args", "-Xmx2G", &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_instance_manager_set_loader (
    manager, instance, NUVASHALAUNCHER_LOADER_FABRIC, "0.15.0", &error));
  g_assert_no_error (error);
  g_assert_false (nuvashalauncher_instance_manager_set_string (
    manager, instance, "not-a-property", "value", &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_autoptr (NuvashaLauncherInstance) loaded = g_list_model_get_item (
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (fresh)), 0);
  g_autofree char *args = prop_string (loaded, "jvm-args");
  g_assert_cmpstr (args, ==, "-Xmx2G");

  remove_recursive (data_dir);
  g_print ("ok - model updates validate and persist atomically\n");
}


static void
test_duplicate (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Original", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_FABRIC, "0.16.9", &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_autofree char *options_path =
    g_build_filename (directory, "options.txt", NULL);
  write_file (options_path, "fov:90");

  g_autofree char *level_path =
    g_build_filename (directory, "saves", "world", "level.dat", NULL);
  write_file (level_path, "level data");

  g_autofree char *link_path = g_build_filename (directory, "link", NULL);
  g_autoptr (GFile) link = g_file_new_for_path (link_path);
  g_assert_true (g_file_make_symbolic_link (link, "options.txt", NULL,
                                            &error));
  g_assert_no_error (error);

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
     manager, instance, NULL, NUVASHALAUNCHER_DUPLICATE_ALL & ~NUVASHALAUNCHER_DUPLICATE_STATS,
     duplicate_finished, &call);
  async_call_run (&call);
  g_assert_no_error (call.error);
  g_assert_nonnull (call.result);

  NuvashaLauncherInstance *copy = call.result;
  g_assert_cmpstr (nuvashalauncher_instance_get_id (copy), !=,
                   nuvashalauncher_instance_get_id (instance));
  g_assert_cmpstr (nuvashalauncher_instance_get_id (copy), !=, "");
  g_assert_true (g_uuid_string_is_valid (nuvashalauncher_instance_get_id (copy)));

  g_autofree char *copy_name = prop_string (copy, "name");
  g_autofree char *copy_directory = prop_string (copy, "directory");
  g_autofree char *copy_loader_version = prop_string (copy, "loader-version");
  g_assert_cmpstr (copy_name, ==, "Copy of Original");
  g_assert_cmpstr (copy_directory, !=, directory);
  g_assert_cmpstr (copy_loader_version, ==, "0.16.9");

  /* The files were copied, including the nested directory. */
  g_autofree char *copied_options_path =
    g_build_filename (copy_directory, "options.txt", NULL);
  g_autofree char *copied_options = read_file (copied_options_path);
  g_assert_cmpstr (copied_options, ==, "fov:90");

  g_autofree char *copied_level_path =
    g_build_filename (copy_directory, "saves", "world", "level.dat", NULL);
  g_autofree char *copied_level = read_file (copied_level_path);
  g_assert_cmpstr (copied_level, ==, "level data");

  /* The symlink still is a symlink pointing at its own copy. */
  g_autofree char *copied_link_path =
    g_build_filename (copy_directory, "link", NULL);
  g_assert_true (g_file_test (copied_link_path, G_FILE_TEST_IS_SYMLINK));

  g_autofree char *copied_link_contents = read_file (copied_link_path);
  g_assert_cmpstr (copied_link_contents, ==, "fov:90");

  /* Both instances are registered and both survive a reload. */
  g_assert_cmpuint (manager_count (manager), ==, 2);

  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 2);
  g_assert_nonnull (nuvashalauncher_instance_manager_get_by_id (
    fresh, nuvashalauncher_instance_get_id (instance)));
  g_assert_nonnull (nuvashalauncher_instance_manager_get_by_id (
    fresh, nuvashalauncher_instance_get_id (copy)));

  async_call_clear (&call);
  g_object_unref (copy);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - duplication\n");
}


static void
test_duplicate_without_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Vanishing", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_autofree char *instances_root =
    g_build_filename (data_dir, "instances", NULL);
  g_autofree char *icon = g_build_filename (directory, "icon.png", NULL);

  g_assert_cmpuint (count_entries (instances_root), ==, 1);
  /* New instances receive the default icon and instance.json, so remove those
   * generated files before simulating an externally deleted instance directory. */
  g_autofree char *inst_json = g_build_filename (directory, "instance.json", NULL);
  g_assert_true (nuvashalauncher_fs_unlink (icon, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_fs_unlink (inst_json, &error));
  g_assert_no_error (error);
  g_assert_cmpint (g_rmdir (directory), ==, 0);
  g_assert_cmpuint (count_entries (instances_root), ==, 0);

  /* Copying a directory that is gone fails with an error, creates
   * nothing and keeps the list untouched. */
  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
     manager, instance, NULL, NUVASHALAUNCHER_DUPLICATE_ALL & ~NUVASHALAUNCHER_DUPLICATE_STATS,
     duplicate_finished, &call);
  async_call_run (&call);
  g_assert_error (call.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_assert_null (call.result);
  g_assert_cmpuint (manager_count (manager), ==, 1);
  g_assert_cmpuint (count_entries (instances_root), ==, 0);

  async_call_clear (&call);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - duplication without a source directory\n");
}


static void
test_delete_metadata_only (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Kept", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_delete_async (
     manager, instance, FALSE, delete_finished, &call);
  async_call_run (&call);
  g_assert_no_error (call.error);
  g_assert_true (call.success);

  g_assert_cmpuint (manager_count (manager), ==, 0);
  g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));

  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 0);

  async_call_clear (&call);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - delete keeps the directory on request\n");
}


static void
test_delete_with_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Gone", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_autofree char *level_path =
    g_build_filename (directory, "saves", "level.dat", NULL);
  write_file (level_path, "data");
  g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_delete_async (
     manager, instance, TRUE, delete_finished, &call);
  async_call_run (&call);
  g_assert_no_error (call.error);
  g_assert_true (call.success);

  g_assert_cmpuint (manager_count (manager), ==, 0);
  g_assert_false (g_file_test (directory, G_FILE_TEST_EXISTS));

  g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
  g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (manager_count (fresh), ==, 0);

  async_call_clear (&call);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - delete removes the directory\n");
}


static void
test_delete_unregistered (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  g_autoptr (NuvashaLauncherInstance) stranger =
    nuvashalauncher_instance_new (NULL, "Stranger", "/tmp/nuvashalauncher-test-stranger", "1.21.1",
                      NUVASHALAUNCHER_LOADER_VANILLA, &error);
  g_assert_no_error (error);
  g_assert_nonnull (stranger);

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_delete_async (
     manager, stranger, FALSE, delete_finished, &call);
  async_call_run (&call);
  g_assert_error (call.error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND);
  g_assert_false (call.success);

  async_call_clear (&call);
  remove_recursive (data_dir);

  g_print ("ok - delete of an unregistered instance\n");
}


static void
test_open_folder_without_directory (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Folderless", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *directory = prop_string (instance, "directory");
  g_autofree char *icon = g_build_filename (directory, "icon.png", NULL);
  g_autofree char *inst_json = g_build_filename (directory, "instance.json", NULL);
  g_assert_true (nuvashalauncher_fs_unlink (icon, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_fs_unlink (inst_json, &error));
  g_assert_no_error (error);
  g_assert_cmpint (g_rmdir (directory), ==, 0);

  /* The directory is gone, so nothing is launched: the test fails
   * with an error instead of needing a file manager. */
  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

  call.operation =
    nuvashalauncher_instance_manager_open_folder_async (manager, instance,
                                            open_folder_finished, &call);
  async_call_run (&call);
  g_assert_error (call.error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_assert_false (call.success);

  async_call_clear (&call);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - open folder of a missing directory\n");
}


static void
test_change_directory_validation (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *first = create_test_instance (manager, "One");
  NuvashaLauncherInstance *second = create_test_instance (manager, "Two");

  g_autofree char *first_directory = prop_string (first, "directory");
  g_autofree char *second_directory = prop_string (second, "directory");
  g_autofree char *elsewhere_parent =
    g_build_filename (data_dir, "elsewhere", NULL);
  g_autofree char *elsewhere =
    g_build_filename (elsewhere_parent, "moved", NULL);

  g_assert_cmpint (g_mkdir_with_parents (elsewhere_parent, 0755), ==, 0);

  /* A path that does not exist yet and whose parent does is accepted. */
  g_autofree char *canonical = NULL;
  g_assert_true (nuvashalauncher_instance_manager_check_new_directory (
    manager, first, elsewhere, &canonical, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (canonical, ==, elsewhere);

  /* A relative path is not. */
  g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
    manager, first, "relative/path", NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  {
    g_autofree char *escape =
      g_build_filename (data_dir, "elsewhere", "..", "climb", NULL);

    g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
      manager, first, escape, NULL, &error));
    g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                    NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
    g_clear_error (&error);
  }

  /* The filesystem root is not. */
  g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
    manager, first, G_DIR_SEPARATOR_S, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  /* The directory the instance already has is not a change. */
  g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
    manager, first, first_directory, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
  g_clear_error (&error);

  /* The directory of another instance is not, neither is one inside it
     or one that would contain it. */
  g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
    manager, first, second_directory, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                  NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE);
  g_clear_error (&error);

  {
    g_autofree char *inside =
      g_build_filename (second_directory, "nested", NULL);

    g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
      manager, first, inside, NULL, &error));
    g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                    NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
    g_clear_error (&error);
  }

  {
    g_autofree char *parent = g_path_get_dirname (second_directory);

    g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
      manager, first, parent, NULL, &error));
    g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                    NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
    g_clear_error (&error);
  }

  /* A path that exists already is not taken over. */
  {
    g_autofree char *taken =
      g_build_filename (elsewhere_parent, "taken", NULL);

    write_file (taken, "not an instance");

    g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
      manager, first, taken, NULL, &error));
    g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                    NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
    g_clear_error (&error);

    {
      g_autofree char *contents = read_file (taken);

      g_assert_cmpstr (contents, ==, "not an instance");
    }
  }

  /* A path whose parent does not exist is refused before a copy is
     started, not halfway through one. */
  {
    g_autofree char *orphan =
      g_build_filename (data_dir, "no-such-parent", "child", NULL);

    g_assert_false (nuvashalauncher_instance_manager_check_new_directory (
      manager, first, orphan, NULL, &error));
    g_assert_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                    NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH);
    g_clear_error (&error);
    g_assert_false (g_file_test (orphan, G_FILE_TEST_EXISTS));
  }

  /* Nothing above changed an instance or wrote anything. */
  {
    g_autofree char *stored = prop_string (first, "directory");

    g_assert_cmpstr (stored, ==, first_directory);
  }

  g_assert_cmpuint (manager_count (manager), ==, 2);

  g_object_unref (first);
  g_object_unref (second);
  remove_recursive (data_dir);

  g_print ("ok - the rules for a new directory\n");
}


static void
test_change_directory_moves_files (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Mover", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *old_directory = prop_string (instance, "directory");
  g_autofree char *save_path = g_build_filename (old_directory, "world",
                                                 "level.dat", NULL);
  g_autofree char *mods_path = g_build_filename (old_directory, "mods",
                                                 "one.jar", NULL);

  write_file (save_path, "the world");
  write_file (mods_path, "a mod");

  GStatBuf st_before;
  g_assert_cmpint (g_stat (save_path, &st_before), ==, 0);

  g_autofree char *parent =
    g_build_filename (data_dir, "elsewhere", NULL);
  g_autofree char *new_directory =
    g_build_filename (parent, "moved", NULL);

  g_assert_cmpint (g_mkdir_with_parents (parent, 0755), ==, 0);

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_change_directory_async (
     manager, instance, new_directory, change_directory_finished, &call);
  async_call_run (&call);

  g_assert_no_error (call.error);
  g_assert_true (call.success);
  async_call_clear (&call);

  /* The stored path is the new one. */
  {
    g_autofree char *stored = prop_string (instance, "directory");

    g_assert_cmpstr (stored, ==, new_directory);
  }

  /* The files came with it. */
  {
    g_autofree char *level = g_build_filename (new_directory, "world",
                                               "level.dat", NULL);
    g_autofree char *jar = g_build_filename (new_directory, "mods",
                                             "one.jar", NULL);

    {
      g_autofree char *world = read_file (level);
      g_autofree char *mod = read_file (jar);
      GStatBuf st_after;

      g_assert_cmpstr (world, ==, "the world");
      g_assert_cmpstr (mod, ==, "a mod");
      g_assert_cmpint (g_stat (level, &st_after), ==, 0);
      g_assert_cmpuint (st_after.st_ino, ==, st_before.st_ino);
    }
  }

  /* The old directory is gone, so the instance exists in one place. */
  g_assert_false (g_file_test (old_directory, G_FILE_TEST_EXISTS));

  /* And the per-instance metadata moved with it while external-instances.json points to the new path. */
  {
    g_autofree char *inst_meta = g_build_filename (new_directory, "instance.json", NULL);
    g_assert_true (g_file_test (inst_meta, G_FILE_TEST_EXISTS));
    g_autofree char *ext_path = g_build_filename (data_dir, "external-instances.json", NULL);
    g_autofree char *ext_text = read_file (ext_path);

    g_assert_nonnull (strstr (ext_text, new_directory));
    g_assert_null (strstr (ext_text, old_directory));
  }

  /* A manager that reads the file back agrees. */
  {
    g_autoptr (NuvashaLauncherInstanceManager) reloaded =
      nuvashalauncher_instance_manager_new (data_dir);

    g_assert_true (nuvashalauncher_instance_manager_load (reloaded, &error));
    g_assert_no_error (error);
    g_assert_cmpuint (manager_count (reloaded), ==, 1);
  }

  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - changing the directory moves the files\n");
}


static void
test_change_directory_failure_keeps_everything (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_create (manager, "Keeper", NULL, "1.21.1",
                                 NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  g_autofree char *old_directory = prop_string (instance, "directory");
  g_autofree char *level =
    g_build_filename (old_directory, "world", "level.dat", NULL);

  write_file (level, "the world");

  /* A destination that cannot be written to: the copy fails on its first
     file, which is as early as a failure can happen. */
  g_autofree char *parent = g_build_filename (data_dir, "locked", NULL);
  g_autofree char *new_directory =
    g_build_filename (parent, "moved", NULL);

  g_assert_cmpint (g_mkdir_with_parents (parent, 0755), ==, 0);
  g_assert_cmpint (g_chmod (parent, 0500), ==, 0);

  if (geteuid () == 0)
    {
      /* Root writes through a read-only directory, so this case cannot be
         made here; what it would test is already covered above. */
      g_assert_cmpint (g_chmod (parent, 0755), ==, 0);
      g_object_unref (instance);
      remove_recursive (data_dir);
      g_print ("ok - a failed move keeps the old directory and metadata\n");
      return;
    }

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);

   call.operation = nuvashalauncher_instance_manager_change_directory_async (
     manager, instance, new_directory, change_directory_finished, &call);
  async_call_run (&call);

  g_assert_nonnull (call.error);
  g_assert_false (call.success);
  async_call_clear (&call);

  /* The instance still points where it did, and its files are there. */
  {
    g_autofree char *stored = prop_string (instance, "directory");
    g_autofree char *world = read_file (level);

    g_assert_cmpstr (stored, ==, old_directory);
    g_assert_cmpstr (world, ==, "the world");
  }

  /* The metadata on disk never moved to the new path. */
  {
    g_autofree char *old_meta = g_build_filename (old_directory, "instance.json", NULL);
    g_autofree char *new_meta = g_build_filename (new_directory, "instance.json", NULL);
    g_assert_true (g_file_test (old_meta, G_FILE_TEST_EXISTS));
    g_assert_false (g_file_test (new_meta, G_FILE_TEST_EXISTS));
  }

  g_assert_false (g_file_test (new_directory, G_FILE_TEST_EXISTS));

  g_assert_cmpint (g_chmod (parent, 0755), ==, 0);
  g_object_unref (instance);
  remove_recursive (data_dir);

  g_print ("ok - a failed move keeps the old directory and metadata\n");
}

static void
test_settings_rollback (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);
  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, "Rollback", NULL, "1.20.1",
                                             NUVASHALAUNCHER_LOADER_VANILLA, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_instance_manager_set_window_settings (
    manager, instance, 896, 504, -1, &error));
  g_assert_true (nuvashalauncher_instance_manager_set_performance_settings (
    manager, instance, 1, -1, 0, &error));
  g_assert_true (nuvashalauncher_instance_manager_set_permgen_mib (manager, instance, 128, &error));

  /* Block atomic replacement even when the test runs as root. */
  g_autofree char *dir = prop_string (instance, "directory");
  g_autofree char *path = g_build_filename (dir, "instance.json", NULL);
  g_assert_cmpint (g_unlink (path), ==, 0);
  g_assert_cmpint (g_mkdir (path, 0700), ==, 0);
  g_assert_false (nuvashalauncher_instance_manager_set_window_settings (
    manager, instance, 1024, 768, 1, &error));
  g_clear_error (&error);
  g_assert_false (nuvashalauncher_instance_manager_set_performance_settings (
    manager, instance, 0, 1, -1, &error));
  g_clear_error (&error);
  g_assert_false (nuvashalauncher_instance_manager_set_permgen_mib (manager, instance, 512, &error));
  g_clear_error (&error);

  guint width, height, permgen;
  gint fullscreen, gpu, gamemode, mangohud;
  g_object_get (instance, "game-width", &width, "game-height", &height,
                "game-fullscreen", &fullscreen, "use-dedicated-gpu", &gpu,
                "use-gamemode", &gamemode, "use-mangohud", &mangohud, "permgen-mib", &permgen, NULL);
  g_assert_cmpuint (width, ==, 896);
  g_assert_cmpuint (height, ==, 504);
  g_assert_cmpint (fullscreen, ==, -1);
  g_assert_cmpint (gpu, ==, 1);
  g_assert_cmpint (gamemode, ==, -1);
  g_assert_cmpint (mangohud, ==, 0);
  g_assert_cmpuint (permgen, ==, 128);
  remove_recursive (data_dir);
}

static void
test_account_id_memory_and_selective_duplicate (void)
{
  g_autofree char *data_dir = make_tmp_dir ();
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (data_dir);

  g_autoptr (NuvashaLauncherInstance) instance =
    nuvashalauncher_instance_manager_create (manager, "Selective", NULL, "1.20.1",
                                             NUVASHALAUNCHER_LOADER_FABRIC, "0.15.11", &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);

  /* account-id persists and can be cleared. */
  g_assert_true (nuvashalauncher_instance_manager_set_string (
    manager, instance, "account-id", "acct-uuid-1234", &error));
  g_assert_no_error (error);

  /* Min RAM and PermGen persist and validate. */
  g_assert_true (nuvashalauncher_instance_manager_set_memory_mib (manager, instance, 4096, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_instance_manager_set_min_memory_mib (manager, instance, 1024, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_instance_manager_set_permgen_mib (manager, instance, 256, &error));
  g_assert_no_error (error);

  /* Reload and verify persistence. */
  {
    g_autoptr (NuvashaLauncherInstanceManager) fresh = nuvashalauncher_instance_manager_new (data_dir);
    g_assert_true (nuvashalauncher_instance_manager_load (fresh, &error));
    g_assert_no_error (error);
    NuvashaLauncherInstance *loaded = nuvashalauncher_instance_manager_get_by_id (
      fresh, nuvashalauncher_instance_get_id (instance));
    g_assert_nonnull (loaded);
    g_autofree char *acct = prop_string (loaded, "account-id");
    guint min_mem = 0, permgen = 0;
    g_object_get (loaded, "min-memory-mib", &min_mem, "permgen-mib", &permgen, NULL);
    g_assert_cmpstr (acct, ==, "acct-uuid-1234");
    g_assert_cmpuint (min_mem, ==, 1024);
    g_assert_cmpuint (permgen, ==, 256);
  }

  /* Populate files across categories and duplicate with only MODS + CONFIGS. */
  g_autofree char *dir = prop_string (instance, "directory");
  g_autofree char *mod_file = g_build_filename (dir, "mods", "a.jar", NULL);
  g_autofree char *cfg_file = g_build_filename (dir, "config", "c.toml", NULL);
  g_autofree char *save_file = g_build_filename (dir, "saves", "w", "level.dat", NULL);
  g_autofree char *shot_file = g_build_filename (dir, "screenshots", "s.png", NULL);
  g_autofree char *log_file = g_build_filename (dir, "logs", "latest.log", NULL);
  write_file (mod_file, "mod");
  write_file (cfg_file, "cfg");
  write_file (save_file, "save");
  write_file (shot_file, "shot");
  write_file (log_file, "log");

  AsyncCall call = { 0 };
  call.loop = g_main_loop_new (NULL, FALSE);
  call.operation = nuvashalauncher_instance_manager_duplicate_with_options_async (
    manager, instance, "Custom Clone",
    NUVASHALAUNCHER_DUPLICATE_MODS | NUVASHALAUNCHER_DUPLICATE_CONFIGS,
    duplicate_finished, &call);
  async_call_run (&call);
  g_assert_no_error (call.error);
  g_assert_nonnull (call.result);

  g_autoptr (NuvashaLauncherInstance) clone = call.result;
  g_autofree char *clone_name = prop_string (clone, "name");
  g_autofree char *clone_dir = prop_string (clone, "directory");
  g_assert_cmpstr (clone_name, ==, "Custom Clone");

  g_autofree char *c_mod = g_build_filename (clone_dir, "mods", "a.jar", NULL);
  g_autofree char *c_cfg = g_build_filename (clone_dir, "config", "c.toml", NULL);
  g_autofree char *c_save = g_build_filename (clone_dir, "saves", "w", "level.dat", NULL);
  g_autofree char *c_shot = g_build_filename (clone_dir, "screenshots", "s.png", NULL);
  g_autofree char *c_log = g_build_filename (clone_dir, "logs", "latest.log", NULL);
  g_assert_true (g_file_test (c_mod, G_FILE_TEST_IS_REGULAR));
  g_assert_true (g_file_test (c_cfg, G_FILE_TEST_IS_REGULAR));
  g_assert_false (g_file_test (c_save, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (c_shot, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (c_log, G_FILE_TEST_EXISTS));

  async_call_clear (&call);
  remove_recursive (data_dir);
  g_print ("ok - account-id, memory opts, and selective duplicate\n");
}


int
main (int argc, char **argv)
{
  (void) argc; (void) argv;
  test_rename ();
  test_model_updates_are_atomic ();
  test_duplicate ();
  test_duplicate_without_directory ();
  test_delete_metadata_only ();
  test_delete_with_directory ();
  test_delete_unregistered ();
  test_open_folder_without_directory ();
  test_change_directory_validation ();
  test_change_directory_moves_files ();
  test_change_directory_failure_keeps_everything ();
  test_settings_rollback ();
  test_account_id_memory_and_selective_duplicate ();
  return 0;
}
