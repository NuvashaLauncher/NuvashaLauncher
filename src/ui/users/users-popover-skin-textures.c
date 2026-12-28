/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin texture loading and cache management. */

#include "users-popover-private.h"
#include "util/fs.h"
#include "accounts/minecraft-services.h"
#include "widgets/ui-feedback.h"
#include "util/i18n.h"

#define PREVIEW_SKIN_URL "nuvashalauncher-preview-skin-url"
#define PREVIEW_CAPE_URL "nuvashalauncher-preview-cape-url"

typedef struct
{
  NuvashaLauncherSkinView *view;
  gboolean cape;
  char *url;
} SkinTextureLoad;

static void
skin_texture_load_free (SkinTextureLoad *load)
{
  g_clear_object (&load->view);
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

static void
on_view_http_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  SkinTextureLoad *load = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = nuvashalauncher_minecraft_services_send_finish (result, &error);
  if (load->cape && bytes != NULL)
    {
      g_autofree char *path = cached_cape_path (load->url);
      cache_cape_bytes_async (path, bytes);
    }
  finish_view_texture_load (load, bytes, error);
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
    {
      if (!nuvashalauncher_minecraft_services_load_texture (url, TRUE, NULL, on_view_http_loaded, load))
        skin_texture_load_free (load);
    }
  else
    {
      if (file == NULL)
        file = g_file_new_for_uri (url);
      g_file_load_bytes_async (file, NULL, on_view_file_loaded, load);
    }
}
