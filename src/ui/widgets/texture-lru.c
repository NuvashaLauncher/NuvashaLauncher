/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "texture-lru.h"

GdkTexture *
nuvashalauncher_texture_from_pixbuf (GdkPixbuf *pixbuf)
{
  int width;
  int height;
  int rowstride;
  gboolean has_alpha;
  g_autoptr (GBytes) bytes = NULL;

  g_return_val_if_fail (GDK_IS_PIXBUF (pixbuf), NULL);

  width = gdk_pixbuf_get_width (pixbuf);
  height = gdk_pixbuf_get_height (pixbuf);
  rowstride = gdk_pixbuf_get_rowstride (pixbuf);
  has_alpha = gdk_pixbuf_get_has_alpha (pixbuf);

  if (width <= 0 || height <= 0 || rowstride <= 0 ||
      gdk_pixbuf_get_colorspace (pixbuf) != GDK_COLORSPACE_RGB ||
      gdk_pixbuf_get_bits_per_sample (pixbuf) != 8)
    return NULL;

  bytes = gdk_pixbuf_read_pixel_bytes (pixbuf);
  if (bytes == NULL)
    return NULL;

  return gdk_memory_texture_new (
    width, height,
    has_alpha ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8,
    bytes, (gsize) rowstride);
}

typedef struct
{
  char       *key;
  GdkTexture *texture;
} TextureLruEntry;

struct _NuvashaLauncherTextureLru
{
  GHashTable *map; /* key -> GList* (node in order queue) */
  GQueue      order; /* head = MRU, tail = LRU */
  guint       max_entries;
};

static void
texture_lru_entry_free (gpointer data)
{
  TextureLruEntry *entry = data;

  if (entry == NULL)
    return;
  g_free (entry->key);
  g_clear_object (&entry->texture);
  g_free (entry);
}

static void
texture_lru_free (gpointer data)
{
  NuvashaLauncherTextureLru *lru = data;

  if (lru == NULL)
    return;
  g_clear_pointer (&lru->map, g_hash_table_unref);
  g_queue_clear_full (&lru->order, texture_lru_entry_free);
  g_free (lru);
}

static void
on_app_weak_notify (gpointer data, GObject *where_the_object_was)
{
  NuvashaLauncherAppTextureCache *cache = data;

  if ((GObject *) cache->app == where_the_object_was)
    {
      cache->app = NULL;
      g_clear_pointer (&cache->lru, texture_lru_free);
    }
}

static NuvashaLauncherTextureLru *
ensure_lru (NuvashaLauncherAppTextureCache *cache)
{
  GApplication *app = g_application_get_default ();

  if (cache == NULL || app == NULL)
    return NULL;

  if (cache->app != app)
    {
      if (cache->app != NULL)
        g_object_weak_unref (G_OBJECT (cache->app), on_app_weak_notify, cache);
      g_clear_pointer (&cache->lru, texture_lru_free);
      cache->app = app;
      g_object_weak_ref (G_OBJECT (app), on_app_weak_notify, cache);
    }

  if (cache->lru == NULL)
    {
      cache->lru = g_new0 (NuvashaLauncherTextureLru, 1);
      cache->lru->map = g_hash_table_new (g_str_hash, g_str_equal);
      cache->lru->max_entries = cache->max_entries > 0 ? cache->max_entries : 256;
    }

  return cache->lru;
}

GdkTexture *
nuvashalauncher_app_texture_cache_lookup (NuvashaLauncherAppTextureCache *cache,
                                          const char                     *key)
{
  NuvashaLauncherTextureLru *lru = ensure_lru (cache);
  GList *node = NULL;
  TextureLruEntry *entry = NULL;

  if (lru == NULL || key == NULL)
    return NULL;

  node = g_hash_table_lookup (lru->map, key);
  if (node == NULL)
    return NULL;

  if (node != lru->order.head)
    {
      g_queue_unlink (&lru->order, node);
      g_queue_push_head_link (&lru->order, node);
    }

  entry = node->data;
  return entry->texture;
}

void
nuvashalauncher_app_texture_cache_insert (NuvashaLauncherAppTextureCache *cache,
                                          const char                     *key,
                                          GdkTexture                     *texture)
{
  NuvashaLauncherTextureLru *lru = ensure_lru (cache);
  GList *existing = NULL;

  if (lru == NULL || key == NULL || texture == NULL)
    return;

  existing = g_hash_table_lookup (lru->map, key);
  if (existing != NULL)
    {
      TextureLruEntry *entry = existing->data;

      g_set_object (&entry->texture, texture);
      if (existing != lru->order.head)
        {
          g_queue_unlink (&lru->order, existing);
          g_queue_push_head_link (&lru->order, existing);
        }
      return;
    }

  TextureLruEntry *entry = g_new0 (TextureLruEntry, 1);
  entry->key = g_strdup (key);
  entry->texture = g_object_ref (texture);

  g_queue_push_head (&lru->order, entry);
  g_hash_table_insert (lru->map, entry->key, lru->order.head);

  while (lru->order.length > lru->max_entries)
    {
      GList *tail = g_queue_pop_tail_link (&lru->order);
      TextureLruEntry *evicted = tail->data;

      g_hash_table_remove (lru->map, evicted->key);
      texture_lru_entry_free (evicted);
      g_list_free_1 (tail);
    }
}

void
nuvashalauncher_app_texture_cache_clear (NuvashaLauncherAppTextureCache *cache)
{
  if (cache == NULL)
    return;

  g_clear_pointer (&cache->lru, texture_lru_free);
}

void
nuvashalauncher_app_texture_cache_dispose (NuvashaLauncherAppTextureCache *cache)
{
  if (cache == NULL)
    return;

  if (cache->app != NULL)
    {
      g_object_weak_unref (G_OBJECT (cache->app), on_app_weak_notify, cache);
      cache->app = NULL;
    }
  g_clear_pointer (&cache->lru, texture_lru_free);
}
