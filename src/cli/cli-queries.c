/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "errors.h"
#include "instance-manager.h"
#include "java.h"
#include "nbt.h"

#include <json-glib/json-glib.h>
#include <stdio.h>

int
cli_list_instances (gboolean json_output)
{
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  GListModel *instances =
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager));
  guint count = g_list_model_get_n_items (instances);

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_array (builder);
      for (guint i = 0; i < count; i++)
        {
          g_autoptr (NuvashaLauncherInstance) instance =
            g_list_model_get_item (instances, i);
          const char *id = nuvashalauncher_instance_get_id (instance);
          g_autofree char *name = NULL;
          g_autofree char *mc_version = NULL;
          g_autofree char *loader_version = NULL;
          g_autofree char *directory = NULL;
          NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

          g_object_get (instance,
                        "name", &name,
                        "minecraft-version", &mc_version,
                        "loader", &loader,
                        "loader-version", &loader_version,
                        "directory", &directory,
                        NULL);

          json_builder_begin_object (builder);
          json_builder_set_member_name (builder, "id");
          json_builder_add_string_value (builder, id != NULL ? id : "");
          json_builder_set_member_name (builder, "name");
          json_builder_add_string_value (builder, name != NULL ? name : "");
          json_builder_set_member_name (builder, "minecraft_version");
          json_builder_add_string_value (builder, mc_version != NULL ? mc_version : "");
          json_builder_set_member_name (builder, "loader");
          json_builder_add_string_value (builder, nuvashalauncher_loader_to_string (loader));
          if (loader_version != NULL)
            {
              json_builder_set_member_name (builder, "loader_version");
              json_builder_add_string_value (builder, loader_version);
            }
          json_builder_set_member_name (builder, "directory");
          json_builder_add_string_value (builder, directory != NULL ? directory : "");
          json_builder_end_object (builder);
        }
      json_builder_end_array (builder);
      cli_print_json_builder (builder);
      return 0;
    }

  g_print ("%-36s  %-24s  %-10s  %s\n", "UUID", "NAME", "VERSION", "LOADER");
  for (guint i = 0; i < count; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (instances, i);
      const char *id = nuvashalauncher_instance_get_id (instance);
      g_autofree char *name = NULL;
      g_autofree char *mc_version = NULL;
      NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

      g_object_get (instance,
                    "name", &name,
                    "minecraft-version", &mc_version,
                    "loader", &loader,
                    NULL);
      g_print ("%-36s  %-24s  %-10s  %s\n",
               id != NULL ? id : "",
               name != NULL ? name : "",
               mc_version != NULL ? mc_version : "",
               nuvashalauncher_loader_to_string (loader));
    }

  return 0;
}

static char *
find_instance_directory (const char *key)
{
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return NULL;
    }

  NuvashaLauncherInstance *instance =
    nuvashalauncher_instance_manager_find (manager, key, &error);
  if (instance == NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return NULL;
    }

  char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  return directory;
}

int
cli_list_worlds (const char *instance_key, gboolean json_output)
{
  g_autofree char *instance_dir = find_instance_directory (instance_key);
  if (instance_dir == NULL)
    return 1;

  g_autofree char *saves_dir = g_build_filename (instance_dir, "saves", NULL);
  g_autoptr (GPtrArray) folders = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);

  if (g_file_test (saves_dir, G_FILE_TEST_IS_DIR))
    {
      g_autoptr (GDir) dir = g_dir_open (saves_dir, 0, NULL);
      const char *entry = NULL;

      while (dir != NULL && (entry = g_dir_read_name (dir)) != NULL)
        {
          g_autofree char *world_dir = g_build_filename (saves_dir, entry, NULL);
          g_autofree char *level_dat = g_build_filename (world_dir, "level.dat", NULL);
          if (!g_file_test (world_dir, G_FILE_TEST_IS_DIR) ||
              !g_file_test (level_dat, G_FILE_TEST_IS_REGULAR))
            continue;

          g_autoptr (NuvashaLauncherNbtTag) root =
            nuvashalauncher_nbt_parse_file (level_dat, NULL);
          NuvashaLauncherNbtTag *data =
            root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;
          const char *level_name =
            data != NULL ? nuvashalauncher_nbt_compound_get_string (data, "LevelName") : NULL;

          g_ptr_array_add (folders, g_strdup (entry));
          g_ptr_array_add (names, g_strdup (level_name != NULL && *level_name != '\0'
                                            ? level_name : entry));
        }
    }

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_array (builder);
      for (guint i = 0; i < folders->len; i++)
        {
          json_builder_begin_object (builder);
          json_builder_set_member_name (builder, "folder");
          json_builder_add_string_value (builder, g_ptr_array_index (folders, i));
          json_builder_set_member_name (builder, "name");
          json_builder_add_string_value (builder, g_ptr_array_index (names, i));
          json_builder_end_object (builder);
        }
      json_builder_end_array (builder);
      cli_print_json_builder (builder);
      return 0;
    }

  g_print ("%-32s  %s\n", "FOLDER", "NAME");
  for (guint i = 0; i < folders->len; i++)
    g_print ("%-32s  %s\n",
             (const char *) g_ptr_array_index (folders, i),
             (const char *) g_ptr_array_index (names, i));
  return 0;
}

int
cli_list_servers (const char *instance_key, gboolean json_output)
{
  g_autofree char *instance_dir = find_instance_directory (instance_key);
  if (instance_dir == NULL)
    return 1;

  g_autofree char *servers_dat = g_build_filename (instance_dir, "servers.dat", NULL);
  g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) ips = g_ptr_array_new_with_free_func (g_free);

  if (g_file_test (servers_dat, G_FILE_TEST_IS_REGULAR))
    {
      g_autoptr (NuvashaLauncherNbtTag) root =
        nuvashalauncher_nbt_parse_file (servers_dat, NULL);
      NuvashaLauncherNbtTag *list =
        root != NULL ? nuvashalauncher_nbt_compound_get (root, "servers") : NULL;

      if (list != NULL && list->type == NUVASHALAUNCHER_NBT_LIST &&
          list->v_list.items != NULL)
        {
          for (guint i = 0; i < list->v_list.items->len; i++)
            {
              NuvashaLauncherNbtTag *item = g_ptr_array_index (list->v_list.items, i);
              if (item->type != NUVASHALAUNCHER_NBT_COMPOUND)
                continue;
              const char *name = nuvashalauncher_nbt_compound_get_string (item, "name");
              const char *ip = nuvashalauncher_nbt_compound_get_string (item, "ip");
              g_ptr_array_add (names, g_strdup (name != NULL ? name : ""));
              g_ptr_array_add (ips, g_strdup (ip != NULL ? ip : ""));
            }
        }
    }

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_array (builder);
      for (guint i = 0; i < ips->len; i++)
        {
          json_builder_begin_object (builder);
          json_builder_set_member_name (builder, "name");
          json_builder_add_string_value (builder, g_ptr_array_index (names, i));
          json_builder_set_member_name (builder, "ip");
          json_builder_add_string_value (builder, g_ptr_array_index (ips, i));
          json_builder_end_object (builder);
        }
      json_builder_end_array (builder);
      cli_print_json_builder (builder);
      return 0;
    }

  g_print ("%-32s  %s\n", "NAME", "ADDRESS");
  for (guint i = 0; i < ips->len; i++)
    g_print ("%-32s  %s\n",
             (const char *) g_ptr_array_index (names, i),
             (const char *) g_ptr_array_index (ips, i));
  return 0;
}

NuvashaLauncherAccount *
cli_find_account (NuvashaLauncherAccounts *accounts, const char *key)
{
  for (guint i = 0; i < nuvashalauncher_accounts_count (accounts); i++)
    {
      NuvashaLauncherAccount *account =
        g_ptr_array_index (nuvashalauncher_accounts_list (accounts), i);
      if (g_strcmp0 (account->id, key) == 0 ||
          g_strcmp0 (account->uuid, key) == 0 ||
          g_strcmp0 (account->name, key) == 0)
        return account;
    }
  return NULL;
}

int
cli_list_accounts (gboolean json_output)
{
  g_autoptr (NuvashaLauncherAccounts) accounts = nuvashalauncher_accounts_new ();
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    g_printerr ("warning: %s\n", nuvashalauncher_error_message (load_error));
  const char *active_id = nuvashalauncher_accounts_get_active_id (accounts);
  guint count = nuvashalauncher_accounts_count (accounts);

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_array (builder);
      for (guint i = 0; i < count; i++)
        {
          NuvashaLauncherAccount *account =
            g_ptr_array_index (nuvashalauncher_accounts_list (accounts), i);
          gboolean active = g_strcmp0 (account->id, active_id) == 0;

          json_builder_begin_object (builder);
          json_builder_set_member_name (builder, "id");
          json_builder_add_string_value (builder, account->id != NULL ? account->id : "");
          json_builder_set_member_name (builder, "uuid");
          json_builder_add_string_value (builder, account->uuid != NULL ? account->uuid : "");
          json_builder_set_member_name (builder, "name");
          json_builder_add_string_value (builder, account->name != NULL ? account->name : "");
          json_builder_set_member_name (builder, "type");
          json_builder_add_string_value (
            builder,
            account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT ? "microsoft" : "offline");
          json_builder_set_member_name (builder, "active");
          json_builder_add_boolean_value (builder, active);
          json_builder_end_object (builder);
        }
      json_builder_end_array (builder);
      cli_print_json_builder (builder);
      return 0;
    }

  g_print ("%-36s  %-18s  %s\n", "UUID", "NAME", "TYPE");
  for (guint i = 0; i < count; i++)
    {
      NuvashaLauncherAccount *account =
        g_ptr_array_index (nuvashalauncher_accounts_list (accounts), i);
      g_print ("%-36s  %-18s  %s%s\n",
               account->uuid != NULL ? account->uuid : "",
               account->name != NULL ? account->name : "",
               nuvashalauncher_account_type_name (account->type),
               g_strcmp0 (account->id, active_id) == 0 ? "  *" : "");
    }
  return 0;
}

typedef struct {
  GMainLoop *loop;
  GPtrArray *javas;
  GError *error;
} ListJavaData;

static void
on_cli_java_detect_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  ListJavaData *data = user_data;
  data->javas = nuvashalauncher_java_detect_finish (result, &data->error);
  g_main_loop_quit (data->loop);
}

int
cli_list_java (gboolean json_output)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);
  ListJavaData data = { loop, NULL, NULL };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_java_detect_async (on_cli_java_detect_ready, &data);

  g_main_loop_run (loop);
  if (scope != NULL)
    nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (loop);

  if (data.error != NULL)
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (data.error));
      g_clear_error (&data.error);
      g_clear_pointer (&data.javas, g_ptr_array_unref);
      return 1;
    }

  if (json_output)
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      json_builder_begin_array (builder);
      for (guint i = 0; data.javas != NULL && i < data.javas->len; i++)
        {
          NuvashaLauncherJava *j = g_ptr_array_index (data.javas, i);
          json_builder_begin_object (builder);
          json_builder_set_member_name (builder, "major");
          json_builder_add_int_value (builder, j->major_version);
          json_builder_set_member_name (builder, "vendor");
          json_builder_add_string_value (builder, j->vendor != NULL ? j->vendor : "");
          json_builder_set_member_name (builder, "arch");
          json_builder_add_string_value (builder, j->arch != NULL ? j->arch : "");
          json_builder_set_member_name (builder, "headless");
          json_builder_add_boolean_value (builder, j->headless);
          json_builder_set_member_name (builder, "path");
          json_builder_add_string_value (builder, j->executable != NULL ? j->executable : "");
          json_builder_end_object (builder);
        }
      json_builder_end_array (builder);
      cli_print_json_builder (builder);
      g_clear_pointer (&data.javas, g_ptr_array_unref);
      return 0;
    }

  g_print ("%-8s  %-18s  %-10s  %s\n", "VERSION", "VENDOR", "STATUS", "PATH");
  for (guint i = 0; data.javas != NULL && i < data.javas->len; i++)
    {
      NuvashaLauncherJava *j = g_ptr_array_index (data.javas, i);
      g_print ("%-8d  %-18s  %-10s  %s\n",
               j->major_version,
               j->vendor != NULL ? j->vendor : "",
               j->headless ? "headless" : "ok",
               j->executable != NULL ? j->executable : "");
    }
  g_clear_pointer (&data.javas, g_ptr_array_unref);
  return 0;
}
