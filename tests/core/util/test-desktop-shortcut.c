/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "instance/instance.h"
#include "app/desktop-shortcut.h"
#include "util/fs.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

static char *tmp_root;

static NuvashaLauncherInstance *
make_test_instance (const char *id, const char *name, const char *icon)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_build_filename (tmp_root, "inst", NULL);
  NuvashaLauncherInstance *inst = nuvashalauncher_instance_new (
    id, name, dir, "1.20.1", NUVASHALAUNCHER_LOADER_FABRIC, &error);
  g_assert_no_error (error);
  g_assert_nonnull (inst);
  if (icon != NULL)
    g_object_set (inst, "icon", icon, NULL);
  return inst;
}

static void
test_format_basic_and_default_icon (void)
{
  g_autoptr (NuvashaLauncherInstance) inst =
    make_test_instance ("11111111-2222-3333-4444-555555555555", "Survival Pack", NULL);

  g_autofree char *data =
    nuvashalauncher_desktop_shortcut_format (inst, NULL, NULL, NULL, NULL);
  g_assert_nonnull (data);

  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_autoptr (GError) error = NULL;
  g_assert_true (g_key_file_load_from_data (kf, data, -1, G_KEY_FILE_NONE, &error));
  g_assert_no_error (error);

  g_autofree char *type = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_TYPE, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (type, ==, "Application");

  g_autofree char *name = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_NAME, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (name, ==, "Survival Pack");

  g_autofree char *icon = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_ICON, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (icon, ==, "io.github.nuvashalauncher.nuvashalauncher");

  g_autofree char *exec = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_EXEC, &error);
  g_assert_no_error (error);
  g_assert_nonnull (strstr (exec, "--launch \"11111111-2222-3333-4444-555555555555\""));
  g_assert_null (strstr (exec, "--world"));
  g_assert_null (strstr (exec, "--server"));
  g_assert_null (strstr (exec, "--offline"));
}

static void
test_icon_bounds (void)
{
  g_autofree char *path = g_build_filename (tmp_root, "icon.png", NULL);
  g_autofree char *link = g_build_filename (tmp_root, "link.png", NULL);
  g_autofree char *bytes = g_malloc0 (1024 * 1024 + 1);
  g_assert_true (g_file_set_contents (path, bytes, 1024 * 1024, NULL));
  g_autoptr (GFile) alias = g_file_new_for_path (link);
  g_assert_true (g_file_make_symbolic_link (alias, path, NULL, NULL));
  g_autoptr (NuvashaLauncherInstance) item = make_test_instance (NULL, "Icons", path);
  for (int i = 0; i < 3; i++)
    {
      if (i == 2)
        g_assert_true (g_file_set_contents (path, bytes, 1024 * 1024 + 1, NULL));
      g_object_set (item, "icon", i == 1 ? link : path, NULL);
      g_autofree char *data = nuvashalauncher_desktop_shortcut_format (item, NULL, NULL, NULL, NULL);
      g_autoptr (GKeyFile) kf = g_key_file_new ();
      g_assert_true (g_key_file_load_from_data (kf, data, -1, G_KEY_FILE_NONE, NULL));
      g_autofree char *icon = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_ICON, NULL);
      g_assert_cmpstr (icon, ==, i == 0 ? path : "io.github.nuvashalauncher.nuvashalauncher");
    }
}

static void
test_format_targets_precedence_and_escaping (void)
{
  g_autoptr (NuvashaLauncherInstance) inst =
    make_test_instance ("aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee",
                        "Valid Pack", "/tmp/my\nicon.png");

  /* World takes precedence over server; special chars in world and username are escaped. */
  g_autofree char *data = nuvashalauncher_desktop_shortcut_format (
    inst,
    "Line1\nLine2",
    "World \"100%\" $HOME `cmd` \\dir\n",
    "play.example.com",
    "Steve_1");
  g_assert_nonnull (data);

  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_autoptr (GError) error = NULL;
  g_assert_true (g_key_file_load_from_data (kf, data, -1, G_KEY_FILE_NONE, &error));
  g_assert_no_error (error);

  g_autofree char *name = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_NAME, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (name, ==, "Line1 Line2");
  g_assert_null (strchr (name, '\n'));

  g_autofree char *icon = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_ICON, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (icon, ==, "io.github.nuvashalauncher.nuvashalauncher");

  g_autofree char *exec = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_EXEC, &error);
  g_assert_no_error (error);
  g_assert_nonnull (strstr (exec, "--world \"World \\\"100%%\\\" \\$HOME \\`cmd\\` \\\\dir\""));
  g_assert_null (strstr (exec, "--server"));
  g_assert_nonnull (strstr (exec, "--offline --username \"Steve_1\""));

  /* Server target when world is NULL. */
  g_autofree char *srv_data = nuvashalauncher_desktop_shortcut_format (
    inst, "My Server", NULL, "play.example.com:25565", NULL);
  g_autoptr (GKeyFile) srv_kf = g_key_file_new ();
  g_assert_true (g_key_file_load_from_data (srv_kf, srv_data, -1, G_KEY_FILE_NONE, &error));
  g_assert_no_error (error);
  g_autofree char *srv_exec = g_key_file_get_string (srv_kf, G_KEY_FILE_DESKTOP_GROUP,
                                                     G_KEY_FILE_DESKTOP_KEY_EXEC, &error);
  g_assert_no_error (error);
  g_assert_nonnull (strstr (srv_exec, "--server \"play.example.com:25565\""));
  g_assert_null (strstr (srv_exec, "--world"));
  g_assert_null (strstr (srv_exec, "--offline"));
}

static void
test_create_and_deduplication (void)
{
  g_autoptr (NuvashaLauncherInstance) inst =
    make_test_instance ("12345678-1234-1234-1234-123456789abc", "My Pack", NULL);
  g_autoptr (GError) error = NULL;

  g_autofree char *path_a = NULL;
  g_assert_true (nuvashalauncher_desktop_shortcut_create (
    inst, "My Pack", "WorldA", NULL, NULL, &path_a, &error));
  g_assert_no_error (error);
  g_assert_nonnull (path_a);
  g_assert_true (g_file_test (path_a, G_FILE_TEST_IS_REGULAR));

  g_autofree char *apps_dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  g_assert_true (g_str_has_prefix (path_a, apps_dir));

  /* Different target for the same instance & shortcut name must produce a distinct filename. */
  g_autofree char *path_b = NULL;
  g_assert_true (nuvashalauncher_desktop_shortcut_create (
    inst, "My Pack", "WorldB", NULL, NULL, &path_b, &error));
  g_assert_no_error (error);
  g_assert_nonnull (path_b);
  g_assert_true (g_file_test (path_b, G_FILE_TEST_IS_REGULAR));
  g_assert_cmpstr (path_a, !=, path_b);

  /* Another instance's shortcut must remain untouched when removing for inst. */
  g_autoptr (NuvashaLauncherInstance) other =
    make_test_instance ("99999999-1234-1234-1234-123456789abc", "Other Pack", NULL);
  g_autofree char *other_path = NULL;
  g_assert_true (nuvashalauncher_desktop_shortcut_create (
    other, "Other Pack", NULL, NULL, NULL, &other_path, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_test (other_path, G_FILE_TEST_IS_REGULAR));

  guint removed = nuvashalauncher_desktop_shortcut_remove_for_instance (
    nuvashalauncher_instance_get_id (inst));
  g_assert_cmpuint (removed, ==, 2);
  g_assert_false (g_file_test (path_a, G_FILE_TEST_EXISTS));
  g_assert_false (g_file_test (path_b, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (other_path, G_FILE_TEST_IS_REGULAR));
}

static void
on_shortcut_created (GObject      *source G_GNUC_UNUSED,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  g_autoptr (GError) error = NULL;
  gboolean created = nuvashalauncher_desktop_shortcut_create_finish (result, &error);

  g_assert_no_error (error);
  g_assert_true (created);
  g_main_loop_quit (user_data);
}

static void
test_create_async (void)
{
  g_autoptr (NuvashaLauncherInstance) instance =
    make_test_instance ("33333333-4444-5555-6666-777777777777", "Async Pack", NULL);
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);

  nuvashalauncher_desktop_shortcut_create_async (instance, NULL, NULL, NULL,
                                                 on_shortcut_created, loop);
  g_main_loop_run (loop);
  g_assert_cmpuint (nuvashalauncher_desktop_shortcut_remove_for_instance (
                      nuvashalauncher_instance_get_id (instance)), ==, 1);
}

static void
test_format_for_portal (void)
{
  g_autoptr (NuvashaLauncherInstance) inst =
    make_test_instance ("22222222-3333-4444-5555-666666666666", "Portal Pack", NULL);

  g_autofree char *data = nuvashalauncher_desktop_shortcut_format_for_portal (
    inst, "Portal Pack", "MyWorld", NULL, NULL);
  g_assert_nonnull (data);

  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_autoptr (GError) error = NULL;
  g_assert_true (g_key_file_load_from_data (kf, data, -1, G_KEY_FILE_NONE, &error));
  g_assert_no_error (error);

  g_autofree char *exec = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                 G_KEY_FILE_DESKTOP_KEY_EXEC, &error);
  g_assert_no_error (error);
  /* DynamicLauncher portal requires the sandboxed command name, not a host path. */
  g_assert_true (g_str_has_prefix (exec, "nuvashalauncher --launch "));
  g_assert_nonnull (strstr (exec, "--world \"MyWorld\""));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  tmp_root = g_dir_make_tmp ("nuvashalauncher-shortcut-XXXXXX", NULL);
  g_assert_nonnull (tmp_root);

  g_autofree char *data_home = g_build_filename (tmp_root, "data", NULL);
  g_assert_cmpint (g_mkdir_with_parents (data_home, 0755), ==, 0);
  g_setenv ("XDG_DATA_HOME", data_home, TRUE);

  g_test_add_func ("/desktop-shortcut/icon-bounds", test_icon_bounds);
  g_test_add_func ("/desktop-shortcut/format-basic", test_format_basic_and_default_icon);
  g_test_add_func ("/desktop-shortcut/format-targets-and-escaping",
                   test_format_targets_precedence_and_escaping);
  g_test_add_func ("/desktop-shortcut/create-and-deduplicate",
                   test_create_and_deduplication);
  g_test_add_func ("/desktop-shortcut/create-async", test_create_async);
  g_test_add_func ("/desktop-shortcut/format-for-portal",
                   test_format_for_portal);

  int ret = g_test_run ();
  nuvashalauncher_fs_remove_tree (tmp_root);
  g_free (tmp_root);
  return ret;
}
