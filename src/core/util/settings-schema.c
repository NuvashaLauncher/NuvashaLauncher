/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* GSettings schema lookup and caching for NuvashaLauncherSettings. */

#include "settings.h"
#include <glib/gstdio.h>

static gboolean
schema_has_modpack_limits (GSettingsSchema *schema)
{
  return schema != NULL &&
         g_settings_schema_has_key (schema, NUVASHALAUNCHER_SETTINGS_MODPACK_FILE_LIMIT_KEY) &&
         g_settings_schema_has_key (schema, NUVASHALAUNCHER_SETTINGS_MODPACK_EXTRACTION_LIMIT_KEY);
}

static GSettingsSchema *
lookup_nuvashalauncher_schema (GSettingsSchemaSource *source)
{
  if (source == NULL)
    return NULL;
  GSettingsSchema *schema = g_settings_schema_source_lookup (
    source, "io.github.nuvashalauncher.nuvashalauncher", TRUE);
  if (schema != NULL && (!schema_has_modpack_limits (schema) ||
                         !g_settings_schema_has_key (schema, "java-download-provider")))
    g_clear_pointer (&schema, g_settings_schema_unref);
  return schema;
}

static GMutex cached_schema_mutex;
static GSettingsSchema *cached_settings_schema = NULL;
static char *cached_schema_env_dir = NULL;
static gboolean cached_schema_initialized = FALSE;

__attribute__ ((destructor)) static void
clear_cached_settings_schema (void)
{
  g_mutex_lock (&cached_schema_mutex);
  g_clear_pointer (&cached_settings_schema, g_settings_schema_unref);
  g_clear_pointer (&cached_schema_env_dir, g_free);
  cached_schema_initialized = FALSE;
  g_mutex_unlock (&cached_schema_mutex);
}

static GSettingsSchema *
cache_and_return_schema_locked (GSettingsSchema *schema, const char *env_dir)
{
  g_clear_pointer (&cached_settings_schema, g_settings_schema_unref);
  g_free (cached_schema_env_dir);
  cached_schema_env_dir = g_strdup (env_dir);
  cached_settings_schema = g_settings_schema_ref (schema);
  cached_schema_initialized = TRUE;
  return schema;
}

static GSettingsSchema *
find_settings_schema_locked (void)
{
  const char *env_dir = g_getenv ("GSETTINGS_SCHEMA_DIR");

  if (cached_schema_initialized && cached_settings_schema != NULL &&
      g_strcmp0 (env_dir, cached_schema_env_dir) == 0)
    return g_settings_schema_ref (cached_settings_schema);

  GSettingsSchemaSource *default_source = g_settings_schema_source_get_default ();
  GSettingsSchema *schema = lookup_nuvashalauncher_schema (default_source);
  if (schema != NULL)
    return cache_and_return_schema_locked (schema, env_dir);

  if (env_dir != NULL && g_file_test (env_dir, G_FILE_TEST_IS_DIR))
    {
      GSettingsSchemaSource *src = g_settings_schema_source_new_from_directory (
        env_dir, default_source, FALSE, NULL);
      if (src != NULL)
        {
          schema = lookup_nuvashalauncher_schema (src);
          g_settings_schema_source_unref (src);
          if (schema != NULL)
            return cache_and_return_schema_locked (schema, env_dir);
        }
    }

  g_autofree char *exe = g_file_read_link ("/proc/self/exe", NULL);
  if (exe != NULL)
    {
      g_autofree char *bin_dir = g_path_get_dirname (exe);
      g_autofree char *prefix_dir = g_path_get_dirname (bin_dir);
      g_autofree char *share_dir = g_build_filename (prefix_dir, "share", "glib-2.0", "schemas", NULL);
      if (g_file_test (share_dir, G_FILE_TEST_IS_DIR))
        {
          GSettingsSchemaSource *src = g_settings_schema_source_new_from_directory (
            share_dir, default_source, FALSE, NULL);
          if (src != NULL)
            {
              schema = lookup_nuvashalauncher_schema (src);
              g_settings_schema_source_unref (src);
              if (schema != NULL)
                return cache_and_return_schema_locked (schema, env_dir);
            }
        }
    }

#ifdef NUVASHALAUNCHER_BUILD_SCHEMA_DIR
  const char *candidate_dirs[] = {
    NUVASHALAUNCHER_BUILD_SCHEMA_DIR,
  };
  for (gsize i = 0; i < G_N_ELEMENTS (candidate_dirs); i++)
    {
      if (candidate_dirs[i] != NULL && g_file_test (candidate_dirs[i], G_FILE_TEST_IS_DIR))
        {
          GSettingsSchemaSource *src = g_settings_schema_source_new_from_directory (
            candidate_dirs[i], default_source, FALSE, NULL);
          if (src != NULL)
            {
              schema = lookup_nuvashalauncher_schema (src);
              g_settings_schema_source_unref (src);
              if (schema != NULL)
                return cache_and_return_schema_locked (schema, env_dir);
            }
        }
    }
#endif

#ifdef NUVASHALAUNCHER_SOURCE_DATA_DIR
  const char *xml_dirs[] = {
    NUVASHALAUNCHER_SOURCE_DATA_DIR "/schemas",
  };
  for (gsize i = 0; i < G_N_ELEMENTS (xml_dirs); i++)
    {
      if (xml_dirs[i] == NULL)
        continue;
      g_autofree char *xml_file = g_build_filename (
        xml_dirs[i], "io.github.nuvashalauncher.nuvashalauncher.gschema.xml", NULL);
      if (g_file_test (xml_file, G_FILE_TEST_EXISTS))
        {
          g_autofree char *cache_dir = g_build_filename (
            g_get_user_cache_dir (), "nuvashalauncher", "schemas", NULL);
          g_autofree char *compiled_file = g_build_filename (
            cache_dir, "gschemas.compiled", NULL);
          GStatBuf xml_st;
          GStatBuf compiled_st;

          if (g_stat (xml_file, &xml_st) == 0 &&
              g_stat (compiled_file, &compiled_st) == 0 &&
              compiled_st.st_mtime >= xml_st.st_mtime)
            {
              GSettingsSchemaSource *src = g_settings_schema_source_new_from_directory (
                cache_dir, default_source, FALSE, NULL);
              if (src != NULL)
                {
                  schema = lookup_nuvashalauncher_schema (src);
                  g_settings_schema_source_unref (src);
                  if (schema != NULL)
                    return cache_and_return_schema_locked (schema, env_dir);
                }
            }

          g_mkdir_with_parents (cache_dir, 0700);
          g_autofree char *cached_xml = g_build_filename (
            cache_dir, "io.github.nuvashalauncher.nuvashalauncher.gschema.xml", NULL);
          g_autofree char *contents = NULL;
          gsize len = 0;
          if (g_file_get_contents (xml_file, &contents, &len, NULL) &&
              g_file_set_contents (cached_xml, contents, len, NULL))
            {
              const char *argv[] = { "glib-compile-schemas", cache_dir, NULL };
              int wait_status = 0;
              if (g_spawn_sync (NULL, (char **) argv, NULL,
                                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                                G_SPAWN_STDERR_TO_DEV_NULL,
                                NULL, NULL, NULL, NULL, &wait_status, NULL) &&
                  g_spawn_check_wait_status (wait_status, NULL))
                {
                  GSettingsSchemaSource *src = g_settings_schema_source_new_from_directory (
                    cache_dir, default_source, FALSE, NULL);
                  if (src != NULL)
                    {
                      schema = lookup_nuvashalauncher_schema (src);
                      g_settings_schema_source_unref (src);
                      if (schema != NULL)
                        return cache_and_return_schema_locked (schema, env_dir);
                    }
                }
            }
        }
    }
#endif

  /* Keep the other preferences available with an older installed schema
   * when no newer schema can be found. */
  schema = default_source != NULL ? g_settings_schema_source_lookup (default_source,
    "io.github.nuvashalauncher.nuvashalauncher", TRUE) : NULL;
  return schema != NULL ? cache_and_return_schema_locked (schema, env_dir) : NULL;
}

static GSettingsSchema *
find_settings_schema (void)
{
  GSettingsSchema *schema;

  g_mutex_lock (&cached_schema_mutex);
  schema = find_settings_schema_locked ();
  g_mutex_unlock (&cached_schema_mutex);
  return schema;
}

GSettings *
nuvashalauncher_settings_open_gsettings (void)
{
  GSettingsSchema *schema = find_settings_schema ();
  GSettings *settings = NULL;

  if (schema == NULL)
    return NULL;

  settings = g_settings_new_full (schema, NULL, NULL);
  g_settings_schema_unref (schema);
  return settings;
}

GSettings *
nuvashalauncher_settings_open_java_downloads (void)
{
  g_autoptr (GSettingsSchema) schema = find_settings_schema ();
  if (!schema || !g_settings_schema_has_key (schema, "java-download-provider"))
    return NULL;

  return g_settings_new_full (schema, NULL, NULL);
}

GSettings *
nuvashalauncher_settings_open_modpack_downloads (void)
{
  g_autoptr (GSettingsSchema) schema = find_settings_schema ();

  if (!schema_has_modpack_limits (schema))
    return NULL;

  return g_settings_new_full (schema, NULL, NULL);
}
