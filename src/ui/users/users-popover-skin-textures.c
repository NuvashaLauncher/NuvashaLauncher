/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin texture loading and cache management. */

#include "users-popover-private.h"
#include "util/fs.h"
#include "accounts/minecraft-services.h"
#include "widgets/ui-feedback.h"
#include "util/i18n.h"
#include <libsoup/soup.h>

#define MAX_SKIN_TEXTURE_RETRIES 2
#define PREVIEW_SKIN_URL "nuvashalauncher-preview-skin-url"
#define PREVIEW_CAPE_URL "nuvashalauncher-preview-cape-url"

typedef struct
{
  NuvashaLauncherSkinView *view;
  gboolean cape;
  char *url;
  SoupMessage *message;
  guint attempt;
} SkinTextureLoad;

static void
skin_texture_load_free (SkinTextureLoad *load)
{
  g_clear_object (&load->view);
  g_clear_object (&load->message);
  g_free (load->url);
  g_free (load);
}

static void
finish_view_texture_load (SkinTextureLoad *load, GBytes *bytes, GError *error)
{
  g_autoptr (GdkTexture) texture = NULL;
  g_autoptr (GError) decode_error = NULL;
  const char *requested_url = g_object_get_data (G_OBJECT (load->view),
                                                  load->cape ? PREVIEW_CAPE_URL : PREVIEW_SKIN_URL);

  if (load->cape && load->message != NULL && bytes != NULL)
    {
      g_autofree char *path = cached_cape_path (load->url);
      cache_cape_bytes_async (path, bytes);
    }
  if (g_strcmp0 (requested_url, load->url) != 0)
    {
      skin_texture_load_free (load);
      return;
    }
  if (bytes != NULL)
    texture = gdk_texture_new_from_bytes (bytes, &decode_error);
  const GError *report_error = error != NULL ? error : decode_error;
  if (texture == NULL && report_error != NULL)
    {
      GtkLabel *label = g_object_get_data (G_OBJECT (load->view), "preview-error");
      if (label != NULL && !nuvashalauncher_error_is_cancelled (report_error))
        nuvashalauncher_ui_error_label (label, report_error);
    }
  if (texture != NULL)
    {
      GtkLabel *label = g_object_get_data (G_OBJECT (load->view), "preview-error");
      if (label != NULL)
        nuvashalauncher_ui_clear_error_label (label);
      if (load->cape)
        nuvashalauncher_skin_view_set_cape (load->view, texture);
      else
        nuvashalauncher_skin_view_set_skin (load->view, texture);
    }
  skin_texture_load_free (load);
}

static void
on_view_file_loaded (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinTextureLoad *load = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_file_load_bytes_finish (G_FILE (source), result, NULL, &error);

  finish_view_texture_load (load, bytes, error);
}

static void start_view_http_load (SkinTextureLoad *load);

static gboolean
retry_view_http_load (gpointer user_data)
{
  SkinTextureLoad *load = user_data;

  start_view_http_load (load);
  return G_SOURCE_REMOVE;
}

static gboolean
skin_http_should_retry (SoupMessage *message, const GError *error, guint attempt)
{
  guint status = message != NULL ? soup_message_get_status (message) : 0;

  if (attempt >= MAX_SKIN_TEXTURE_RETRIES)
    return FALSE;
  if (nuvashalauncher_error_is_cancelled (error))
    return FALSE;
  if (status == 429 || status >= 500)
    return TRUE;
  return error != NULL && status == 0;
}

static void
on_view_http_loaded (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinTextureLoad *load = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = soup_session_send_and_read_finish (
    SOUP_SESSION (source), result, &error);
  guint status = load->message != NULL ? soup_message_get_status (load->message) : 0;

  if (load->message != NULL && !SOUP_STATUS_IS_SUCCESSFUL (status))
    {
      g_clear_pointer (&bytes, g_bytes_unref);
      if (skin_http_should_retry (load->message, error, load->attempt))
        {
          guint delay = nuvashalauncher_minecraft_services_retry_delay (
            load->message, load->attempt);
          load->attempt++;
          g_clear_object (&load->message);
          g_timeout_add_seconds (MIN (delay, 10u), retry_view_http_load, load);
          return;
        }
      g_clear_error (&error);
      g_set_error (&error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                   NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
                   "skin request returned HTTP status %u", status);
    }
  else if (bytes == NULL &&
           skin_http_should_retry (load->message, error, load->attempt))
    {
      guint delay = nuvashalauncher_minecraft_services_retry_delay (
        load->message, load->attempt);
      load->attempt++;
      g_clear_object (&load->message);
      g_timeout_add_seconds (MIN (delay, 10u), retry_view_http_load, load);
      return;
    }

  finish_view_texture_load (load, bytes, error);
}

static void
start_view_http_load (SkinTextureLoad *load)
{
  g_autoptr (SoupSession) session = nuvashalauncher_minecraft_services_session ();

  g_clear_object (&load->message);
  load->message = soup_message_new ("GET", load->url);
  if (load->message == NULL)
    {
      skin_texture_load_free (load);
      return;
    }
  soup_session_send_and_read_async (session, load->message,
                                    G_PRIORITY_DEFAULT, NULL,
                                    on_view_http_loaded, load);
}

void
load_view_texture (NuvashaLauncherSkinView *view, const char *url, gboolean cape)
{
  g_autoptr (GFile) file = NULL;
  g_autofree char *cached = NULL;
  gboolean is_http;
  SkinTextureLoad *load;

  g_object_set_data_full (G_OBJECT (view), cape ? PREVIEW_CAPE_URL : PREVIEW_SKIN_URL,
                          g_strdup (url), g_free);
  if (url == NULL || *url == '\0')
    {
      if (cape)
        nuvashalauncher_skin_view_set_cape (view, NULL);
      else
        nuvashalauncher_skin_view_set_skin (view, NULL);
      return;
    }
  is_http = g_str_has_prefix (url, "http://") || g_str_has_prefix (url, "https://");
  if (cape && is_http)
    {
      cached = cached_cape_path (url);
      if (cached != NULL && g_file_test (cached, G_FILE_TEST_IS_REGULAR))
        file = g_file_new_for_path (cached);
    }
  if (file == NULL && is_http && nuvashalauncher_users_network_disabled ())
    return;
  load = g_new0 (SkinTextureLoad, 1);
  load->view = g_object_ref (view);
  load->cape = cape;
  load->url = g_strdup (url);

  if (file == NULL && is_http)
    start_view_http_load (load);
  else
    {
      if (file == NULL)
        file = g_file_new_for_uri (url);
      g_file_load_bytes_async (file, NULL, on_view_file_loaded, load);
    }
}
