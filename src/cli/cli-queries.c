/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "app/context.h"
#include "app/errors.h"
#include "download/download.h"
#include "java/java-download.h"
#include "loaders/loaders.h"
#include "minecraft/minecraft-versions.h"
#include "instance/instance-manager.h"
#include "java/java.h"
#include "minecraft/nbt.h"
#include "modpack/modpack.h"

#include <json-glib/json-glib.h>
#include <stdio.h>

/* Bash reads NUL-delimited fields so names and paths can contain whitespace. */
static void
print_completion_field (const char *value)
{
  fputs (value != NULL ? value : "", stdout);
  fputc ('\0', stdout);
}

int
cli_complete_catalog (const char *catalog)
{
  if (g_str_has_prefix (catalog, "loader:"))
    {
      g_auto (GStrv) parts = g_strsplit (catalog + strlen ("loader:"), ":", 2);
      NuvashaLauncherLoader loader;
      if (g_strv_length (parts) != 2 || *parts[1] == '\0' ||
          !nuvashalauncher_loader_from_string (parts[0], &loader))
        return 2;

      g_autoptr (GPtrArray) versions = nuvashalauncher_loaders_versions_cached (loader, parts[1]);
      if (versions == NULL)
        return 1;

      for (guint i = 0; i < versions->len; i++)
        {
          const NuvashaLauncherLoaderVersion *version = g_ptr_array_index (versions, i);
          print_completion_field (version->version);
        }
      return 0;
    }

  gboolean java = g_str_equal (catalog, "java");
  if (!java && !g_str_equal (catalog, "minecraft"))
    return 2;

  const char *url = java ? NUVASHALAUNCHER_ADOPTIUM_API_BASE "/info/available_releases"
                         : NUVASHALAUNCHER_VERSION_MANIFEST_URL;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_read_cached_json (url);
  JsonNode *root = parser != NULL ? json_parser_get_root (parser) : NULL;
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return 1;

  JsonObject *object = json_node_get_object (root);
  JsonNode *member = json_object_get_member (object, java ? "available_releases" : "versions");
  if (member == NULL || !JSON_NODE_HOLDS_ARRAY (member))
    return 1;

  JsonArray *entries = json_node_get_array (member);
  for (guint i = 0; i < json_array_get_length (entries); i++)
    {
      JsonNode *entry = json_array_get_element (entries, i);
      if (java && JSON_NODE_HOLDS_VALUE (entry) && json_node_get_value_type (entry) == G_TYPE_INT64)
        {
          gint64 major = json_node_get_int (entry);
          if (major >= 8 && major <= 1000)
            {
              g_autofree char *major_str = g_strdup_printf ("%" G_GINT64_FORMAT, major);
              print_completion_field (major_str);
            }
        }
      else if (!java && JSON_NODE_HOLDS_OBJECT (entry))
        {
          JsonNode *id = json_object_get_member (json_node_get_object (entry), "id");
          if (id != NULL && JSON_NODE_HOLDS_VALUE (id) && json_node_get_value_type (id) == G_TYPE_STRING)
            print_completion_field (json_node_get_string (id));
        }
    }
  return 0;
}

int
cli_list_instances (CliListFormat format)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_instance_manager_load (manager, &error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (error));
      return 1;
    }

  GListModel *instances =
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (manager));
  guint count = g_list_model_get_n_items (instances);

  if (format == CLI_LIST_COMPLETION)
    {
      for (guint i = 0; i < count; i++)
        {
          g_autoptr (NuvashaLauncherInstance) instance = g_list_model_get_item (instances, i);
          g_autofree char *name = NULL;
          g_autofree char *version = NULL;
          g_autofree char *loader_version = NULL;
          NuvashaLauncherLoader loader;

          g_object_get (instance, "name", &name, "minecraft-version", &version,
                        "loader", &loader, "loader-version", &loader_version, NULL);
          print_completion_field (nuvashalauncher_instance_get_id (instance));
          print_completion_field (name);
          print_completion_field (version);
          print_completion_field (nuvashalauncher_loader_to_string (loader));
          print_completion_field (loader_version);
        }
      return 0;
    }

  if (format == CLI_LIST_JSON)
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
          g_autofree char *account_id = NULL;
          NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
          guint memory_mib = 0;
          guint min_memory_mib = 0;
          guint permgen_mib = 0;
          guint64 play_time = 0;
          gint64 last_played = 0;

          g_object_get (instance,
                        "name", &name,
                        "minecraft-version", &mc_version,
                        "loader", &loader,
                        "loader-version", &loader_version,
                        "directory", &directory,
                        "account-id", &account_id,
                        "memory-mib", &memory_mib,
                        "min-memory-mib", &min_memory_mib,
                        "permgen-mib", &permgen_mib,
                        "play-seconds", &play_time,
                        "last-played-at", &last_played,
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
          if (account_id != NULL && account_id[0] != '\0')
            {
              json_builder_set_member_name (builder, "account_id");
              json_builder_add_string_value (builder, account_id);
            }
          json_builder_set_member_name (builder, "memory_mib");
          json_builder_add_int_value (builder, (gint64) memory_mib);
          json_builder_set_member_name (builder, "min_memory_mib");
          json_builder_add_int_value (builder, (gint64) min_memory_mib);
          json_builder_set_member_name (builder, "permgen_mib");
          json_builder_add_int_value (builder, (gint64) permgen_mib);
          json_builder_set_member_name (builder, "play_seconds");
          json_builder_add_int_value (builder, (gint64) play_time);
          if (last_played > 0)
            {
              g_autoptr (GDateTime) dt = g_date_time_new_from_unix_utc (last_played);
              if (dt != NULL)
                {
                  g_autofree char *iso = g_date_time_format_iso8601 (dt);
                  if (iso != NULL)
                    {
                      json_builder_set_member_name (builder, "last_played_at");
                      json_builder_add_string_value (builder, iso);
                    }
                }
            }
          if (directory != NULL)
            {
              g_autoptr (NuvashaLauncherModpackMetadata) mp =
                nuvashalauncher_modpack_metadata_read (directory);
              if (mp != NULL)
                {
                  json_builder_set_member_name (builder, "modpack");
                  json_builder_begin_object (builder);
                  if (mp->provider != NULL && *mp->provider != '\0')
                    {
                      json_builder_set_member_name (builder, "provider");
                      json_builder_add_string_value (builder, mp->provider);
                    }
                  if (mp->name != NULL && *mp->name != '\0')
                    {
                      json_builder_set_member_name (builder, "name");
                      json_builder_add_string_value (builder, mp->name);
                    }
                  if (mp->project_id != NULL && *mp->project_id != '\0')
                    {
                      json_builder_set_member_name (builder, "project_id");
                      json_builder_add_string_value (builder, mp->project_id);
                    }
                  if (mp->version_id != NULL && *mp->version_id != '\0')
                    {
                      json_builder_set_member_name (builder, "version_id");
                      json_builder_add_string_value (builder, mp->version_id);
                    }
                  if (mp->version_name != NULL && *mp->version_name != '\0')
                    {
                      json_builder_set_member_name (builder, "version_name");
                      json_builder_add_string_value (builder, mp->version_name);
                    }
                  json_builder_end_object (builder);
                }
            }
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
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherInstanceManager *manager = nuvashalauncher_context_get_instances (ctx);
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
cli_list_worlds (const char *instance_key, CliListFormat format)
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

  if (format == CLI_LIST_COMPLETION)
    {
      for (guint i = 0; i < folders->len; i++)
        print_completion_field (g_ptr_array_index (folders, i));
      return 0;
    }

  if (format == CLI_LIST_JSON)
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
cli_list_servers (const char *instance_key, CliListFormat format)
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

  if (format == CLI_LIST_COMPLETION)
    {
      for (guint i = 0; i < ips->len; i++)
        print_completion_field (g_ptr_array_index (ips, i));
      return 0;
    }

  if (format == CLI_LIST_JSON)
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
  NuvashaLauncherAccount *name_match = NULL;
  guint name_matches = 0;

  for (guint i = 0; i < nuvashalauncher_accounts_count (accounts); i++)
    {
      NuvashaLauncherAccount *account =
        g_ptr_array_index (nuvashalauncher_accounts_list (accounts), i);
      if (g_strcmp0 (account->id, key) == 0 ||
          g_strcmp0 (account->uuid, key) == 0)
        return account;
      if (g_strcmp0 (account->name, key) == 0)
        {
          name_match = account;
          name_matches++;
        }
    }

  if (name_matches > 1)
    {
      g_printerr ("Error: account name '%s' is ambiguous (%u matches); use its UUID or ID.\n",
                  key, name_matches);
      return NULL;
    }

  return name_match;
}

int
cli_list_accounts (CliListFormat format)
{
  g_autoptr (NuvashaLauncherContext) ctx = nuvashalauncher_context_new ();
  NuvashaLauncherAccounts *accounts = nuvashalauncher_context_get_accounts (ctx);
  g_autoptr (GError) load_error = NULL;
  if (!nuvashalauncher_accounts_load_sync (accounts, &load_error))
    {
      g_printerr ("%s\n", nuvashalauncher_error_message (load_error));
      return 1;
    }
  const char *active_id = nuvashalauncher_accounts_get_active_id (accounts);
  guint count = nuvashalauncher_accounts_count (accounts);

  if (format == CLI_LIST_COMPLETION)
    {
      GPtrArray *records = nuvashalauncher_accounts_list (accounts);
      for (guint i = 0; i < records->len; i++)
        {
          NuvashaLauncherAccount *account = g_ptr_array_index (records, i);
          print_completion_field (account->name);
          print_completion_field (account->uuid);
          print_completion_field (account->id);
        }
      return 0;
    }

  if (format == CLI_LIST_JSON)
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

  int sig = scope != NULL ? cli_run_scope_loop (loop, &scope) : 0;
  g_clear_pointer (&scope, nuvashalauncher_task_scope_unref);
  g_main_loop_unref (loop);

  if (sig != 0)
    {
      g_clear_error (&data.error);
      g_clear_pointer (&data.javas, g_ptr_array_unref);
      return 128 + sig;
    }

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
