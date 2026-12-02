/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Avatar and skin texture loading. */
#include "users-popover-private.h"
#include "fs.h"
#include "i18n.h"
#include "minecraft-services.h"
#include <libsoup/soup.h>

#define AVATAR_SIZE 40
#define SKIN_SIZE 64
#define FACE_SIZE 8
#define FACE_X 8
#define FACE_Y 8

GdkTexture *
face_texture (GdkTexture *skin)
{
  gsize skin_stride = 0;
  gsize face_stride = (gsize) AVATAR_SIZE * 4;
  g_autofree guchar *pixels = NULL;
  g_autofree guchar *face = NULL;
  g_autoptr (GBytes) bytes = NULL;

  if (skin == NULL || gdk_texture_get_width (skin) != SKIN_SIZE ||
      (gdk_texture_get_height (skin) != SKIN_SIZE &&
       gdk_texture_get_height (skin) != SKIN_SIZE / 2))
    return NULL;

  skin_stride = (gsize) SKIN_SIZE * 4;
  pixels = g_malloc (skin_stride * SKIN_SIZE);

  /* What comes back is four bytes to a pixel, blue first, which is a
     format a texture of its own is made of. */
  gdk_texture_download (skin, pixels, skin_stride);

  face = g_malloc0 (face_stride * AVATAR_SIZE);

  for (int y = 0; y < AVATAR_SIZE; y++)
    {
      for (int x = 0; x < AVATAR_SIZE; x++)
        {
          int from_x = FACE_X + x * FACE_SIZE / AVATAR_SIZE;
          int from_y = FACE_Y + y * FACE_SIZE / AVATAR_SIZE;
          const guchar *from = pixels + (gsize) from_y * skin_stride +
                               (gsize) from_x * 4;

          memcpy (face + (gsize) y * face_stride + (gsize) x * 4, from, 4);
        }
    }

  bytes = g_bytes_new_take (g_steal_pointer (&face),
                            face_stride * AVATAR_SIZE);
  return gdk_memory_texture_new (AVATAR_SIZE, AVATAR_SIZE,
                                 GDK_MEMORY_B8G8R8A8, bytes, face_stride);
}

typedef struct
{
  NuvashaLauncherUsersPopover *owner;
  GtkImage *image;
  GHashTable *cache;
  SoupMessage *message;
  char *url;
} AvatarLoad;

static void
avatar_load_free (AvatarLoad *load)
{
  g_clear_object (&load->image);
  g_clear_pointer (&load->cache, g_hash_table_unref);
  g_clear_object (&load->message);
  g_free (load->url);
  g_free (load);
}

static void
apply_avatar_bytes (AvatarLoad *load, GBytes *bytes)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) skin = NULL;
  g_autoptr (GdkTexture) face = NULL;

  if (bytes == NULL)
    return;

  skin = gdk_texture_new_from_bytes (bytes, &error);
  if (skin == NULL)
    return;

  face = face_texture (skin);
  if (face == NULL)
    return;

  if (g_str_has_prefix (load->url, "http://") ||
      g_str_has_prefix (load->url, "https://"))
    {
      g_autofree char *cached = cached_skin_path (load->url);
      if (cached != NULL)
        cache_skin_bytes_async (cached, bytes);
    }
  g_hash_table_replace (load->cache, g_strdup (load->url),
                        g_object_ref (face));
  {
    const char *bound_url =
      g_object_get_data (G_OBJECT (load->image), "nuvashalauncher-avatar-url");
    if (bound_url == NULL || g_strcmp0 (bound_url, load->url) == 0)
      gtk_image_set_from_paintable (load->image, GDK_PAINTABLE (face));
  }
}

static void
on_skin_file_loaded (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AvatarLoad *load = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_file_load_bytes_finish (G_FILE (source), result, NULL, &error);

  apply_avatar_bytes (load, bytes);
  avatar_load_free (load);
}

static void
on_skin_http_loaded (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AvatarLoad *load = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = soup_session_send_and_read_finish (
    SOUP_SESSION (source), result, &error);
  guint status = load->message != NULL ? soup_message_get_status (load->message) : 0;

  if (bytes != NULL && (load->message == NULL || SOUP_STATUS_IS_SUCCESSFUL (status)))
    apply_avatar_bytes (load, bytes);
  avatar_load_free (load);
}

gboolean
nuvashalauncher_users_network_disabled (void)
{
  return g_getenv ("NUVASHALAUNCHER_TEST_NO_NETWORK") != NULL;
}

/* Load the face from @url without blocking the UI. */
void
nuvashalauncher_users_set_avatar (NuvashaLauncherUsersPopover *self,
            GtkImage        *image,
            const char       *url)
{
  GdkTexture *cached = NULL;
  AvatarLoad *load = NULL;
  gboolean is_http;

  if (url == NULL || *url == '\0')
    return;

  cached = g_hash_table_lookup (self->avatar_cache, url);
  if (cached != NULL)
    {
      gtk_image_set_from_paintable (image, GDK_PAINTABLE (cached));
      return;
    }

  is_http = g_str_has_prefix (url, "http://") || g_str_has_prefix (url, "https://");
  if (is_http)
    {
      g_autofree char *disk_cached = cached_skin_path (url);
      if (disk_cached != NULL && nuvashalauncher_users_set_local_avatar (image, disk_cached))
        return;
      if (nuvashalauncher_users_network_disabled ())
        return;
    }

  load = g_new0 (AvatarLoad, 1);
  load->image = g_object_ref (image);
  load->cache = g_hash_table_ref (self->avatar_cache);
  load->url = g_strdup (url);

  if (is_http)
    {
      g_autoptr (SoupSession) session = nuvashalauncher_minecraft_services_session ();
      load->message = soup_message_new ("GET", url);
      soup_session_send_and_read_async (session, load->message,
                                        G_PRIORITY_DEFAULT, self->avatars,
                                        on_skin_http_loaded, load);
    }
  else
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_file_load_bytes_async (file, self->avatars, on_skin_file_loaded, load);
    }
}

/* The icon every account has, and what an offline account has as its
   avatar: there is nothing behind it to have a picture of. */
void
nuvashalauncher_users_set_avatar_icon (GtkImage *image)
{
  gtk_image_set_from_icon_name (image, "avatar-default-symbolic");
}

#define LOCAL_AVATAR_LRU_MAX 256

typedef struct {
  char *key;
  GdkTexture *texture;
} LocalAvatarEntry;

typedef struct {
  GHashTable *map; /* key -> GList* (node in order) */
  GQueue order;    /* head = MRU, tail = LRU */
} LocalAvatarLru;

static void
local_avatar_entry_free (gpointer data)
{
  LocalAvatarEntry *entry = data;

  if (entry == NULL)
    return;
  g_free (entry->key);
  g_clear_object (&entry->texture);
  g_free (entry);
}

static void
local_avatar_lru_free (gpointer data)
{
  LocalAvatarLru *lru = data;

  if (lru == NULL)
    return;
  g_clear_pointer (&lru->map, g_hash_table_unref);
  g_queue_clear_full (&lru->order, local_avatar_entry_free);
  g_free (lru);
}

static LocalAvatarLru *cached_avatar_lru = NULL;
static GApplication *cached_avatar_lru_app = NULL;

static void
on_avatar_app_weak_notify (gpointer  data G_GNUC_UNUSED,
                           GObject  *where_the_object_was)
{
  if ((GObject *) cached_avatar_lru_app == where_the_object_was)
    {
      cached_avatar_lru_app = NULL;
      g_clear_pointer (&cached_avatar_lru, local_avatar_lru_free);
    }
}

__attribute__ ((destructor)) static void
clear_cached_avatar_lru (void)
{
  if (cached_avatar_lru_app != NULL)
    {
      g_object_weak_unref (G_OBJECT (cached_avatar_lru_app),
                           on_avatar_app_weak_notify, NULL);
      cached_avatar_lru_app = NULL;
    }
  g_clear_pointer (&cached_avatar_lru, local_avatar_lru_free);
}

static LocalAvatarLru *
local_avatar_cache (void)
{
  GApplication *app = g_application_get_default ();

  if (app == NULL)
    return NULL;

  if (cached_avatar_lru_app != app)
    {
      if (cached_avatar_lru_app != NULL)
        g_object_weak_unref (G_OBJECT (cached_avatar_lru_app),
                             on_avatar_app_weak_notify, NULL);
      g_clear_pointer (&cached_avatar_lru, local_avatar_lru_free);
      cached_avatar_lru_app = app;
      g_object_weak_ref (G_OBJECT (app), on_avatar_app_weak_notify, NULL);
    }

  if (cached_avatar_lru == NULL)
    {
      cached_avatar_lru = g_new0 (LocalAvatarLru, 1);
      cached_avatar_lru->map = g_hash_table_new (g_str_hash, g_str_equal);
    }

  return cached_avatar_lru;
}

static GdkTexture *
local_avatar_cache_lookup (LocalAvatarLru *lru, const char *key)
{
  if (lru == NULL || key == NULL)
    return NULL;

  GList *node = g_hash_table_lookup (lru->map, key);
  if (node == NULL)
    return NULL;

  if (node != lru->order.head)
    {
      g_queue_unlink (&lru->order, node);
      g_queue_push_head_link (&lru->order, node);
    }

  return ((LocalAvatarEntry *) node->data)->texture;
}

static void
local_avatar_cache_insert (LocalAvatarLru *lru,
                           const char     *key,
                           GdkTexture     *texture)
{
  if (lru == NULL || key == NULL || texture == NULL)
    return;

  GList *existing = g_hash_table_lookup (lru->map, key);
  if (existing != NULL)
    {
      LocalAvatarEntry *entry = existing->data;
      g_set_object (&entry->texture, texture);
      if (existing != lru->order.head)
        {
          g_queue_unlink (&lru->order, existing);
          g_queue_push_head_link (&lru->order, existing);
        }
      return;
    }

  LocalAvatarEntry *entry = g_new0 (LocalAvatarEntry, 1);
  entry->key = g_strdup (key);
  entry->texture = g_object_ref (texture);
  g_queue_push_head (&lru->order, entry);
  g_hash_table_insert (lru->map, entry->key, lru->order.head);

  while (lru->order.length > LOCAL_AVATAR_LRU_MAX)
    {
      GList *tail = g_queue_pop_tail_link (&lru->order);
      LocalAvatarEntry *evicted = tail->data;
      g_hash_table_remove (lru->map, evicted->key);
      local_avatar_entry_free (evicted);
      g_list_free_1 (tail);
    }
}

gboolean
nuvashalauncher_users_set_local_avatar (GtkImage *image, const char *path)
{
  if (path == NULL || *path == '\0')
    return FALSE;

  LocalAvatarLru *cache = local_avatar_cache ();
  GdkTexture *cached = local_avatar_cache_lookup (cache, path);

  if (cached != NULL)
    {
      gtk_image_set_from_paintable (image, GDK_PAINTABLE (cached));
      return TRUE;
    }

  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) skin = gdk_texture_new_from_file (file, &error);
  g_autoptr (GdkTexture) face = NULL;

  if (skin == NULL || (face = face_texture (skin)) == NULL)
    return FALSE;
  local_avatar_cache_insert (cache, path, face);
  gtk_image_set_from_paintable (image, GDK_PAINTABLE (face));
  return TRUE;
}

void
nuvashalauncher_users_show_account_head (NuvashaLauncherUsersPopover  *owner,
                                         GtkImage                     *image,
                                         const NuvashaLauncherAccount *account)
{
  const char *url = account != NULL ? account->avatar_url : NULL;

  nuvashalauncher_users_set_avatar_icon (image);
  if (url == NULL || *url == '\0')
    return;

  if (g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_autofree char *path = g_file_get_path (file);

      nuvashalauncher_users_set_local_avatar (image, path);
      return;
    }

  /* The skin of a profile is kept on disk the first time it is fetched, so
   * every later head is read from there at once instead of waiting on the
   * network. */
  {
    g_autofree char *cached = cached_skin_path (url);

    if (cached != NULL && nuvashalauncher_users_set_local_avatar (image, cached))
      return;
  }
  if (owner != NULL)
    nuvashalauncher_users_set_avatar (owner, image, url);
}
