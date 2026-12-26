/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherInstance: validation, name normalization, and loader enum helpers. */

#include "config.h"
#include "instance-private.h"
#include "util/i18n.h"

#include <string.h>

/* Longest sanitized name in bytes, so that the directory leaf
 * "<name>-<short id>" always fits into a file name. */
#define MAX_NAME_LENGTH 64

/* Used when a name sanitizes down to nothing. */
#define FALLBACK_NAME "instance"

char *
nuvashalauncher_instance_default_icon_path (void)
{
  g_autofree char *installed =
    g_build_filename (NUVASHALAUNCHER_DATA_DIR, "fallback.png", NULL);
  if (g_file_test (installed, G_FILE_TEST_IS_REGULAR))
    return g_steal_pointer (&installed);

#ifdef NUVASHALAUNCHER_SOURCE_RESOURCE_DIR
  g_autofree char *source =
    g_build_filename (NUVASHALAUNCHER_SOURCE_RESOURCE_DIR, "fallback.png", NULL);
  if (g_file_test (source, G_FILE_TEST_IS_REGULAR))
    return g_steal_pointer (&source);
#endif

  return NULL;
}

/* One table feeds both the enum type of the "loader" property and the
 * string conversion used when serializing to JSON. */
static const GEnumValue nuvashalauncher_loader_values[] = {
  { NUVASHALAUNCHER_LOADER_VANILLA,  "NUVASHALAUNCHER_LOADER_VANILLA",  "vanilla"  },
  { NUVASHALAUNCHER_LOADER_FABRIC,   "NUVASHALAUNCHER_LOADER_FABRIC",   "fabric"   },
  { NUVASHALAUNCHER_LOADER_FORGE,    "NUVASHALAUNCHER_LOADER_FORGE",    "forge"    },
  { NUVASHALAUNCHER_LOADER_NEOFORGE, "NUVASHALAUNCHER_LOADER_NEOFORGE", "neoforge" },
  { NUVASHALAUNCHER_LOADER_QUILT,    "NUVASHALAUNCHER_LOADER_QUILT",    "quilt"    },
  { NUVASHALAUNCHER_LOADER_CUSTOM,   "NUVASHALAUNCHER_LOADER_CUSTOM",   "custom"   },
  { 0, NULL, NULL }
};

GQuark
nuvashalauncher_instance_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-instance-error");
}

GType
nuvashalauncher_loader_get_type (void)
{
  static gsize type_id = 0;

  if (g_once_init_enter (&type_id))
    {
      GType loader_type =
        g_enum_register_static ("NuvashaLauncherLoader", nuvashalauncher_loader_values);
      g_once_init_leave (&type_id, loader_type);
    }

  return type_id;
}

const char *
nuvashalauncher_loader_to_string (NuvashaLauncherLoader loader)
{
  for (guint i = 0; nuvashalauncher_loader_values[i].value_name != NULL; i++)
    {
      if ((NuvashaLauncherLoader) nuvashalauncher_loader_values[i].value == loader)
        return nuvashalauncher_loader_values[i].value_nick;
    }

  return NULL;
}

gboolean
nuvashalauncher_loader_from_string (const char *string, NuvashaLauncherLoader *loader)
{
  g_return_val_if_fail (loader != NULL, FALSE);

  if (string == NULL)
    return FALSE;

  for (guint i = 0; nuvashalauncher_loader_values[i].value_name != NULL; i++)
    {
      if (g_str_equal (nuvashalauncher_loader_values[i].value_nick, string))
        {
          *loader = (NuvashaLauncherLoader) nuvashalauncher_loader_values[i].value;
          return TRUE;
        }
    }

  return FALSE;
}

char *
nuvashalauncher_instance_sanitize_name (const char *name)
{
  g_autofree char *valid =
    g_utf8_make_valid (name != NULL ? name : "", -1);
  g_autoptr (GString) out = g_string_new (NULL);
  gboolean last_dot = FALSE;

  for (const char *p = valid; *p != '\0'; p++)
    {
      char c = *p;

      /* Control characters have no business in a file name. */
      if ((unsigned char) c < 0x20 || c == 0x7f)
        continue;

      if (c == '/')
        c = '-';                      /* never a path separator */
      else if (c == '.' && last_dot)
        continue;

      g_string_append_c (out, c);
      last_dot = (c == '.');
    }

  if (out->len > MAX_NAME_LENGTH)
    {
      gsize offset = 0;
      gsize limit = 0;

      while (offset <= MAX_NAME_LENGTH && offset < out->len)
        {
          limit = offset;
          offset = g_utf8_next_char (out->str + offset) - out->str;
        }

      g_string_truncate (out, limit);
    }

  /* No leading or trailing dots and spaces: they are hidden files or
   * awkward directory names on their own. */
  const char *start = out->str;
  while (*start == ' ' || *start == '.')
    start++;

  const char *end = out->str + out->len;
  while (end > start && (end[-1] == ' ' || end[-1] == '.'))
    end--;

  if (end == start)
    return g_strdup (FALLBACK_NAME);

  return g_strndup (start, end - start);
}

char *
nuvashalauncher_instance_normalize_name (const char *name)
{
  g_autofree char *normalized =
    g_utf8_normalize (name != NULL ? name : "", -1, G_NORMALIZE_NFC);

  /* Preserve invalid input so validation can reject it instead of turning it
   * into a different, apparently valid name. */
  if (normalized == NULL)
    return g_strdup (name != NULL ? name : "");

  const char *start = normalized;
  const char *end = normalized + strlen (normalized);

  while (*start != '\0')
    {
      gunichar character = g_utf8_get_char (start);
      if (!g_unichar_isspace (character))
        break;
      start = g_utf8_next_char (start);
    }

  while (end > start)
    {
      const char *previous = g_utf8_prev_char (end);
      if (!g_unichar_isspace (g_utf8_get_char (previous)))
        break;
      end = previous;
    }

  return g_strndup (start, end - start);
}

/* Checks one string field: non-NULL (unless @nullable), non-empty and
 * valid UTF-8 so that it can always be written back to JSON. */
static gboolean
validate_text (const char  *value,
               const char  *field,
               gboolean     nullable,
               GError     **error)
{
  if (value == NULL)
    {
      if (nullable)
        return TRUE;

      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_MISSING_FIELD,
                   "instance %s is missing", field);
      return FALSE;
    }

  /* Blank is as unusable as empty: a name of only spaces would show as
   * an unnamed instance. */
  g_autofree char *stripped = g_strdup (value);
  g_strstrip (stripped);

  if (stripped[0] == '\0')
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance %s must not be empty", field);
      return FALSE;
    }

  if (!g_utf8_validate (value, -1, NULL))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance %s must be valid UTF-8", field);
      return FALSE;
    }

  for (const char *p = value; *p != '\0'; p = g_utf8_next_char (p))
    if (g_unichar_iscntrl (g_utf8_get_char (p)))
      {
        g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                     "instance %s must not contain control characters", field);
        return FALSE;
      }

  return TRUE;
}

gboolean
nuvashalauncher_instance_validate (NuvashaLauncherInstance *self, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (self->id == NULL || self->id[0] == '\0')
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_MISSING_FIELD,
                   "instance id is missing");
      return FALSE;
    }

  if (!g_uuid_string_is_valid (self->id))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance id \"%s\" is not a valid uuid", self->id);
      return FALSE;
    }

  if (!validate_text (self->name, "name", FALSE, error))
    return FALSE;

  if (self->directory == NULL || !g_path_is_absolute (self->directory))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance directory must be an absolute path");
      return FALSE;
    }

  g_autofree char *canonical =
    g_canonicalize_filename (self->directory, NULL);

  if (g_strcmp0 (canonical, self->directory) != 0)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance directory \"%s\" is not canonical",
                   self->directory);
      return FALSE;
    }

  if (g_strcmp0 (self->directory, G_DIR_SEPARATOR_S) == 0)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "the filesystem root cannot be an instance directory");
      return FALSE;
    }

  if (!validate_text (self->minecraft_version, "minecraft version",
                      FALSE, error))
    return FALSE;

  if (nuvashalauncher_loader_to_string (self->loader) == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "unknown mod loader");
      return FALSE;
    }

  if (!validate_text (self->loader_version, "loader version", TRUE, error))
    return FALSE;

  if (!validate_text (self->icon, "icon", TRUE, error))
    return FALSE;

  if (!validate_text (self->java_path, "Java path", TRUE, error))
    return FALSE;

  if (!validate_text (self->account_id, "account ID", TRUE, error))
    return FALSE;

  /* JVM arguments are the one free text field that may be empty: empty is
   * what an instance has when the user has not written anything, and the
   * launcher then adds nothing of its own. */
  if (self->jvm_args != NULL && *self->jvm_args != '\0' &&
      !validate_text (self->jvm_args, "JVM arguments", TRUE, error))
    return FALSE;

  return TRUE;
}

gboolean
nuvashalauncher_instance_set_string (NuvashaLauncherInstance *self, const char *property,
                         const char *value, GError **error)
{
  static const char *allowed[] = {
    "minecraft-version", "loader-version", "icon", "java-path", "jvm-args",
    "account-id", NULL
  };
  g_autofree char *old = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), FALSE);
  g_return_val_if_fail (property != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  gboolean known = FALSE;
  for (guint i = 0; allowed[i] != NULL; i++)
    known |= g_str_equal (property, allowed[i]);
  if (!known)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance property \"%s\" cannot be changed", property);
      return FALSE;
    }

  if (g_str_equal (property, "jvm-args") && value != NULL)
    {
      g_autofree char *trimmed = g_strdup (value);
      g_strstrip (trimmed);
      if (trimmed[0] == '\0')
        value = NULL;
    }

  g_object_get (self, property, &old, NULL);
  g_object_set (self, property, value, NULL);
  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_set (self, property, old, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_set_loader (NuvashaLauncherInstance *self, NuvashaLauncherLoader loader,
                         const char *version, GError **error)
{
  NuvashaLauncherLoader old_loader = NUVASHALAUNCHER_LOADER_VANILLA;
  g_autofree char *old_version = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_object_get (self, "loader", &old_loader, "loader-version", &old_version,
                NULL);
  g_object_set (self, "loader", loader, "loader-version", version, NULL);
  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_set (self, "loader", old_loader, "loader-version",
                    old_version, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_set_name (NuvashaLauncherInstance *self, const char *name, GError **error)
{
  g_autofree char *old = NULL;
  g_autofree char *normalized = nuvashalauncher_instance_normalize_name (name);

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
  old = g_strdup (self->name);
  g_object_set (self, "name", normalized, NULL);
  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_set (self, "name", old, NULL);
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_instance_set_directory (NuvashaLauncherInstance *self, const char *directory,
                            GError **error)
{
  g_autofree char *old = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
  old = g_strdup (self->directory);
  g_object_set (self, "directory", directory, NULL);
  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_set (self, "directory", old, NULL);
      return FALSE;
    }
  return TRUE;
}
