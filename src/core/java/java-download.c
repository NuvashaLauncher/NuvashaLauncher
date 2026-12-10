/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Eclipse Temurin JDK discovery and installation via the Adoptium v3 API. */
#include "java-download-private.h"
#include "java.h"
#include "java-private.h"
#include "util/json.h"

#include <string.h>
#include <sys/utsname.h>

G_DEFINE_QUARK (nuvashalauncher-java-download-error-quark, nuvashalauncher_java_download_error)

NuvashaLauncherJavaRelease *
nuvashalauncher_java_release_copy (const NuvashaLauncherJavaRelease *release)
{
  NuvashaLauncherJavaRelease *copy;

  if (release == NULL)
    return NULL;

  copy = g_new0 (NuvashaLauncherJavaRelease, 1);
  copy->major_version = release->major_version;
  copy->lts = release->lts;
  copy->release_name = g_strdup (release->release_name);
  copy->version_display = g_strdup (release->version_display);
  copy->package_name = g_strdup (release->package_name);
  copy->download_url = g_strdup (release->download_url);
  copy->sha256 = g_strdup (release->sha256);
  copy->size = release->size;
  copy->arch = g_strdup (release->arch);
  return copy;
}

void
nuvashalauncher_java_release_free (NuvashaLauncherJavaRelease *release)
{
  if (release == NULL)
    return;

  g_free (release->release_name);
  g_free (release->version_display);
  g_free (release->package_name);
  g_free (release->download_url);
  g_free (release->sha256);
  g_free (release->arch);
  g_free (release);
}

const char *
nuvashalauncher_java_download_host_arch (void)
{
  struct utsname uts;

  if (uname (&uts) == 0)
    {
      if (g_strcmp0 (uts.machine, "x86_64") == 0 ||
          g_strcmp0 (uts.machine, "amd64") == 0)
        return "x64";
      if (g_strcmp0 (uts.machine, "aarch64") == 0 ||
          g_strcmp0 (uts.machine, "arm64") == 0)
        return "aarch64";
    }

#if defined(__x86_64__)
  return "x64";
#elif defined(__aarch64__)
  return "aarch64";
#else
  return NULL;
#endif
}

char *
nuvashalauncher_java_download_install_dir_name (const NuvashaLauncherJavaRelease *release)
{
  GString *out;
  const char *source;

  g_return_val_if_fail (release != NULL, NULL);

  source = (release->release_name != NULL && *release->release_name != '\0')
             ? release->release_name
             : release->version_display;

  out = g_string_new ("temurin-");
  if (source == NULL || *source == '\0')
    {
      g_string_append_printf (out, "jdk-%d", release->major_version);
      return g_string_free (out, FALSE);
    }

  for (const char *p = source; *p != '\0'; p++)
    {
      unsigned char c = (unsigned char) *p;

      if (g_ascii_isalnum (c) || c == '.' || c == '-' || c == '_' || c == '+')
        g_string_append_c (out, (char) c);
      else
        g_string_append_c (out, '_');
    }

  /* Avoid degenerate trailing dots or "..". */
  if (strstr (out->str, "..") != NULL)
    {
      g_string_printf (out, "temurin-jdk-%d", release->major_version);
    }

  return g_string_free (out, FALSE);
}

char *
java_download_find_executable_in_dir (const char *root)
{
  static const char *const suffixes[] = {
    "bin/java",
    "jre/bin/java"
  };

  for (gsize i = 0; i < G_N_ELEMENTS (suffixes); i++)
    {
      g_autofree char *candidate = g_build_filename (root, suffixes[i], NULL);

      if (g_file_test (candidate, G_FILE_TEST_IS_REGULAR) &&
          g_file_test (candidate, G_FILE_TEST_IS_EXECUTABLE))
        return g_steal_pointer (&candidate);
    }

  return NULL;
}

gboolean
nuvashalauncher_java_download_is_installed (const NuvashaLauncherJavaRelease *release,
                                            const char *target_dir)
{
  g_autofree char *default_dir = NULL;
  g_autofree char *dir_name = NULL;
  g_autofree char *install_dir = NULL;
  g_autofree char *java_exe = NULL;
  const char *base_dir = target_dir;

  if (release == NULL)
    return FALSE;

  if (base_dir == NULL)
    {
      default_dir = nuvashalauncher_java_default_dir_path ();
      base_dir = default_dir;
    }
  if (base_dir == NULL)
    return FALSE;

  dir_name = nuvashalauncher_java_download_install_dir_name (release);
  install_dir = g_build_filename (base_dir, dir_name, NULL);
  java_exe = java_download_find_executable_in_dir (install_dir);
  return java_exe != NULL;
}

/* ---------------------------------------------------------- *
 * Listing available Eclipse Temurin releases
 * ---------------------------------------------------------- */

gboolean
java_download_is_valid_sha256_hex (const char *hex)
{
  if (hex == NULL || strlen (hex) != 64)
    return FALSE;

  for (gsize i = 0; i < 64; i++)
    {
      if (!g_ascii_isxdigit ((unsigned char) hex[i]))
        return FALSE;
    }

  return TRUE;
}

static int
compare_releases_desc (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherJavaRelease *ra = *(const NuvashaLauncherJavaRelease *const *) a;
  const NuvashaLauncherJavaRelease *rb = *(const NuvashaLauncherJavaRelease *const *) b;

  if (ra->major_version != rb->major_version)
    return rb->major_version - ra->major_version;

  return g_strcmp0 (rb->release_name, ra->release_name);
}

static JsonObject *
json_object_field (JsonObject *object, const char *name)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, name))
    return NULL;
  node = json_object_get_member (object, name);
  if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
    return NULL;
  return json_node_get_object (node);
}

static JsonArray *
json_array_field (JsonObject *object, const char *name)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, name))
    return NULL;
  node = json_object_get_member (object, name);
  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
    return NULL;
  return json_node_get_array (node);
}

static const char *
json_string_field (JsonObject *object, const char *name)
{
  JsonNode *node;

  if (object == NULL || !json_object_has_member (object, name))
    return NULL;
  node = json_object_get_member (object, name);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    return NULL;
  return json_node_get_string (node);
}

static NuvashaLauncherJavaRelease *
parse_latest_asset_response (JsonParser *parser,
                             int major_version,
                             gboolean lts,
                             const char *expected_arch)
{
  JsonNode *root = json_parser_get_root (parser);
  JsonArray *items;
  guint len;

  if (root == NULL || !JSON_NODE_HOLDS_ARRAY (root))
    return NULL;

  items = json_node_get_array (root);
  len = json_array_get_length (items);

  for (guint i = 0; i < len; i++)
    {
      JsonNode *item_node = json_array_get_element (items, i);
      JsonObject *item;
      JsonObject *binary;
      JsonObject *pkg;
      JsonObject *version_obj;
      const char *os;
      const char *arch;
      const char *image_type;
      const char *link;
      const char *checksum;
      const char *pkg_name;
      const char *release_name;
      const char *semver = NULL;
      gint64 size = 0;
      g_autoptr (NuvashaLauncherJavaRelease) release = NULL;

      if (item_node == NULL || !JSON_NODE_HOLDS_OBJECT (item_node))
        continue;
      item = json_node_get_object (item_node);

      binary = json_object_field (item, "binary");
      if (binary == NULL)
        continue;

      os = json_string_field (binary, "os");
      arch = json_string_field (binary, "architecture");
      image_type = json_string_field (binary, "image_type");
      if (g_strcmp0 (os, "linux") != 0 ||
          g_strcmp0 (arch, expected_arch) != 0 ||
          g_strcmp0 (image_type, "jdk") != 0)
        continue;

      pkg = json_object_field (binary, "package");
      if (pkg == NULL)
        continue;

      link = json_string_field (pkg, "link");
      checksum = json_string_field (pkg, "checksum");
      pkg_name = json_string_field (pkg, "name");
      if (link == NULL || *link == '\0' ||
          pkg_name == NULL || !g_str_has_suffix (pkg_name, ".tar.gz") ||
          !java_download_is_valid_sha256_hex (checksum))
        continue;

      if (json_object_has_member (pkg, "size"))
        {
          JsonNode *size_node = json_object_get_member (pkg, "size");
          if (size_node != NULL && JSON_NODE_HOLDS_VALUE (size_node) &&
              json_node_get_value_type (size_node) == G_TYPE_INT64)
            size = json_node_get_int (size_node);
        }

      release_name = json_string_field (item, "release_name");
      version_obj = json_object_field (item, "version");
      if (version_obj != NULL)
        {
          semver = json_string_field (version_obj, "semver");
          if (semver == NULL || *semver == '\0')
            semver = json_string_field (version_obj, "openjdk_version");
        }

      release = g_new0 (NuvashaLauncherJavaRelease, 1);
      release->major_version = major_version;
      release->lts = lts;
      release->release_name = g_strdup (release_name != NULL ? release_name : "");
      release->version_display = g_strdup ((semver != NULL && *semver != '\0')
                                             ? semver
                                             : (release_name != NULL ? release_name : ""));
      release->package_name = g_strdup (pkg_name);
      release->download_url = g_strdup (link);
      release->sha256 = g_ascii_strdown (checksum, -1);
      release->size = size > 0 ? (guint64) size : 0;
      release->arch = g_strdup (expected_arch);
      return g_steal_pointer (&release);
    }

  return NULL;
}

typedef struct {
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherDownloadService *service;
  char *api_base;
  char *arch;
  GPtrArray *releases;
  GError *first_error;
  guint pending;
  gboolean finished;
} ListState;

typedef struct {
  ListState *state;
  int major_version;
  gboolean lts;
} MajorFetch;

static void
list_state_free (ListState *state)
{
  if (state == NULL)
    return;

  g_clear_pointer (&state->scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&state->service, nuvashalauncher_download_service_unref);
  g_free (state->api_base);
  g_free (state->arch);
  g_clear_pointer (&state->releases, g_ptr_array_unref);
  g_clear_error (&state->first_error);
  g_free (state);
}

static void
list_state_maybe_complete (ListState *state)
{
  if (state->finished || state->pending > 0)
    return;

  state->finished = TRUE;

  if (nuvashalauncher_task_scope_return_error_if_cancelled (state->scope))
    {
      list_state_free (state);
      return;
    }

  if (state->releases->len == 0 && state->first_error != NULL)
    {
      GError *err = g_steal_pointer (&state->first_error);
      nuvashalauncher_task_scope_return_error (state->scope, err);
      list_state_free (state);
      return;
    }

  g_ptr_array_sort (state->releases, compare_releases_desc);
  nuvashalauncher_task_scope_return_pointer (state->scope,
                                             g_steal_pointer (&state->releases),
                                             (GDestroyNotify) g_ptr_array_unref);
  list_state_free (state);
}

static void
on_major_asset_loaded (GObject *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer user_data)
{
  g_autofree MajorFetch *fetch = user_data;
  ListState *state = fetch->state;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &error);

  if (parser != NULL)
    {
      NuvashaLauncherJavaRelease *release = parse_latest_asset_response (
        parser, fetch->major_version, fetch->lts, state->arch);
      if (release != NULL)
        g_ptr_array_add (state->releases, release);
    }
  else if (error != NULL &&
           !g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_DOWNLOAD_ERROR_CANCELLED) &&
           !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
           state->first_error == NULL)
    {
      /* HTTP 404 simply means this major version has no build for the host arch. */
      if (!(g_error_matches (error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP) &&
            strstr (error->message, "HTTP 404") != NULL))
        state->first_error = g_steal_pointer (&error);
    }

  state->pending--;
  list_state_maybe_complete (state);
}

static void
on_available_releases_loaded (GObject *source G_GNUC_UNUSED,
                              GAsyncResult *result,
                              gpointer user_data)
{
  ListState *state = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &error);
  JsonNode *root;
  JsonObject *object;
  JsonArray *available;
  JsonArray *lts_array;
  g_autoptr (GHashTable) lts_set = NULL;
  g_autoptr (GArray) majors = NULL;
  GCancellable *cancellable;

  if (nuvashalauncher_task_scope_return_error_if_cancelled (state->scope))
    {
      list_state_free (state);
      return;
    }

  if (parser == NULL)
    {
      nuvashalauncher_task_scope_return_error (state->scope, g_steal_pointer (&error));
      list_state_free (state);
      return;
    }

  root = json_parser_get_root (parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      nuvashalauncher_task_scope_return_error (
        state->scope,
        g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT,
                             "unexpected response from Adoptium"));
      list_state_free (state);
      return;
    }

  object = json_node_get_object (root);
  available = json_array_field (object, "available_releases");
  if (available == NULL)
    {
      nuvashalauncher_task_scope_return_error (
        state->scope,
        g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT,
                             "Adoptium release list was missing"));
      list_state_free (state);
      return;
    }

  lts_set = g_hash_table_new (g_direct_hash, g_direct_equal);
  lts_array = json_array_field (object, "available_lts_releases");
  if (lts_array != NULL)
    {
      guint n_lts = json_array_get_length (lts_array);
      for (guint i = 0; i < n_lts; i++)
        {
          JsonNode *n = json_array_get_element (lts_array, i);
          if (n != NULL && JSON_NODE_HOLDS_VALUE (n) &&
              json_node_get_value_type (n) == G_TYPE_INT64)
            {
              gint64 v = json_node_get_int (n);
              if (v >= 8 && v <= 1000)
                g_hash_table_add (lts_set, GINT_TO_POINTER ((int) v));
            }
        }
    }

  majors = g_array_new (FALSE, FALSE, sizeof (int));
  {
    guint n_avail = json_array_get_length (available);
    for (guint i = 0; i < n_avail; i++)
      {
        JsonNode *n = json_array_get_element (available, i);
        if (n != NULL && JSON_NODE_HOLDS_VALUE (n) &&
            json_node_get_value_type (n) == G_TYPE_INT64)
          {
            gint64 v = json_node_get_int (n);
            if (v >= 8 && v <= 1000)
              {
                int major = (int) v;
                g_array_append_val (majors, major);
              }
          }
      }
  }

  if (majors->len == 0)
    {
      list_state_maybe_complete (state);
      return;
    }

  cancellable = nuvashalauncher_task_scope_get_cancellable (state->scope);
  state->pending = majors->len;

  for (guint i = 0; i < majors->len; i++)
    {
      int major = g_array_index (majors, int, i);
      g_autofree char *url = g_strdup_printf (
        "%s/assets/latest/%d/hotspot?os=linux&architecture=%s&image_type=jdk&vendor=eclipse",
        state->api_base, major, state->arch);
      MajorFetch *fetch = g_new0 (MajorFetch, 1);
      NuvashaLauncherTaskScope *child;

      fetch->state = state;
      fetch->major_version = major;
      fetch->lts = g_hash_table_contains (lts_set, GINT_TO_POINTER (major));

      child = nuvashalauncher_download_json_metadata_cached_async (
        state->service, url, on_major_asset_loaded, fetch);
      nuvashalauncher_task_scope_release_when_done (child, cancellable);
    }
}

NuvashaLauncherTaskScope *
nuvashalauncher_java_download_list_async (NuvashaLauncherDownloadService *service,
                                          const char *api_base,
                                          GAsyncReadyCallback callback,
                                          gpointer user_data)
{
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  const char *arch = nuvashalauncher_java_download_host_arch ();
  ListState *state;
  g_autofree char *url = NULL;
  NuvashaLauncherTaskScope *child;

  if (arch == NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                             NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_UNSUPPORTED_ARCH,
                             "unsupported host architecture"));
      return scope;
    }

  state = g_new0 (ListState, 1);
  state->scope = nuvashalauncher_task_scope_ref (scope);
  state->service = nuvashalauncher_download_service_ref (service);
  state->api_base = g_strdup ((api_base != NULL && *api_base != '\0')
                                ? api_base
                                : NUVASHALAUNCHER_ADOPTIUM_API_BASE);
  state->arch = g_strdup (arch);
  state->releases = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_release_free);

  url = g_strdup_printf ("%s/info/available_releases", state->api_base);
  child = nuvashalauncher_download_json_metadata_cached_async (
    service, url, on_available_releases_loaded, state);
  nuvashalauncher_task_scope_release_when_done (
    child, nuvashalauncher_task_scope_get_cancellable (scope));

  return scope;
}

GPtrArray *
nuvashalauncher_java_download_list_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

