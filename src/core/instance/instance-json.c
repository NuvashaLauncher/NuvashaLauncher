/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* JSON serialization and parsing for NuvashaLauncherInstance. */
#include "instance-private.h"
#include "util/settings.h"
#include <string.h>

static const char *
get_required_string (JsonObject  *object,
                     const char  *member,
                     GError     **error)
{
  JsonNode *node = json_object_get_member (object, member);

  if (node == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_MISSING_FIELD,
                   "instance is missing \"%s\"", member);
      return NULL;
    }

  if (!JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance field \"%s\" must be a string", member);
      return NULL;
    }

  return json_node_get_string (node);
}

/* Reads an optional string member: absent, null and empty all become
 * NULL, which is how the nullable fields are stored. */
static gboolean
get_optional_string (JsonObject   *object,
                     const char   *member,
                     const char  **value,
                     GError      **error)
{
  *value = NULL;

  JsonNode *node = json_object_get_member (object, member);

  if (node == NULL || JSON_NODE_HOLDS_NULL (node))
    return TRUE;

  if (!JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance field \"%s\" must be a string", member);
      return FALSE;
    }

  const char *string = json_node_get_string (node);

  if (string != NULL && string[0] != '\0')
    *value = string;

  return TRUE;
}

static gboolean
get_loader (JsonObject *object, NuvashaLauncherLoader *loader, GError **error)
{
  const char *string = get_required_string (object, "loader", error);

  if (string == NULL)
    return FALSE;

  if (!nuvashalauncher_loader_from_string (string, loader))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "unknown mod loader \"%s\"", string);
      return FALSE;
    }

  return TRUE;
}

/* "jvm_args" is optional and may be an empty string: an instance the
   * user never gave any arguments to has none, and the launcher adds
   * nothing from it. */
static gboolean
get_jvm_args (JsonObject *object, const char **jvm_args, GError **error)
{
  JsonNode *node = json_object_get_member (object, "jvm_args");

  if (node == NULL)
    {
      *jvm_args = DEFAULT_JVM_ARGS;
      return TRUE;
    }

  if (!JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance field \"jvm_args\" must be a string");
      return FALSE;
    }

  *jvm_args = json_node_get_string (node);
  return TRUE;
}

static gboolean
icon_is_relative_file_path (const char *raw_icon)
{
  if (raw_icon == NULL || *raw_icon == '\0' || g_path_is_absolute (raw_icon))
    return FALSE;

  /* Reject any ".." traversal segment. */
  const char *p = raw_icon;
  while (*p != '\0')
    {
      const char *slash = strchr (p, '/');
      gsize seg_len = slash != NULL ? (gsize) (slash - p) : strlen (p);
      if (seg_len == 2 && p[0] == '.' && p[1] == '.')
        return FALSE;
      if (slash == NULL)
        break;
      p = slash + 1;
    }

  if (strchr (raw_icon, '/') != NULL)
    return TRUE;

  static const char *const exts[] = {
    ".png", ".svg", ".jpg", ".jpeg", ".webp", ".ico", ".bmp", ".gif"
  };
  g_autofree char *lower = g_ascii_strdown (raw_icon, -1);
  for (guint i = 0; i < G_N_ELEMENTS (exts); i++)
    {
      if (g_str_has_suffix (lower, exts[i]))
        return TRUE;
    }
  return FALSE;
}

static gint64
get_nonneg_int64 (JsonObject *object, const char *member)
{
  if (!json_object_has_member (object, member))
    return 0;

  JsonNode *node = json_object_get_member (object, member);
  if (JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_INT64 &&
      json_node_get_int (node) > 0)
    return json_node_get_int (node);

  return 0;
}

static guint
get_nonneg_uint (JsonObject *object, const char *member)
{
  gint64 val = get_nonneg_int64 (object, member);

  return val > G_MAXUINT ? G_MAXUINT : (guint) val;
}

static guint
get_uint_override (JsonObject *object, const char *member, guint maximum)
{
  guint value = get_nonneg_uint (object, member);
  return value <= maximum ? value : 0;
}

static gint
get_tristate_bool (JsonObject *object, const char *member)
{
  if (!json_object_has_member (object, member))
    return -1;
  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
    return -1;
  if (json_node_get_value_type (node) == G_TYPE_BOOLEAN)
    return json_node_get_boolean (node) ? 1 : 0;
  if (json_node_get_value_type (node) == G_TYPE_INT64)
    {
      gint64 v = json_node_get_int (node);
      if (v == 0 || v == 1)
        return (gint) v;
    }
  return -1;
}

static gint64
get_timestamp_sec (JsonObject *object, const char *member)
{
  if (!json_object_has_member (object, member))
    return 0;

  JsonNode *node = json_object_get_member (object, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
    return 0;

  GType t = json_node_get_value_type (node);
  if (t == G_TYPE_STRING)
    {
      const char *s = json_node_get_string (node);
      if (s != NULL && *s != '\0')
        {
          g_autoptr (GDateTime) dt = g_date_time_new_from_iso8601 (s, NULL);
          if (dt != NULL)
            {
              gint64 unix_s = g_date_time_to_unix (dt);
              return unix_s > 0 ? unix_s : 0;
            }
        }
      return 0;
    }
  if (t == G_TYPE_INT64)
    {
      gint64 val = json_node_get_int (node);
      return val > 0 ? val : 0;
    }
  return 0;
}

static void
add_timestamp_iso8601 (JsonBuilder *builder, const char *member_name, gint64 unix_sec)
{
  if (unix_sec <= 0)
    return;
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_utc (unix_sec);
  if (dt == NULL)
    return;
  g_autofree char *iso = g_date_time_format_iso8601 (dt);
  if (iso == NULL)
    return;
  json_builder_set_member_name (builder, member_name);
  json_builder_add_string_value (builder, iso);
}

NuvashaLauncherInstance *
nuvashalauncher_instance_new_from_json_in_dir (JsonNode   *node,
                                               const char *override_directory,
                                               GError    **error)
{
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance entry is not a JSON object");
      return NULL;
    }

  JsonObject *object = json_node_get_object (node);

  const char *id = get_required_string (object, "id", error);
  if (id == NULL)
    return NULL;

  const char *name = get_required_string (object, "name", error);
  if (name == NULL)
    return NULL;

  const char *directory = override_directory;
  if (directory == NULL || *directory == '\0')
    {
      directory = get_required_string (object, "directory", error);
      if (directory == NULL)
        return NULL;
    }

  const char *minecraft_version =
    get_required_string (object, "minecraft_version", error);
  if (minecraft_version == NULL)
    return NULL;

  NuvashaLauncherLoader loader;
  if (!get_loader (object, &loader, error))
    return NULL;

  const char *loader_version = NULL;
  if (!get_optional_string (object, "loader_version", &loader_version, error))
    return NULL;

  const char *raw_icon = NULL;
  if (!get_optional_string (object, "icon", &raw_icon, error))
    return NULL;
  g_autofree char *resolved_icon = NULL;
  if (icon_is_relative_file_path (raw_icon))
    resolved_icon = g_build_filename (directory, raw_icon, NULL);
  const char *icon = resolved_icon != NULL ? resolved_icon : raw_icon;

  const char *java_path = NULL;
  if (!get_optional_string (object, "java_path", &java_path, error))
    return NULL;

  const char *jvm_args = NULL;
  if (!get_jvm_args (object, &jvm_args, error))
    return NULL;

  guint memory_mib = 0;
  if (json_object_has_member (object, "memory_mib"))
    {
      JsonNode *mem_node = json_object_get_member (object, "memory_mib");
      if (!JSON_NODE_HOLDS_NULL (mem_node))
        {
          if (!JSON_NODE_HOLDS_VALUE (mem_node) ||
              json_node_get_value_type (mem_node) != G_TYPE_INT64)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_ERROR,
                                   NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                                   "instance field \"memory_mib\" must be an integer");
              return NULL;
            }
          gint64 val = json_node_get_int (mem_node);
          if (val < 0 || val > NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_ERROR,
                                   NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                                   "instance field \"memory_mib\" is out of range");
              return NULL;
            }
          memory_mib = (guint) val;
        }
    }

  guint min_memory_mib = get_uint_override (object, "min_memory_mib",
                                             NUVASHALAUNCHER_SETTINGS_MAX_MEMORY_MIB);
  guint permgen_mib = get_uint_override (object, "permgen_mib",
                                          NUVASHALAUNCHER_SETTINGS_MAX_PERMGEN_MIB);

  const char *account_id = NULL;
  if (!get_optional_string (object, "account_id", &account_id, error))
    return NULL;

  guint game_width = get_uint_override (object, "game_width",
                                         NUVASHALAUNCHER_SETTINGS_MAX_GAME_WIDTH);
  guint game_height = get_uint_override (object, "game_height",
                                          NUVASHALAUNCHER_SETTINGS_MAX_GAME_HEIGHT);
  gint game_fullscreen = get_tristate_bool (object, "game_fullscreen");
  gint use_dedicated_gpu = get_tristate_bool (object, "use_dedicated_gpu");
  gint use_gamemode = get_tristate_bool (object, "use_gamemode");
  gint use_mangohud = get_tristate_bool (object, "use_mangohud");

  guint64 play_seconds = (guint64) get_nonneg_int64 (object, "play_seconds");
  gint64 last_played_at = get_timestamp_sec (object, "last_played_at");
  gint64 created_at = get_timestamp_sec (object, "created_at");
  guint launch_count = get_nonneg_uint (object, "launch_count");
  guint crash_count = get_nonneg_uint (object, "crash_count");

  NuvashaLauncherInstance *self =
    nuvashalauncher_instance_new (id, name, directory, minecraft_version, loader, error);

  if (self == NULL)
    return NULL;

  g_object_set (self,
                "loader-version", loader_version,
                "icon", icon,
                 "java-path", java_path,
                 "jvm-args", jvm_args,
                 "memory-mib", memory_mib,
                 "min-memory-mib", min_memory_mib,
                 "permgen-mib", permgen_mib,
                 "account-id", account_id,
                 "game-width", game_width,
                 "game-height", game_height,
                 "game-fullscreen", game_fullscreen,
                 "use-dedicated-gpu", use_dedicated_gpu,
                 "use-gamemode", use_gamemode,
                 "use-mangohud", use_mangohud,
                 "play-seconds", play_seconds,
                 "last-played-at", last_played_at,
                 "created-at", created_at,
                 "launch-count", launch_count,
                 "crash-count", crash_count,
                 NULL);

  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_unref (self);
      return NULL;
    }

  return self;
}

NuvashaLauncherInstance *
nuvashalauncher_instance_new_from_json (JsonNode *node, GError **error)
{
  return nuvashalauncher_instance_new_from_json_in_dir (node, NULL, error);
}

static void
add_nonempty_string (JsonBuilder *builder,
                     const char  *member_name,
                     const char  *value)
{
  if (value == NULL || *value == '\0')
    return;
  json_builder_set_member_name (builder, member_name);
  json_builder_add_string_value (builder, value);
}

static void
add_positive_int64 (JsonBuilder *builder,
                    const char  *member_name,
                    gint64       value)
{
  if (value <= 0)
    return;

  json_builder_set_member_name (builder, member_name);
  json_builder_add_int_value (builder, value);
}

JsonNode *
nuvashalauncher_instance_to_json_portable (NuvashaLauncherInstance *self,
                                           gboolean                 include_directory)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), NULL);

  if (!nuvashalauncher_instance_validate (self, NULL))
    {
      g_critical ("NuvashaLauncherInstance: refusing to serialize an invalid instance");
      return NULL;
    }

  g_autoptr (JsonBuilder) builder = json_builder_new ();

  json_builder_begin_object (builder);

  json_builder_set_member_name (builder, "schema_version");
  json_builder_add_int_value (builder, INSTANCE_SCHEMA_VERSION);

  json_builder_set_member_name (builder, "id");
  json_builder_add_string_value (builder, self->id);

  json_builder_set_member_name (builder, "name");
  json_builder_add_string_value (builder, self->name);

  if (include_directory)
    {
      json_builder_set_member_name (builder, "directory");
      json_builder_add_string_value (builder, self->directory);
    }

  json_builder_set_member_name (builder, "minecraft_version");
  json_builder_add_string_value (builder, self->minecraft_version);

  json_builder_set_member_name (builder, "loader");
  json_builder_add_string_value (builder,
                                 nuvashalauncher_loader_to_string (self->loader));

  add_nonempty_string (builder, "loader_version", self->loader_version);

  if (self->icon != NULL && *self->icon != '\0')
    {
      const char *icon_val = self->icon;
      if (!include_directory)
        {
          gsize dir_len = self->directory != NULL ? strlen (self->directory) : 0;
          if (dir_len > 0 && strncmp (self->icon, self->directory, dir_len) == 0 &&
              self->icon[dir_len] == '/' && self->icon[dir_len + 1] != '\0')
            icon_val = self->icon + dir_len + 1;
        }
      add_nonempty_string (builder, "icon", icon_val);
    }

  add_nonempty_string (builder, "java_path", self->java_path);
  add_nonempty_string (builder, "jvm_args", self->jvm_args);
  add_positive_int64 (builder, "memory_mib", (gint64) self->memory_mib);
  add_positive_int64 (builder, "min_memory_mib", (gint64) self->min_memory_mib);
  add_positive_int64 (builder, "permgen_mib", (gint64) self->permgen_mib);
  add_nonempty_string (builder, "account_id", self->account_id);
  add_positive_int64 (builder, "game_width", (gint64) self->game_width);
  add_positive_int64 (builder, "game_height", (gint64) self->game_height);
  if (self->game_fullscreen >= 0)
    {
      json_builder_set_member_name (builder, "game_fullscreen");
      json_builder_add_boolean_value (builder, self->game_fullscreen != 0);
    }
  if (self->use_dedicated_gpu >= 0)
    {
      json_builder_set_member_name (builder, "use_dedicated_gpu");
      json_builder_add_boolean_value (builder, self->use_dedicated_gpu != 0);
    }
  if (self->use_gamemode >= 0)
    {
      json_builder_set_member_name (builder, "use_gamemode");
      json_builder_add_boolean_value (builder, self->use_gamemode != 0);
    }
  if (self->use_mangohud >= 0)
    {
      json_builder_set_member_name (builder, "use_mangohud");
      json_builder_add_boolean_value (builder, self->use_mangohud != 0);
    }
  add_positive_int64 (builder, "play_seconds", (gint64) self->play_seconds);
  add_timestamp_iso8601 (builder, "last_played_at", self->last_played_at);
  add_timestamp_iso8601 (builder, "created_at", self->created_at);
  add_positive_int64 (builder, "launch_count", (gint64) self->launch_count);
  add_positive_int64 (builder, "crash_count", (gint64) self->crash_count);

  json_builder_end_object (builder);

  return json_builder_get_root (builder);
}

JsonNode *
nuvashalauncher_instance_to_json (NuvashaLauncherInstance *self)
{
  return nuvashalauncher_instance_to_json_portable (self, TRUE);
}
