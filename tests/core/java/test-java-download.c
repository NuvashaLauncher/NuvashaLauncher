/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for Mojang and Eclipse Temurin discovery and installation (nuvashalauncher-java-download). */
#define _GNU_SOURCE

#include "java/java-download-private.h"
#include "download/download.h"
#include "util/fs.h"

#include <archive.h>
#include <archive_entry.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
  SoupServer *server;
  char *base;
  char *good_tar_gz;
  gsize good_tar_gz_len;
  char *good_sha256;
  char *evil_tar_gz;
  gsize evil_tar_gz_len;
  char *evil_sha256;
  char *symlink_escape_tar_gz;
  gsize symlink_escape_tar_gz_len;
  char *symlink_escape_sha256;
} Fixture;

static Fixture fixture;

static gboolean
build_tar_gz_memory (const char *const *paths,
                     const char *const *contents,
                     const mode_t *modes,
                     const char *const *symlinks,
                     gsize count,
                     char **out_data,
                     gsize *out_len)
{
  struct archive *a = archive_write_new ();
  gsize capacity = 65536;
  char *buffer = g_malloc (capacity);
  size_t used = 0;

  archive_write_add_filter_gzip (a);
  archive_write_set_format_pax_restricted (a);
  g_assert_cmpint (archive_write_open_memory (a, buffer, capacity, &used), ==, ARCHIVE_OK);

  for (gsize i = 0; i < count; i++)
    {
      struct archive_entry *entry = archive_entry_new ();
      archive_entry_set_pathname (entry, paths[i]);
      archive_entry_set_perm (entry, modes[i] & 0777);

      if (symlinks != NULL && symlinks[i] != NULL)
        {
          archive_entry_set_filetype (entry, AE_IFLNK);
          archive_entry_set_symlink (entry, symlinks[i]);
          archive_entry_set_size (entry, 0);
          g_assert_cmpint (archive_write_header (a, entry), ==, ARCHIVE_OK);
        }
      else if (S_ISDIR (modes[i]))
        {
          archive_entry_set_filetype (entry, AE_IFDIR);
          archive_entry_set_size (entry, 0);
          g_assert_cmpint (archive_write_header (a, entry), ==, ARCHIVE_OK);
        }
      else
        {
          gsize len = contents[i] != NULL ? strlen (contents[i]) : 0;
          archive_entry_set_filetype (entry, AE_IFREG);
          archive_entry_set_size (entry, (la_int64_t) len);
          g_assert_cmpint (archive_write_header (a, entry), ==, ARCHIVE_OK);
          if (len > 0)
            g_assert_cmpint (archive_write_data (a, contents[i], len), ==, (la_ssize_t) len);
        }

      archive_entry_free (entry);
    }

  g_assert_cmpint (archive_write_close (a), ==, ARCHIVE_OK);
  archive_write_free (a);

  *out_data = buffer;
  *out_len = used;
  return TRUE;
}

static void
reply_with (SoupServerMessage *message, guint status,
            const char *content_type, const char *body, gsize length)
{
  soup_server_message_set_status (message, status, NULL);
  if (body != NULL)
    soup_server_message_set_response (message, content_type, SOUP_MEMORY_COPY,
                                      body, length);
}

static const char bad_manifest[] =
  "{\"files\":{\"bin/link\":{\"type\":\"link\",\"target\":\"../../outside\"}}}";

static void
server_handler (SoupServer *server G_GNUC_UNUSED,
                SoupServerMessage *message,
                const char *path,
                GHashTable *query,
                gpointer user_data)
{
  Fixture *self = user_data;
  const char *host_arch = nuvashalauncher_java_download_host_arch ();

  if (g_str_equal (path, "/manifest.json"))
    {
      reply_with (message, 200, "application/json", bad_manifest, strlen (bad_manifest));
      return;
    }

  if (g_str_equal (path, "/all.json"))
    {
      const int majors[] = { 8, 17, 21, 21, 25 };
      g_autoptr (GString) json = g_string_new ("{\"linux\":{\"java-runtime-test\":[");
      for (guint i = 0; i < G_N_ELEMENTS (majors); i++)
        g_string_append_printf (json,
          "%s{\"version\":{\"name\":\"%d.0.1\"},\"manifest\":{"
          "\"url\":\"https://piston-meta.mojang.com/v1/packages/%u/manifest.json\","
          "\"sha1\":\"%040u\"}}", i ? "," : "", majors[i], i, i);
      g_string_append (json, "]}}");
      reply_with (message, 200, "application/json", json->str, json->len);
      return;
    }

  /* Temurin-only majors must never be requested. */
  g_assert_cmpstr (path, !=, "/assets/latest/24/hotspot");

  if (g_str_equal (path, "/assets/latest/21/hotspot"))
    {
      const char *req_arch = query != NULL ? g_hash_table_lookup (query, "architecture") : NULL;
      g_assert_cmpstr (req_arch, ==, host_arch);

      g_autofree char *json = g_strdup_printf (
        "[{\"release_name\":\"jdk-21.0.5+11\","
        "\"version\":{\"major\":21,\"semver\":\"21.0.5+11\"},"
        "\"binary\":{\"os\":\"linux\",\"architecture\":\"%s\",\"image_type\":\"jdk\","
        "\"package\":{\"name\":\"OpenJDK21U-jdk_%s_linux_hotspot_21.0.5_11.tar.gz\","
        "\"link\":\"%s/files/temurin-21.tar.gz\","
        "\"checksum\":\"%s\",\"size\":%" G_GSIZE_FORMAT "}}}]",
        host_arch, host_arch, self->base, self->good_sha256, self->good_tar_gz_len);
      reply_with (message, 200, "application/json", json, strlen (json));
      return;
    }

  if (g_str_equal (path, "/assets/latest/17/hotspot"))
    {
      g_autofree char *json = g_strdup_printf (
        "[{\"release_name\":\"jdk-17.0.13+11\","
        "\"version\":{\"major\":17,\"semver\":\"17.0.13+11\"},"
        "\"binary\":{\"os\":\"linux\",\"architecture\":\"%s\",\"image_type\":\"jdk\","
        "\"package\":{\"name\":\"OpenJDK17U-jdk_%s_linux_hotspot_17.0.13_11.tar.gz\","
        "\"link\":\"%s/files/temurin-21.tar.gz\","
        "\"checksum\":\"%s\",\"size\":%" G_GSIZE_FORMAT "}}}]",
        host_arch, host_arch, self->base, self->good_sha256, self->good_tar_gz_len);
      reply_with (message, 200, "application/json", json, strlen (json));
      return;
    }

  if (g_str_equal (path, "/assets/latest/8/hotspot"))
    {
      /* Return a mismatched architecture to confirm host-arch filtering. */
      const char *other_arch = g_str_equal (host_arch, "x64") ? "aarch64" : "x64";
      g_autofree char *json = g_strdup_printf (
        "[{\"release_name\":\"jdk8u432-b06\","
        "\"version\":{\"major\":8,\"semver\":\"8.0.432+6\"},"
        "\"binary\":{\"os\":\"linux\",\"architecture\":\"%s\",\"image_type\":\"jdk\","
        "\"package\":{\"name\":\"OpenJDK8U.tar.gz\","
        "\"link\":\"%s/files/temurin-21.tar.gz\","
        "\"checksum\":\"%s\",\"size\":%" G_GSIZE_FORMAT "}}}]",
        other_arch, self->base, self->good_sha256, self->good_tar_gz_len);
      reply_with (message, 200, "application/json", json, strlen (json));
      return;
    }

  if (g_str_equal (path, "/assets/latest/25/hotspot"))
    {
      /* 404 for a version unavailable on this arch should be skipped cleanly. */
      reply_with (message, 404, "text/plain", "not found", 9);
      return;
    }

  if (g_str_equal (path, "/files/temurin-21.tar.gz"))
    {
      reply_with (message, 200, "application/gzip",
                  self->good_tar_gz, self->good_tar_gz_len);
      return;
    }

  if (g_str_equal (path, "/files/evil.tar.gz"))
    {
      reply_with (message, 200, "application/gzip",
                  self->evil_tar_gz, self->evil_tar_gz_len);
      return;
    }

  if (g_str_equal (path, "/files/symlink-escape.tar.gz"))
    {
      reply_with (message, 200, "application/gzip",
                  self->symlink_escape_tar_gz, self->symlink_escape_tar_gz_len);
      return;
    }

  reply_with (message, 404, NULL, NULL, 0);
}

static void
fixture_setup (void)
{
  g_autoptr (GError) error = NULL;
  GSList *uris;
  GUri *uri;

  {
    const char *const paths[] = {
      "jdk-21.0.5+11/",
      "jdk-21.0.5+11/bin/",
      "jdk-21.0.5+11/bin/java",
      "jdk-21.0.5+11/lib/",
      "jdk-21.0.5+11/lib/libawt_xawt.so",
      "jdk-21.0.5+11/lib/link-to-java"
    };
    const char *const contents[] = {
      NULL, NULL, "#!/bin/sh\necho java\n", NULL, "ELF", NULL
    };
    const mode_t modes[] = {
      S_IFDIR | 0755, S_IFDIR | 0755, S_IFREG | 0755,
      S_IFDIR | 0755, S_IFREG | 0644, S_IFLNK | 0777
    };
    const char *const symlinks[] = {
      NULL, NULL, NULL, NULL, NULL, "../bin/java"
    };

    build_tar_gz_memory (paths, contents, modes, symlinks, G_N_ELEMENTS (paths),
                         &fixture.good_tar_gz, &fixture.good_tar_gz_len);
    fixture.good_sha256 = g_compute_checksum_for_data (
      G_CHECKSUM_SHA256, (const guchar *) fixture.good_tar_gz, fixture.good_tar_gz_len);
  }

  {
    const char *const paths[] = {
      "jdk-21.0.5+11/",
      "jdk-21.0.5+11/../../escape.txt"
    };
    const char *const contents[] = { NULL, "pwn" };
    const mode_t modes[] = { S_IFDIR | 0755, S_IFREG | 0644 };

    build_tar_gz_memory (paths, contents, modes, NULL, G_N_ELEMENTS (paths),
                         &fixture.evil_tar_gz, &fixture.evil_tar_gz_len);
    fixture.evil_sha256 = g_compute_checksum_for_data (
      G_CHECKSUM_SHA256, (const guchar *) fixture.evil_tar_gz, fixture.evil_tar_gz_len);
  }

  {
    const char *const paths[] = {
      "jdk-21.0.5+11/",
      "jdk-21.0.5+11/bin/",
      "jdk-21.0.5+11/bin/java",
      "jdk-21.0.5+11/bin/badlink"
    };
    const char *const contents[] = { NULL, NULL, "#!/bin/sh\n", NULL };
    const mode_t modes[] = {
      S_IFDIR | 0755, S_IFDIR | 0755, S_IFREG | 0755, S_IFLNK | 0777
    };
    const char *const symlinks[] = { NULL, NULL, NULL, "../../etc/passwd" };

    build_tar_gz_memory (paths, contents, modes, symlinks, G_N_ELEMENTS (paths),
                         &fixture.symlink_escape_tar_gz,
                         &fixture.symlink_escape_tar_gz_len);
    fixture.symlink_escape_sha256 = g_compute_checksum_for_data (
      G_CHECKSUM_SHA256, (const guchar *) fixture.symlink_escape_tar_gz,
      fixture.symlink_escape_tar_gz_len);
  }

  fixture.server = soup_server_new (NULL, NULL);
  soup_server_add_handler (fixture.server, NULL, server_handler, &fixture, NULL);
  g_assert_true (soup_server_listen_local (fixture.server, 0,
                                           SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
  g_assert_no_error (error);

  uris = soup_server_get_uris (fixture.server);
  g_assert_nonnull (uris);
  uri = uris->data;
  fixture.base = g_strdup_printf ("http://127.0.0.1:%d", g_uri_get_port (uri));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
}

static void
fixture_teardown (void)
{
  if (fixture.server != NULL)
    {
      soup_server_disconnect (fixture.server);
      g_clear_object (&fixture.server);
    }
  g_clear_pointer (&fixture.base, g_free);
  g_clear_pointer (&fixture.good_tar_gz, g_free);
  g_clear_pointer (&fixture.good_sha256, g_free);
  g_clear_pointer (&fixture.evil_tar_gz, g_free);
  g_clear_pointer (&fixture.evil_sha256, g_free);
  g_clear_pointer (&fixture.symlink_escape_tar_gz, g_free);
  g_clear_pointer (&fixture.symlink_escape_sha256, g_free);
}

typedef struct {
  GMainLoop *loop;
  GPtrArray *releases;
  char *installed_path;
  GError *error;
  gboolean saw_downloading;
  gboolean saw_extracting;
} AsyncCall;

static void
on_list_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncCall *call = user_data;
  call->releases = nuvashalauncher_java_download_list_finish (result, &call->error);
  g_main_loop_quit (call->loop);
}

typedef struct {
  AsyncCall *call;
  guint *destroyed;
} ProgressContext;

static void
on_progress_context_destroy (gpointer data)
{
  ProgressContext *ctx = data;
  if (ctx->destroyed != NULL)
    (*ctx->destroyed)++;
  g_free (ctx);
}

static void
on_install_progress (NuvashaLauncherJavaDownloadStage stage,
                     goffset bytes_done G_GNUC_UNUSED,
                     goffset bytes_total G_GNUC_UNUSED,
                     gpointer user_data)
{
  ProgressContext *ctx = user_data;
  AsyncCall *call = ctx->call;
  if (stage == NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_DOWNLOADING)
    call->saw_downloading = TRUE;
  else if (stage == NUVASHALAUNCHER_JAVA_DOWNLOAD_STAGE_EXTRACTING)
    call->saw_extracting = TRUE;
}

static void
on_install_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  AsyncCall *call = user_data;
  call->installed_path = nuvashalauncher_java_download_install_finish (result, &call->error);
  g_main_loop_quit (call->loop);
}

static void
test_host_arch (void)
{
  const char *arch = nuvashalauncher_java_download_host_arch ();
  g_assert_nonnull (arch);
  g_assert_cmpstr (arch, !=, "");
}

static void
test_list_and_install_temurin (void)
{
  NuvashaLauncherDownloadService *service = nuvashalauncher_download_service_new ();
  g_autofree char *tmp_dir = g_dir_make_tmp ("nuvashalauncher-test-java-dl-XXXXXX", NULL);
  AsyncCall list_call = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *scope;

  scope = nuvashalauncher_java_download_list_async (
    service, fixture.base, on_list_done, &list_call);
  g_main_loop_run (list_call.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (list_call.loop);

  g_assert_no_error (list_call.error);
  g_assert_nonnull (list_call.releases);
  /* Only 21 and 17 matched host arch; 8 had wrong arch, 25 returned 404. */
  g_assert_cmpuint (list_call.releases->len, ==, 2);

  NuvashaLauncherJavaRelease *r0 = g_ptr_array_index (list_call.releases, 0);
  NuvashaLauncherJavaRelease *r1 = g_ptr_array_index (list_call.releases, 1);
  g_assert_cmpint (r0->major_version, ==, 21);
  g_assert_true (r0->lts);
  g_assert_cmpstr (r0->version_display, ==, "21.0.5+11");
  g_assert_cmpint (r1->major_version, ==, 17);
  g_assert_true (r1->lts);

  g_assert_false (nuvashalauncher_java_download_is_installed (r0, tmp_dir));

  AsyncCall install_call = { .loop = g_main_loop_new (NULL, FALSE) };
  guint progress_destroyed = 0;
  ProgressContext *ctx = g_new0 (ProgressContext, 1);
  ctx->call = &install_call;
  ctx->destroyed = &progress_destroyed;
  scope = nuvashalauncher_java_download_install_async (
    service, r0, tmp_dir, on_install_progress, ctx, on_progress_context_destroy,
    on_install_done, &install_call);
  g_main_loop_run (install_call.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (install_call.loop);

  g_assert_no_error (install_call.error);
  g_assert_nonnull (install_call.installed_path);
  g_assert_true (install_call.saw_extracting);
  g_assert_cmpuint (progress_destroyed, ==, 1);
  g_assert_true (g_file_test (install_call.installed_path, G_FILE_TEST_IS_EXECUTABLE));
  g_assert_true (nuvashalauncher_java_download_is_installed (r0, tmp_dir));

  g_free (install_call.installed_path);
  g_ptr_array_unref (list_call.releases);
  nuvashalauncher_fs_remove_tree (tmp_dir);
  nuvashalauncher_download_service_free (service);
}

static void
test_runtime_replacement (void)
{
  g_autofree char *root = g_dir_make_tmp ("nuvasha-java-replace-XXXXXX", NULL);
  g_autofree char *url = g_strconcat (fixture.base, "/files/temurin-21.tar.gz", NULL);
  NuvashaLauncherJavaRelease release = {
    .major_version = 21, .release_name = "jdk-21.0.5+11",
    .download_url = url, .size = fixture.good_tar_gz_len
  };
  g_autofree char *name = nuvashalauncher_java_download_install_dir_name (&release);
  g_autofree char *bin = g_build_filename (root, name, "bin", NULL);
  g_autofree char *old_java = g_build_filename (bin, "java", NULL);
  g_assert_cmpint (g_mkdir_with_parents (bin, 0700), ==, 0);
  g_assert_true (g_file_set_contents (old_java, "previous runtime", -1, NULL));
  g_assert_cmpint (g_chmod (old_java, 0700), ==, 0);
  NuvashaLauncherDownloadService *service = nuvashalauncher_download_service_new ();
  const char *hashes[] = { "invalid", fixture.evil_sha256, fixture.good_sha256 };
  for (guint i = 0; i < G_N_ELEMENTS (hashes); i++)
    {
      release.sha256 = (char *) hashes[i];
      AsyncCall call = { .loop = g_main_loop_new (NULL, FALSE) };
      guint destroyed = 0;
      ProgressContext *ctx = g_new0 (ProgressContext, 1);
      ctx->call = &call;
      ctx->destroyed = &destroyed;
      NuvashaLauncherTaskScope *scope = nuvashalauncher_java_download_install_async (
        service, &release, root, on_install_progress, ctx, on_progress_context_destroy,
        on_install_done, &call);
      g_main_loop_run (call.loop);
      nuvashalauncher_task_scope_unref (scope);
      g_main_loop_unref (call.loop);
      g_assert_cmpuint (destroyed, ==, 1);
      g_autofree char *contents = NULL;
      if (i < 2)
        {
          g_assert_null (call.installed_path);
          if (i == 0)
            g_assert_error (call.error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                            NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT);
          else
            g_assert_error (call.error, NUVASHALAUNCHER_DOWNLOAD_ERROR,
                            NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM);
          g_clear_error (&call.error);
          g_assert_false (call.saw_extracting);
          g_assert_true (g_file_get_contents (old_java, &contents, NULL, NULL));
          g_assert_cmpstr (contents, ==, "previous runtime");
        }
      else
        {
          g_assert_no_error (call.error);
          g_assert_true (call.saw_extracting);
          g_assert_true (g_file_test (call.installed_path, G_FILE_TEST_IS_EXECUTABLE));
          g_assert_true (g_file_get_contents (call.installed_path, &contents, NULL, NULL));
          g_assert_cmpstr (contents, !=, "previous runtime");
          g_free (call.installed_path);
        }
    }
  nuvashalauncher_download_service_unref (service);
  nuvashalauncher_fs_remove_tree (root);
}

static void
test_rejects_unsafe_archives (void)
{
  NuvashaLauncherDownloadService *service = nuvashalauncher_download_service_new ();
  g_autofree char *tmp_dir = g_dir_make_tmp ("nuvashalauncher-test-java-sec-XXXXXX", NULL);
  g_autofree char *evil_url = g_strdup_printf ("%s/files/evil.tar.gz", fixture.base);
  g_autofree char *sym_url = g_strdup_printf ("%s/files/symlink-escape.tar.gz", fixture.base);

  NuvashaLauncherJavaRelease evil = {
    .major_version = 21,
    .release_name = "jdk-21.0.5+11",
    .download_url = evil_url,
    .sha256 = fixture.evil_sha256,
    .size = fixture.evil_tar_gz_len
  };

  AsyncCall call1 = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *scope = nuvashalauncher_java_download_install_async (
    service, &evil, tmp_dir, NULL, NULL, NULL, on_install_done, &call1);
  g_main_loop_run (call1.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (call1.loop);

  g_assert_null (call1.installed_path);
  g_assert_error (call1.error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE);
  g_clear_error (&call1.error);

  NuvashaLauncherJavaRelease sym = {
    .major_version = 21,
    .release_name = "jdk-21.0.5+11",
    .download_url = sym_url,
    .sha256 = fixture.symlink_escape_sha256,
    .size = fixture.symlink_escape_tar_gz_len
  };

  AsyncCall call2 = { .loop = g_main_loop_new (NULL, FALSE) };
  scope = nuvashalauncher_java_download_install_async (
    service, &sym, tmp_dir, NULL, NULL, NULL, on_install_done, &call2);
  g_main_loop_run (call2.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (call2.loop);

  g_assert_null (call2.installed_path);
  g_assert_error (call2.error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_ARCHIVE);
  g_clear_error (&call2.error);

  NuvashaLauncherJavaRelease invalid = {
    .major_version = 21,
    .release_name = "jdk-21.0.5+11",
    .download_url = "",
    .sha256 = "not-a-sha256",
  };
  AsyncCall call3 = { .loop = g_main_loop_new (NULL, FALSE) };
  guint early_destroyed = 0;
  ProgressContext *early_ctx = g_new0 (ProgressContext, 1);
  early_ctx->call = &call3;
  early_ctx->destroyed = &early_destroyed;
  scope = nuvashalauncher_java_download_install_async (
    service, &invalid, tmp_dir, on_install_progress, early_ctx, on_progress_context_destroy,
    on_install_done, &call3);
  g_main_loop_run (call3.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (call3.loop);

  g_assert_cmpuint (early_destroyed, ==, 1);
  g_assert_null (call3.installed_path);
  g_assert_error (call3.error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT);
  g_clear_error (&call3.error);

  nuvashalauncher_fs_remove_tree (tmp_dir);
  nuvashalauncher_download_service_free (service);
}

static void
test_mojang_index (void)
{
  const char *entry =
    "{\"version\":{\"name\":\"8u202\"},\"manifest\":{"
    "\"url\":\"https://piston-meta.mojang.com/v1/packages/test/manifest.json\","
    "\"sha1\":\"0123456789012345678901234567890123456789\"}}";
  g_autofree char *json = g_strdup_printf (
    "{\"linux\":{\"jre-legacy\":[%s],\"java-runtime-beta\":[%s],"
    "\"java-runtime-gamma\":[{}]},\"windows-x64\":{}}", entry, entry);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_assert_true (json_parser_load_from_data (parser, json, -1, NULL));
  g_autoptr (GPtrArray) releases = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_java_release_free);
  g_assert_true (java_mojang_parse_index (json_node_get_object (json_parser_get_root (parser)), releases));
  g_assert_cmpuint (releases->len, ==, 1);
  g_autoptr (NuvashaLauncherJavaRelease) release =
    nuvashalauncher_java_release_copy (g_ptr_array_index (releases, 0));
  g_assert_cmpint (release->major_version, ==, 8);
  g_assert_cmpstr (nuvashalauncher_java_release_provider (release), ==, "Mojang");
  g_autofree char *dir = nuvashalauncher_java_download_install_dir_name (release);
  g_assert_cmpstr (dir, ==, "mojang-java-8u202");
}

static void
test_mojang_invalid_manifest (void)
{
  NuvashaLauncherDownloadService *service = nuvashalauncher_download_service_new ();
  g_autofree char *tmp = g_dir_make_tmp ("nuvasha-mojang-XXXXXX", NULL);
  g_autofree char *url = g_strdup_printf ("%s/manifest.json", fixture.base);
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, bad_manifest, -1);
  NuvashaLauncherJavaRelease release = {
    .major_version = 21, .download_url = url, .manifest_sha1 = hash
  };
  AsyncCall call = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *scope = nuvashalauncher_java_download_install_async (
    service, &release, tmp, NULL, NULL, NULL, on_install_done, &call);
  g_main_loop_run (call.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (call.loop);
  g_assert_null (call.installed_path);
  g_assert_error (call.error, NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR,
                  NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR_FORMAT);
  g_clear_error (&call.error);
  g_assert_cmpint (g_rmdir (tmp), ==, 0);
  nuvashalauncher_download_service_unref (service);
}

int
main (int argc, char **argv)
{
  int status;

  g_test_init (&argc, &argv, NULL);
  fixture_setup ();
  g_test_add_func ("/java-download/runtime-replacement", test_runtime_replacement);
  g_test_add_func ("/java-download/mojang-index", test_mojang_index);
  g_test_add_func ("/java-download/mojang-invalid-manifest", test_mojang_invalid_manifest);

  g_test_add_func ("/java-download/host-arch", test_host_arch);
  g_test_add_func ("/java-download/list-and-install", test_list_and_install_temurin);
  g_test_add_func ("/java-download/rejects-unsafe-archives", test_rejects_unsafe_archives);

  status = g_test_run ();
  fixture_teardown ();
  return status;
}
