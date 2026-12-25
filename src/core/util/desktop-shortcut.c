/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "desktop-shortcut.h"
#include "fs.h"

#include <glib/gstdio.h>
#include <string.h>

static char *
desktop_exec_quote (const char *arg)
{
  GString *out = g_string_new ("\"");
  for (const char *p = arg; p != NULL && *p != '\0'; p++)
    {
      if (*p == '\n' || *p == '\r')
        continue;
      if (*p == '"' || *p == '`' || *p == '$' || *p == '\\')
        g_string_append_c (out, '\\');
      else if (*p == '%')
        g_string_append_c (out, '%');
      g_string_append_c (out, *p);
    }
  g_string_append_c (out, '"');
  return g_string_free (out, FALSE);
}

static char *
desktop_single_line (const char *value)
{
  GString *out = g_string_new (NULL);
  for (const char *p = value; p != NULL && *p != '\0'; p++)
    {
      if (*p == '\n' || *p == '\r')
        g_string_append_c (out, ' ');
      else
        g_string_append_c (out, *p);
    }
  return g_string_free (out, FALSE);
}

static char *
resolve_launcher_exec_prefix (void)
{
  if (g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS))
    return g_strdup ("flatpak run io.github.nuvashalauncher.nuvashalauncher");

  g_autofree char *exe = g_file_read_link ("/proc/self/exe", NULL);
  if (exe != NULL && exe[0] == '/' && g_file_test (exe, G_FILE_TEST_IS_EXECUTABLE))
    return desktop_exec_quote (exe);

  return g_strdup ("nuvashalauncher");
}

char *
nuvashalauncher_desktop_shortcut_format (NuvashaLauncherInstance *instance,
                                         const char              *shortcut_name,
                                         const char              *target_world,
                                         const char              *target_server,
                                         const char              *offline_username)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  g_autofree char *inst_name = NULL;
  g_autofree char *icon = NULL;
  const char *id = nuvashalauncher_instance_get_id (instance);

  g_object_get (instance, "name", &inst_name, "icon", &icon, NULL);

  const char *display_name = (shortcut_name != NULL && shortcut_name[0] != '\0')
    ? shortcut_name
    : (inst_name != NULL && inst_name[0] != '\0' ? inst_name : "Minecraft");

  g_autofree char *exec_prefix = resolve_launcher_exec_prefix ();
  g_autofree char *q_id = desktop_exec_quote (id != NULL ? id : "");
  g_autoptr (GString) exec_line = g_string_new (exec_prefix);
  g_string_append_printf (exec_line, " --launch %s", q_id);

  if (target_world != NULL && target_world[0] != '\0')
    {
      g_autofree char *q_world = desktop_exec_quote (target_world);
      g_string_append_printf (exec_line, " --world %s", q_world);
    }
  else if (target_server != NULL && target_server[0] != '\0')
    {
      g_autofree char *q_server = desktop_exec_quote (target_server);
      g_string_append_printf (exec_line, " --server %s", q_server);
    }

  if (offline_username != NULL && offline_username[0] != '\0')
    {
      g_autofree char *q_user = desktop_exec_quote (offline_username);
      g_string_append_printf (exec_line, " --offline --username %s", q_user);
    }

  g_autofree char *safe_name = desktop_single_line (display_name);
  g_autofree char *comment = g_strdup_printf ("Launch %s with Nuvasha Launcher", safe_name);
  const char *icon_value = (icon != NULL && icon[0] != '\0')
    ? icon : "io.github.nuvashalauncher.nuvashalauncher";
  g_autofree char *safe_icon = desktop_single_line (icon_value);

  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_TYPE,
                         G_KEY_FILE_DESKTOP_TYPE_APPLICATION);
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_VERSION, "1.0");
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_NAME, safe_name);
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_COMMENT, comment);
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_EXEC, exec_line->str);
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_ICON, safe_icon);
  g_key_file_set_boolean (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_TERMINAL, FALSE);
  g_key_file_set_string (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_CATEGORIES, "Game;");
  g_key_file_set_boolean (kf, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_STARTUP_NOTIFY, TRUE);

  return g_key_file_to_data (kf, NULL, NULL);
}

static char *
make_shortcut_filename (const char *shortcut_name,
                        const char *instance_id,
                        const char *target_world,
                        const char *target_server,
                        const char *offline_username)
{
  g_autofree char *clean = nuvashalauncher_instance_sanitize_name (
    (shortcut_name != NULL && shortcut_name[0] != '\0') ? shortcut_name : "instance");
  for (char *p = clean; *p != '\0'; p++)
    {
      if (!g_ascii_isalnum (*p) && *p != '-' && *p != '_')
        *p = '-';
    }
  g_autofree char *short_id = g_strndup (instance_id != NULL ? instance_id : "id", 8);

  g_autoptr (GChecksum) cs = g_checksum_new (G_CHECKSUM_SHA256);
  const char *fields[] = {
    shortcut_name != NULL ? shortcut_name : "",
    target_world != NULL ? target_world : "",
    target_server != NULL ? target_server : "",
    offline_username != NULL ? offline_username : "",
  };
  for (gsize i = 0; i < G_N_ELEMENTS (fields); i++)
    g_checksum_update (cs, (const guchar *) fields[i], (gssize) strlen (fields[i]) + 1);
  g_autofree char *tag = g_strndup (g_checksum_get_string (cs), 8);

  return g_strdup_printf ("nuvashalauncher-%s-%s-%s.desktop", clean, short_id, tag);
}

static gboolean
write_desktop_file (const char *dir,
                    const char *filename,
                    const char *contents,
                    gboolean    make_executable,
                    char      **out_path,
                    GError    **error)
{
  if (!nuvashalauncher_fs_make_directory (dir, 0755, error))
    return FALSE;

  g_autofree char *path = g_build_filename (dir, filename, NULL);
  if (!g_file_set_contents (path, contents, -1, error))
    return FALSE;

  if (make_executable)
    g_chmod (path, 0755);

  if (out_path != NULL)
    {
      g_free (*out_path);
      *out_path = g_steal_pointer (&path);
    }
  return TRUE;
}

gboolean
nuvashalauncher_desktop_shortcut_create (NuvashaLauncherInstance      *instance,
                                         const char                   *shortcut_name,
                                         const char                   *target_world,
                                         const char                   *target_server,
                                         const char                   *offline_username,
                                         NuvashaLauncherShortcutTarget targets,
                                         char                        **out_path,
                                         GError                      **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (targets == 0)
    targets = NUVASHALAUNCHER_SHORTCUT_APP_MENU;

  g_autofree char *contents = nuvashalauncher_desktop_shortcut_format (
    instance, shortcut_name, target_world, target_server, offline_username);
  if (contents == NULL)
    return FALSE;

  g_autofree char *inst_name = NULL;
  g_object_get (instance, "name", &inst_name, NULL);
  const char *file_base = (shortcut_name != NULL && shortcut_name[0] != '\0')
    ? shortcut_name
    : (inst_name != NULL && inst_name[0] != '\0' ? inst_name : "instance");

  g_autofree char *filename = make_shortcut_filename (
    file_base, nuvashalauncher_instance_get_id (instance),
    target_world, target_server, offline_username);

  if (out_path != NULL)
    *out_path = NULL;

  if ((targets & NUVASHALAUNCHER_SHORTCUT_APP_MENU) != 0)
    {
      g_autofree char *apps_dir = g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS)
        ? g_build_filename (g_get_home_dir (), ".local", "share", "applications", NULL)
        : g_build_filename (g_get_user_data_dir (), "applications", NULL);
      if (!write_desktop_file (apps_dir, filename, contents, FALSE, out_path, error))
        {
          if (out_path != NULL)
            g_clear_pointer (out_path, g_free);
          return FALSE;
        }
    }

  if ((targets & NUVASHALAUNCHER_SHORTCUT_DESKTOP) != 0)
    {
      const char *desktop_dir = g_get_user_special_dir (G_USER_DIRECTORY_DESKTOP);
      g_autofree char *fallback = NULL;
      if (desktop_dir == NULL || desktop_dir[0] == '\0')
        {
          fallback = g_build_filename (g_get_home_dir (), "Desktop", NULL);
          desktop_dir = fallback;
        }
      if (!write_desktop_file (desktop_dir, filename, contents, TRUE, out_path, error))
        {
          if (out_path != NULL)
            g_clear_pointer (out_path, g_free);
          return FALSE;
        }
    }

  return TRUE;
}
