/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "test-modpack-common.h"
#include "curseforge/curseforge.h"
#include <libsoup/soup.h>

typedef struct {
  gboolean fail;
  guint downloads;
} PackServer;

static void
serve_pack (SoupServer *server G_GNUC_UNUSED, SoupServerMessage *msg,
            const char *path, GHashTable *query G_GNUC_UNUSED, gpointer data)
{
  PackServer *state = data;
  const char *body;
  g_autofree char *files = NULL;
  if (g_str_equal (path, "/v1/mods/files"))
    {
      int port = g_uri_get_port (soup_server_message_get_uri (msg));
      g_assert_cmpstr (soup_server_message_get_method (msg), ==, "POST");
      files = g_strdup_printf (
        "{\"data\":[{\"id\":22,\"modId\":2,\"fileName\":\"textures.zip\","
        "\"displayName\":\"Textures\",\"downloadUrl\":\"http://127.0.0.1:%d/textures\"},"
        "{\"id\":11,\"modId\":1,\"fileName\":\"example.jar\",\"displayName\":\"Example\","
        "\"downloadUrl\":\"http://127.0.0.1:%d/mod\","
        "\"dependencies\":[{\"modId\":9,\"relationType\":3}]}]}", port, port);
      body = files;
    }
  else if (g_str_equal (path, "/v1/mods"))
    body = "{\"data\":[{\"id\":1,\"name\":\"Example\",\"classId\":6},"
           "{\"id\":2,\"name\":\"Textures\",\"classId\":12}]}";
  else
    {
      g_assert_true (g_str_equal (path, "/textures") || g_str_equal (path, "/mod"));
      state->downloads++;
      if (state->fail && g_str_equal (path, "/mod"))
        {
          soup_server_message_set_status (msg, SOUP_STATUS_NOT_FOUND, NULL);
          return;
        }
      body = path + 1;
    }
  soup_server_message_set_status (msg, SOUP_STATUS_OK, NULL);
  soup_server_message_set_response (msg, g_str_has_prefix (path, "/v1/")
                                    ? "application/json" : "application/octet-stream",
                                    SOUP_MEMORY_COPY, body, strlen (body));
}

static void
check_item (const char *dir, NuvashaLauncherContentType type, const char *relative,
            const char *expected, const char *id)
{
  g_autofree char *path = g_build_filename (dir, relative, NULL);
  g_autofree char *contents = NULL;
  g_assert_true (g_file_get_contents (path, &contents, NULL, NULL));
  g_assert_cmpstr (contents, ==, expected);
  g_autoptr (GPtrArray) index = nuvashalauncher_content_index_load_sync (dir, type, NULL);
  g_assert_nonnull (index);
  g_assert_cmpuint (index->len, ==, 1);
  NuvashaLauncherContentIndexEntry *entry = g_ptr_array_index (index, 0);
  g_assert_cmpstr (entry->provider, ==, "CurseForge");
  g_assert_cmpstr (entry->version_id, ==, id);
  g_assert_cmpuint (entry->size, ==, strlen (expected));
}

static void
write_remote_pack (const char *archive)
{
  const char *manifest =
    "{\"manifestType\":\"minecraftModpack\",\"name\":\"Local\",\"version\":\"3\","
    "\"minecraft\":{\"version\":\"1.20.1\",\"recommendedRam\":4096,"
    "\"modLoaders\":[{\"id\":\"forge-47.2.0\",\"primary\":true}]},"
    "\"files\":[{\"projectID\":1,\"fileID\":11,\"required\":true},"
    "{\"projectID\":2,\"fileID\":22,\"required\":true}],\"overrides\":\"overrides\"}";
  const ZipEntry entries[] = {
    { "manifest.json", manifest, strlen (manifest), AE_IFREG, NULL },
    ZIP_FILE ("overrides/config/local.txt", "local"),
  };
  zip_write (archive, entries, G_N_ELEMENTS (entries));
}
