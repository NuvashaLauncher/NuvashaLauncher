/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <glib.h>

static void
test_desktop_entry (void)
{
  g_autofree gchar *path =
    g_build_filename (NUVASHALAUNCHER_BUILD_DIR,
                      "io.github.nuvashalauncher.nuvashalauncher.desktop", NULL);
  g_autoptr (GKeyFile) keys = g_key_file_new ();
  g_autoptr (GError) error = NULL;
  g_autofree gchar *type = NULL;
  g_autofree gchar *name = NULL;
  g_autofree gchar *comment = NULL;
  g_autofree gchar *exec = NULL;
  g_autofree gchar *icon = NULL;
  g_autofree gchar *mime_type = NULL;
  g_auto (GStrv) categories = NULL;

  g_key_file_load_from_file (keys, path, G_KEY_FILE_NONE, &error);
  g_assert_no_error (error);

  type = g_key_file_get_string (keys, "Desktop Entry", "Type", NULL);
  g_assert_cmpstr (type, ==, "Application");

  name = g_key_file_get_string (keys, "Desktop Entry", "Name", NULL);
  g_assert_cmpstr (name, ==, "Nuvasha Launcher");

  comment = g_key_file_get_string (keys, "Desktop Entry", "Comment", NULL);
  g_assert_cmpstr (comment, ==, "Simple Minecraft launcher for GNOME");

  exec = g_key_file_get_string (keys, "Desktop Entry", "Exec", NULL);
  g_assert_cmpstr (exec, ==, "nuvashalauncher %f");

  mime_type = g_key_file_get_string (keys, "Desktop Entry", "MimeType", NULL);
  g_assert_cmpstr (mime_type, ==, "application/x-modrinth-modpack+zip;");

  icon = g_key_file_get_string (keys, "Desktop Entry", "Icon", NULL);
  g_assert_cmpstr (icon, ==, "io.github.nuvashalauncher.nuvashalauncher");

  g_assert_true (g_key_file_has_key (keys, "Desktop Entry", "Terminal", NULL));
  g_assert_false (g_key_file_get_boolean (keys, "Desktop Entry", "Terminal", NULL));

  g_assert_true (g_key_file_get_boolean (keys, "Desktop Entry", "StartupNotify", NULL));
  g_assert_true (g_key_file_get_boolean (keys, "Desktop Entry", "DBusActivatable", NULL));
  g_assert_true (g_key_file_has_key (keys, "Desktop Entry", "Keywords", NULL));

  categories = g_key_file_get_string_list (keys, "Desktop Entry", "Categories", NULL, NULL);
  g_assert_nonnull (categories);
  g_assert_cmpstr (categories[0], ==, "Game");

  g_assert_false (g_key_file_has_key (keys, "Desktop Entry", "StartupWMClass", NULL));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/unit/desktop-entry/valid", test_desktop_entry);
  return g_test_run ();
}
