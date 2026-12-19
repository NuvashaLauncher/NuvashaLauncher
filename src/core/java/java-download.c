/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Java runtime discovery for Mojang and Eclipse Temurin. */
#include "util/settings.h"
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
  copy->manifest_sha1 = g_strdup (release->manifest_sha1);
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
  g_free (release->manifest_sha1);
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

  out = g_string_new (release->manifest_sha1 ? "mojang-" : "temurin-");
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
      g_string_printf (out, "%s-jdk-%d", release->manifest_sha1 ? "mojang" : "temurin", release->major_version);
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

#define json_object_field(obj, name) nuvashalauncher_json_object_get_object ((obj), (name))
#define json_string_field(obj, name) nuvashalauncher_json_object_get_string ((obj), (name))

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
      if (!nuvashalauncher_download_error_is_http_not_found (error))
        state->first_error = g_steal_pointer (&error);
    }

  state->pending--;
  list_state_maybe_complete (state);
}

/* Keep both catalogs on the same Java majors, but fetch only Temurin
 * binaries when that provider is selected. */
static void
list_temurin_releases (ListState *state)
{
  GCancellable *cancellable = nuvashalauncher_task_scope_get_cancellable (state->scope);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_autoptr (GPtrArray) index = state->releases;
  state->releases = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_release_free);

  for (guint i = 0; i < index->len; i++)
    {
      NuvashaLauncherJavaRelease *runtime = g_ptr_array_index (index, i);
      int major = runtime->major_version;
      if (!g_hash_table_add (seen, GINT_TO_POINTER (major)))
        continue;

      g_autofree char *url = g_strdup_printf (
        "%s/assets/latest/%d/hotspot?os=linux&architecture=%s&image_type=jdk&vendor=eclipse",
        state->api_base, major, state->arch);
      MajorFetch *fetch = g_new0 (MajorFetch, 1);
      NuvashaLauncherTaskScope *child;

      fetch->state = state;
      fetch->major_version = major;
      fetch->lts = runtime->lts;
      state->pending++;

      child = nuvashalauncher_download_json_metadata_cached_async (
        state->service, url, on_major_asset_loaded, fetch);
      nuvashalauncher_task_scope_release_when_done (child, cancellable);
    }
}

const char *
nuvashalauncher_java_release_provider (const NuvashaLauncherJavaRelease *release)
{
  return release->manifest_sha1 ? "Mojang" : "Eclipse Temurin";
}

gboolean
java_mojang_valid_sha1 (const char *hash)
{
  return hash && strlen (hash) == 40 && strspn (hash, "0123456789abcdef") == 40;
}

gboolean
java_mojang_parse_index (JsonObject *root, GPtrArray *releases)
{
  JsonObject *platform = json_object_field (root, "linux");
  if (!platform)
    return FALSE;

  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  JsonObjectIter iter;
  const char *component;
  JsonNode *entries;
  json_object_iter_init (&iter, platform);
  while (json_object_iter_next (&iter, &component, &entries))
    {
      if (!JSON_NODE_HOLDS_ARRAY (entries) ||
          (!g_str_has_prefix (component, "java-runtime-") && !g_str_equal (component, "jre-legacy")) ||
          g_str_has_suffix (component, "-snapshot"))
        continue;

      JsonArray *array = json_node_get_array (entries);
      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonObject *entry = nuvashalauncher_json_object_of (json_array_get_element (array, i));
          JsonObject *manifest = json_object_field (entry, "manifest");
          const char *version = json_string_field (json_object_field (entry, "version"), "name");
          const char *url = json_string_field (manifest, "url");
          const char *hash = json_string_field (manifest, "sha1");
          if (!version || !g_ascii_isdigit (*version) || !java_mojang_valid_sha1 (hash) ||
              !url || !g_str_has_prefix (url, "https://piston-meta.mojang.com/v1/packages/"))
            continue;

          guint64 major = g_ascii_strtoull (version, NULL, 10);
          if (!major || major > 999 || !g_hash_table_add (seen, (gpointer) hash))
            continue;

          NuvashaLauncherJavaRelease *r = g_new0 (NuvashaLauncherJavaRelease, 1);
          r->major_version = (int) major;
          r->lts = major == 8 || major == 11 || major == 17 || major == 21 || major == 25;
          r->release_name = g_strdup_printf ("java-%s", version);
          r->version_display = g_strdup (version);
          r->package_name = g_strdup (component);
          r->download_url = g_strdup (url);
          r->manifest_sha1 = g_strdup (hash);
          r->arch = g_strdup ("x64");
          g_ptr_array_add (releases, r);
        }
    }
  return TRUE;
}

typedef struct {
  ListState *state;
  NuvashaLauncherJavaRelease *release;
} ManifestSize;

/* The index reports the size of the manifest, not the runtime. Only use
 * cached metadata for display. Installation verifies the manifest anew. */
static void
on_manifest_size (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autofree ManifestSize *fetch = user_data;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, NULL);
  JsonObject *files = parser ? json_object_field (
    nuvashalauncher_json_object_of (json_parser_get_root (parser)), "files") : NULL;
  if (files)
    {
      JsonObjectIter iter;
      JsonNode *node;
      guint64 total = 0;
      json_object_iter_init (&iter, files);
      while (json_object_iter_next (&iter, NULL, &node))
        {
          JsonObject *item = nuvashalauncher_json_object_of (node);
          if (g_strcmp0 (json_string_field (item, "type"), "file") != 0)
            continue;
          JsonObject *raw = json_object_field (json_object_field (item, "downloads"), "raw");
          gint64 size = nuvashalauncher_json_object_get_int (raw, "size", -1);
          if (size < 0 || (guint64) size > JAVA_DOWNLOAD_MAX_UNPACKED_SIZE - total)
            {
              total = 0;
              break;
            }
          total += size;
        }
      fetch->release->size = total;
    }
  fetch->state->pending--;
  list_state_maybe_complete (fetch->state);
}

static void
on_mojang_index (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  ListState *state = user_data;
  g_autoptr (JsonParser) parser = nuvashalauncher_download_json_finish (result, &state->first_error);
  if (parser && !java_mojang_parse_index (
        nuvashalauncher_json_object_of (json_parser_get_root (parser)), state->releases))
    state->first_error = g_error_new_literal (NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
      NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT, "Missing Mojang Linux runtime index");
  gboolean cancelled = g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (state->scope));
  if (state->first_error || state->api_base || cancelled)
    {
      if (!state->first_error && !cancelled)
        list_temurin_releases (state);
      list_state_maybe_complete (state);
      return;
    }

  for (guint i = 0; i < state->releases->len; i++)
    {
      ManifestSize *fetch = g_new0 (ManifestSize, 1);
      fetch->state = state;
      fetch->release = g_ptr_array_index (state->releases, i);
      state->pending++;
      NuvashaLauncherTaskScope *child = nuvashalauncher_download_json_metadata_cached_async (
        state->service, fetch->release->download_url, on_manifest_size, fetch);
      nuvashalauncher_task_scope_release_when_done (
        child, nuvashalauncher_task_scope_get_cancellable (state->scope));
    }
  list_state_maybe_complete (state);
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

  g_autoptr (GSettings) settings = api_base ? NULL : nuvashalauncher_settings_open_java_downloads ();
  gboolean mojang = !api_base && (!settings || g_settings_get_uint (settings, "java-download-provider") == 0);

  if (arch == NULL || (mojang && !g_str_equal (arch, "x64")))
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
  if (!mojang)
    state->api_base = g_strdup (api_base ? api_base : NUVASHALAUNCHER_ADOPTIUM_API_BASE);
  state->arch = g_strdup (arch);
  state->releases = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_release_free);

  url = api_base ? g_strdup_printf ("%s/all.json", api_base)
                 : g_strdup ("https://piston-meta.mojang.com/v1/products/java-runtime/2ec0cc96c44e5a76b9c8b7c39df7210883d12871/all.json");
  child = nuvashalauncher_download_json_metadata_cached_async (
    service, url, on_mojang_index, state);
  nuvashalauncher_task_scope_release_when_done (
    child, nuvashalauncher_task_scope_get_cancellable (scope));

  return scope;
}

GPtrArray *
nuvashalauncher_java_download_list_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (
    nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"),
    NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

