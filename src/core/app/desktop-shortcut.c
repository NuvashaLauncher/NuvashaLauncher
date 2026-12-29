/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "util/task.h"
#include "desktop-shortcut.h"
#include "util/fs.h"

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

#define PORTAL_DYNAMIC_LAUNCHER_IFACE "org.freedesktop.portal.DynamicLauncher"
#define PORTAL_REQUEST_IFACE "org.freedesktop.portal.Request"

static gboolean
is_running_in_flatpak (void)
{
  return g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS);
}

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
resolve_launcher_exec_prefix (gboolean for_portal)
{
  if (for_portal)
    return g_strdup ("nuvashalauncher");

  if (is_running_in_flatpak ())
    return g_strdup ("flatpak run " NUVASHALAUNCHER_APP_ID);

  g_autofree char *exe = g_file_read_link ("/proc/self/exe", NULL);
  if (exe != NULL && exe[0] == '/' && g_file_test (exe, G_FILE_TEST_IS_EXECUTABLE))
    return desktop_exec_quote (exe);

  return g_strdup ("nuvashalauncher");
}

static char *
desktop_shortcut_format_internal (NuvashaLauncherInstance *instance,
                                  const char              *shortcut_name,
                                  const char              *target_world,
                                  const char              *target_server,
                                  const char              *offline_username,
                                  gboolean                 for_portal)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), NULL);

  g_autofree char *inst_name = NULL;
  g_autofree char *icon = NULL;
  const char *id = nuvashalauncher_instance_get_id (instance);

  g_object_get (instance, "name", &inst_name, "icon", &icon, NULL);

  const char *display_name = (shortcut_name != NULL && shortcut_name[0] != '\0')
    ? shortcut_name
    : (inst_name != NULL && inst_name[0] != '\0' ? inst_name : "Minecraft");

  g_autofree char *exec_prefix = resolve_launcher_exec_prefix (for_portal);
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
    ? icon : NUVASHALAUNCHER_APP_ID;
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

char *
nuvashalauncher_desktop_shortcut_format (NuvashaLauncherInstance *instance,
                                         const char              *shortcut_name,
                                         const char              *target_world,
                                         const char              *target_server,
                                         const char              *offline_username)
{
  return desktop_shortcut_format_internal (
    instance, shortcut_name, target_world, target_server, offline_username, FALSE);
}

char *
nuvashalauncher_desktop_shortcut_format_for_portal (NuvashaLauncherInstance *instance,
                                                    const char              *shortcut_name,
                                                    const char              *target_world,
                                                    const char              *target_server,
                                                    const char              *offline_username)
{
  return desktop_shortcut_format_internal (
    instance, shortcut_name, target_world, target_server, offline_username, TRUE);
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
                    char      **out_path,
                    GError    **error)
{
  if (!nuvashalauncher_fs_make_directory (dir, 0755, error))
    return FALSE;

  g_autofree char *path = g_build_filename (dir, filename, NULL);
  if (!nuvashalauncher_fs_replace_contents (path, contents, -1, 0644, error))
    return FALSE;

  if (out_path != NULL)
    {
      g_free (*out_path);
      *out_path = g_steal_pointer (&path);
    }
  return TRUE;
}

static char *
applications_directory (void)
{
  if (g_file_test ("/.flatpak-info", G_FILE_TEST_EXISTS))
    return g_build_filename (g_get_home_dir (), ".local", "share", "applications", NULL);
  return g_build_filename (g_get_user_data_dir (), "applications", NULL);
}

gboolean
nuvashalauncher_desktop_shortcut_create (NuvashaLauncherInstance *instance,
                                         const char              *shortcut_name,
                                         const char              *target_world,
                                         const char              *target_server,
                                         const char              *offline_username,
                                         char                   **out_path,
                                         GError                 **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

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

  g_autofree char *apps_dir = applications_directory ();
  if (!write_desktop_file (apps_dir, filename, contents, out_path, error))
    {
      if (out_path != NULL)
        g_clear_pointer (out_path, g_free);
      return FALSE;
    }

  return TRUE;
}

static int
cmp_shortcut_key (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(const char * const *) a, *(const char * const *) b);
}

static GHashTable *
portal_shortcuts_load_map (const char *path)
{
  GHashTable *map = g_hash_table_new_full (
    g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_ptr_array_unref);

  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    return map;

  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_file (parser, path, NULL))
    return map;

  JsonNode *root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return map;

  JsonObject *root_obj = json_node_get_object (root);
  JsonObject *entries = root_obj;
  if (json_object_has_member (root_obj, "shortcuts"))
    {
      JsonNode *shortcuts_node = json_object_get_member (root_obj, "shortcuts");
      if (shortcuts_node == NULL || !JSON_NODE_HOLDS_OBJECT (shortcuts_node))
        return map;
      entries = json_node_get_object (shortcuts_node);
    }

  g_autoptr (GList) members = json_object_get_members (entries);
  for (GList *l = members; l != NULL; l = l->next)
    {
      const char *key = l->data;
      if (entries == root_obj && g_strcmp0 (key, "schema_version") == 0)
        continue;
      JsonNode *member = json_object_get_member (entries, key);
      if (member == NULL || !JSON_NODE_HOLDS_ARRAY (member))
        continue;
      JsonArray *arr = json_node_get_array (member);
      GPtrArray *list = g_ptr_array_new_with_free_func (g_free);
      guint len = json_array_get_length (arr);
      for (guint i = 0; i < len; i++)
        {
          const char *item = json_array_get_string_element (arr, i);
          if (item != NULL && *item != '\0')
            g_ptr_array_add (list, g_strdup (item));
        }
      g_hash_table_insert (map, g_strdup (key), list);
    }

  return map;
}

static void
portal_shortcuts_save_map (const char *path, GHashTable *map)
{
  g_autoptr (GPtrArray) sorted_keys = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer k = NULL;
  gpointer v = NULL;
  g_hash_table_iter_init (&iter, map);
  while (g_hash_table_iter_next (&iter, &k, &v))
    g_ptr_array_add (sorted_keys, k);
  g_ptr_array_sort (sorted_keys, cmp_shortcut_key);

  g_autoptr (JsonBuilder) builder = json_builder_new ();
  json_builder_begin_object (builder);
  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, 1);
  json_builder_set_member_name (builder, "shortcuts");
  json_builder_begin_object (builder);
  for (guint i = 0; i < sorted_keys->len; i++)
    {
      const char *instance_key = g_ptr_array_index (sorted_keys, i);
      GPtrArray *list = g_hash_table_lookup (map, instance_key);
      if (list == NULL || list->len == 0)
        continue;
      json_builder_set_member_name (builder, instance_key);
      json_builder_begin_array (builder);
      for (guint j = 0; j < list->len; j++)
        json_builder_add_string_value (builder, g_ptr_array_index (list, j));
      json_builder_end_array (builder);
    }
  json_builder_end_object (builder);
  json_builder_end_object (builder);

  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = json_builder_get_root (builder);
  json_generator_set_pretty (gen, TRUE);
  json_generator_set_indent (gen, 2);
  json_generator_set_root (gen, root);
  gsize len = 0;
  g_autofree char *data = json_generator_to_data (gen, &len);
  if (data == NULL)
    return;

  g_autofree char *dir = g_path_get_dirname (path);
  if (nuvashalauncher_fs_make_directory (dir, 0755, NULL))
    nuvashalauncher_fs_replace_contents (path, data, (gssize) len, 0644, NULL);
}

static void
portal_shortcuts_record (const char *instance_id, const char *desktop_file_id)
{
  if (instance_id == NULL || *instance_id == '\0' ||
      desktop_file_id == NULL || *desktop_file_id == '\0')
    return;

  g_autofree char *path = nuvashalauncher_data_get_portal_shortcuts_file ();
  g_autoptr (GHashTable) map = portal_shortcuts_load_map (path);

  GPtrArray *ids = g_hash_table_lookup (map, instance_id);
  if (ids == NULL)
    {
      ids = g_ptr_array_new_with_free_func (g_free);
      g_hash_table_insert (map, g_strdup (instance_id), ids);
    }
  gboolean found = FALSE;
  for (guint i = 0; i < ids->len; i++)
    if (g_strcmp0 (g_ptr_array_index (ids, i), desktop_file_id) == 0)
      {
        found = TRUE;
        break;
      }
  if (!found)
    g_ptr_array_add (ids, g_strdup (desktop_file_id));

  portal_shortcuts_save_map (path, map);
}

static guint
portal_shortcuts_remove_for_instance (const char *instance_id)
{
  g_autofree char *path = nuvashalauncher_data_get_portal_shortcuts_file ();
  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    return 0;

  g_autoptr (GHashTable) map = portal_shortcuts_load_map (path);
  GPtrArray *ids = g_hash_table_lookup (map, instance_id);
  if (ids == NULL)
    return 0;

  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  guint removed = 0;

  if (bus != NULL)
    {
      for (guint i = 0; i < ids->len; i++)
        {
          const char *desktop_id = g_ptr_array_index (ids, i);
          if (desktop_id == NULL || *desktop_id == '\0')
            continue;
          GVariantBuilder opts;
          g_variant_builder_init (&opts, G_VARIANT_TYPE_VARDICT);
          g_autoptr (GVariant) reply = g_dbus_connection_call_sync (
            bus, NUVASHALAUNCHER_PORTAL_BUS_NAME, NUVASHALAUNCHER_PORTAL_OBJECT_PATH, PORTAL_DYNAMIC_LAUNCHER_IFACE,
            "Uninstall", g_variant_new ("(s@a{sv})", desktop_id, g_variant_builder_end (&opts)),
            NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
          if (reply != NULL)
            removed++;
        }
    }

  g_hash_table_remove (map, instance_id);
  portal_shortcuts_save_map (path, map);
  return removed;
}

typedef struct {
  NuvashaLauncherInstance *instance;
  char *shortcut_name;
  char *target_world;
  char *target_server;
  char *offline_username;
  char *desktop_file_id;
  char *instance_id;
  GDBusConnection *bus;
  guint response_sub_id;
  GTask *task;
} ShortcutAsyncOp;

static void
shortcut_async_op_free (gpointer data)
{
  ShortcutAsyncOp *op = data;
  if (op == NULL)
    return;
  if (op->bus != NULL && op->response_sub_id != 0)
    g_dbus_connection_signal_unsubscribe (op->bus, op->response_sub_id);
  g_clear_object (&op->bus);
  g_clear_object (&op->instance);
  g_clear_object (&op->task);
  g_free (op->shortcut_name);
  g_free (op->target_world);
  g_free (op->target_server);
  g_free (op->offline_username);
  g_free (op->desktop_file_id);
  g_free (op->instance_id);
  g_free (op);
}

static void
native_shortcut_thread (GTask        *task,
                        gpointer      source_object G_GNUC_UNUSED,
                        gpointer      task_data,
                        GCancellable *cancellable G_GNUC_UNUSED)
{
  ShortcutAsyncOp *op = task_data;
  g_autoptr (GError) error = NULL;
  char *out_path = NULL;

  if (nuvashalauncher_desktop_shortcut_create (
        op->instance, op->shortcut_name, op->target_world,
        op->target_server, op->offline_username, &out_path, &error))
    g_task_return_pointer (task, out_path, g_free);
  else
    g_task_return_error (task, g_steal_pointer (&error));
}

static gboolean
portal_call_succeeded (ShortcutAsyncOp *op, GObject *source, GAsyncResult *result)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply =
    g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (reply == NULL)
    {
      g_task_return_error (op->task, g_steal_pointer (&error));
      shortcut_async_op_free (op);
      return FALSE;
    }
  return TRUE;
}

static void
on_portal_install_done (GObject      *source,
                        GAsyncResult *result,
                        gpointer      user_data)
{
  ShortcutAsyncOp *op = user_data;
  if (!portal_call_succeeded (op, source, result))
    return;

  portal_shortcuts_record (op->instance_id, op->desktop_file_id);
  g_task_return_pointer (op->task, g_strdup (op->desktop_file_id), g_free);
  shortcut_async_op_free (op);
}

static void
on_portal_prepare_response (GDBusConnection *bus,
                            const char      *sender_name G_GNUC_UNUSED,
                            const char      *object_path G_GNUC_UNUSED,
                            const char      *interface_name G_GNUC_UNUSED,
                            const char      *signal_name G_GNUC_UNUSED,
                            GVariant        *parameters,
                            gpointer         user_data)
{
  ShortcutAsyncOp *op = user_data;
  guint32 response = 2;
  g_autoptr (GVariant) results = NULL;

  if (op->response_sub_id != 0)
    {
      g_dbus_connection_signal_unsubscribe (bus, op->response_sub_id);
      op->response_sub_id = 0;
    }

  g_variant_get (parameters, "(u@a{sv})", &response, &results);
  if (response == 1)
    {
      g_task_return_new_error (op->task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "shortcut creation cancelled");
      shortcut_async_op_free (op);
      return;
    }
  if (response != 0)
    {
      g_task_return_new_error (op->task, G_IO_ERROR, G_IO_ERROR_FAILED,
                               "DynamicLauncher portal rejected shortcut creation");
      shortcut_async_op_free (op);
      return;
    }

  const char *token = NULL;
  const char *chosen_name = NULL;
  g_variant_lookup (results, "token", "&s", &token);
  g_variant_lookup (results, "name", "&s", &chosen_name);
  if (token == NULL || *token == '\0')
    {
      g_task_return_new_error (op->task, G_IO_ERROR, G_IO_ERROR_FAILED,
                               "DynamicLauncher portal returned no install token");
      shortcut_async_op_free (op);
      return;
    }

  g_autofree char *desktop_entry = desktop_shortcut_format_internal (
    op->instance,
    (chosen_name != NULL && *chosen_name != '\0') ? chosen_name : op->shortcut_name,
    op->target_world, op->target_server, op->offline_username, TRUE);

  GVariantBuilder opts;
  g_variant_builder_init (&opts, G_VARIANT_TYPE_VARDICT);
  g_dbus_connection_call (
    bus, NUVASHALAUNCHER_PORTAL_BUS_NAME, NUVASHALAUNCHER_PORTAL_OBJECT_PATH, PORTAL_DYNAMIC_LAUNCHER_IFACE,
    "Install",
    g_variant_new ("(sss@a{sv})", token, op->desktop_file_id,
                   desktop_entry != NULL ? desktop_entry : "",
                   g_variant_builder_end (&opts)),
    NULL, G_DBUS_CALL_FLAGS_NONE, -1,
    g_task_get_cancellable (op->task), on_portal_install_done, op);
}

static void
on_portal_prepare_called (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  ShortcutAsyncOp *op = user_data;
  portal_call_succeeded (op, source, result);
}

static GVariant *
serialize_portal_icon (NuvashaLauncherInstance *instance)
{
  g_autofree char *icon_path = NULL;
  g_object_get (instance, "icon", &icon_path, NULL);

  if (icon_path != NULL && icon_path[0] == '/' &&
      g_file_test (icon_path, G_FILE_TEST_IS_REGULAR))
    {
      g_autofree char *bytes_data = NULL;
      gsize bytes_len = 0;
      if (g_file_get_contents (icon_path, &bytes_data, &bytes_len, NULL) &&
          bytes_len > 0 && bytes_len <= 1024 * 1024)
        {
          g_autoptr (GBytes) bytes = g_bytes_new_take (g_steal_pointer (&bytes_data), bytes_len);
          g_autoptr (GIcon) icon = g_bytes_icon_new (bytes);
          return g_icon_serialize (icon);
        }
    }

  g_autoptr (GIcon) themed = g_themed_icon_new (NUVASHALAUNCHER_APP_ID);
  return g_icon_serialize (themed);
}

static void
on_portal_bus_ready (GObject      *source G_GNUC_UNUSED,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  ShortcutAsyncOp *op = user_data;
  g_autoptr (GError) error = NULL;
  op->bus = g_bus_get_finish (result, &error);
  if (op->bus == NULL)
    {
      g_task_return_error (op->task, g_steal_pointer (&error));
      shortcut_async_op_free (op);
      return;
    }

  const char *unique_name = g_dbus_connection_get_unique_name (op->bus);
  g_autofree char *sender = g_strdup (unique_name != NULL && unique_name[0] == ':'
                                      ? unique_name + 1 : "nuvasha");
  g_strdelimit (sender, ".", '_');
  g_autofree char *handle_token = g_strdup_printf ("nuvasha_%u", g_random_int ());
  g_autofree char *request_path = g_strdup_printf (
    "/org/freedesktop/portal/desktop/request/%s/%s", sender, handle_token);

  op->response_sub_id = g_dbus_connection_signal_subscribe (
    op->bus, NUVASHALAUNCHER_PORTAL_BUS_NAME, PORTAL_REQUEST_IFACE, "Response",
    request_path, NULL, G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
    on_portal_prepare_response, op, NULL);

  g_autofree char *inst_name = NULL;
  g_object_get (op->instance, "name", &inst_name, NULL);
  const char *display_name = (op->shortcut_name != NULL && op->shortcut_name[0] != '\0')
    ? op->shortcut_name
    : (inst_name != NULL && inst_name[0] != '\0' ? inst_name : "Minecraft");
  g_autofree char *safe_name = desktop_single_line (display_name);

  g_autoptr (GVariant) icon_v = serialize_portal_icon (op->instance);
  GVariantBuilder opts;
  g_variant_builder_init (&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&opts, "{sv}", "handle_token", g_variant_new_string (handle_token));
  g_variant_builder_add (&opts, "{sv}", "launcher_type", g_variant_new_uint32 (1));
  g_variant_builder_add (&opts, "{sv}", "editable_name", g_variant_new_boolean (TRUE));

  g_dbus_connection_call (
    op->bus, NUVASHALAUNCHER_PORTAL_BUS_NAME, NUVASHALAUNCHER_PORTAL_OBJECT_PATH, PORTAL_DYNAMIC_LAUNCHER_IFACE,
    "PrepareInstall",
    g_variant_new ("(ssv@a{sv})", "", safe_name, icon_v, g_variant_builder_end (&opts)),
    G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, -1,
    g_task_get_cancellable (op->task), on_portal_prepare_called, op);
}

void
nuvashalauncher_desktop_shortcut_create_async (NuvashaLauncherInstance *instance,
                                               const char              *shortcut_name,
                                               const char              *target_world,
                                               const char              *target_server,
                                               const char              *offline_username,
                                               GCancellable            *cancellable,
                                               GAsyncReadyCallback      callback,
                                               gpointer                 user_data)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance));

  ShortcutAsyncOp *op = g_new0 (ShortcutAsyncOp, 1);
  op->instance = g_object_ref (instance);
  op->shortcut_name = g_strdup (shortcut_name);
  op->target_world = g_strdup (target_world);
  op->target_server = g_strdup (target_server);
  op->offline_username = g_strdup (offline_username);
  op->instance_id = g_strdup (nuvashalauncher_instance_get_id (instance));

  if (!is_running_in_flatpak ())
    {
      nuvashalauncher_task_scope_run_worker (
        nuvashalauncher_task_scope_new (NULL, cancellable, callback, user_data),
        native_shortcut_thread, op, shortcut_async_op_free);
      return;
    }

  g_autofree char *inst_name = NULL;
  g_object_get (instance, "name", &inst_name, NULL);
  const char *file_base = (shortcut_name != NULL && shortcut_name[0] != '\0')
    ? shortcut_name
    : (inst_name != NULL && inst_name[0] != '\0' ? inst_name : "instance");
  g_autofree char *raw_filename = make_shortcut_filename (
    file_base, op->instance_id, target_world, target_server, offline_username);
  op->desktop_file_id = g_strdup_printf (NUVASHALAUNCHER_APP_ID ".%s", raw_filename);
  op->task = nuvashalauncher_task_new (NULL, cancellable, callback, user_data);
  nuvashalauncher_task_scope_attach_task (op->task);

  g_bus_get (G_BUS_TYPE_SESSION, cancellable, on_portal_bus_ready, op);
}

gboolean
nuvashalauncher_desktop_shortcut_create_finish (GAsyncResult  *result,
                                                char         **out_path,
                                                GError       **error)
{
  g_return_val_if_fail (G_IS_TASK (result), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_autofree char *path = g_task_propagate_pointer (G_TASK (result), error);
  if (path == NULL)
    return FALSE;

  if (out_path != NULL)
    *out_path = g_steal_pointer (&path);
  return TRUE;
}

guint
nuvashalauncher_desktop_shortcut_remove_for_instance (const char *instance_id)
{
  if (instance_id == NULL || instance_id[0] == '\0')
    return 0;

  if (is_running_in_flatpak ())
    return portal_shortcuts_remove_for_instance (instance_id);

  g_autofree char *apps_dir = applications_directory ();
  g_autoptr (GDir) dir = g_dir_open (apps_dir, 0, NULL);
  if (dir == NULL)
    return 0;

  g_autofree char *quoted = desktop_exec_quote (instance_id);
  g_autofree char *needle = g_strdup_printf ("--launch %s", quoted);
  gsize needle_len = strlen (needle);
  guint removed = 0;

  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (!g_str_has_prefix (name, "nuvashalauncher-") ||
          !g_str_has_suffix (name, ".desktop"))
        continue;

      g_autofree char *path = g_build_filename (apps_dir, name, NULL);
      g_autoptr (GFile) file = g_file_new_for_path (path);
      if (g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) != G_FILE_TYPE_REGULAR)
        continue;

      g_autoptr (GKeyFile) kf = g_key_file_new ();
      if (!g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
        continue;

      g_autofree char *exec = g_key_file_get_string (kf, G_KEY_FILE_DESKTOP_GROUP,
                                                     G_KEY_FILE_DESKTOP_KEY_EXEC, NULL);
      if (exec == NULL)
        continue;

      const char *match = strstr (exec, needle);
      if (match == NULL)
        continue;
      char after = match[needle_len];
      if (after != '\0' && after != ' ')
        continue;

      if (g_unlink (path) == 0)
        removed++;
    }

  return removed;
}
