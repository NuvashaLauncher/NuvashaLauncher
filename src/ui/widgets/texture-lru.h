/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Bounded in-memory LRU cache of GdkTexture objects keyed by string and
 * scoped to the default GApplication lifetime. */

#ifndef NUVASHALAUNCHER_TEXTURE_LRU_H
#define NUVASHALAUNCHER_TEXTURE_LRU_H

#include <gdk/gdk.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>

G_BEGIN_DECLS

/* Creates a GdkMemoryTexture from an 8-bit RGB/RGBA @pixbuf without using the
 * deprecated gdk_texture_new_for_pixbuf(). Returns NULL on unsupported format. */
GdkTexture *nuvashalauncher_texture_from_pixbuf (GdkPixbuf *pixbuf);

typedef struct _NuvashaLauncherTextureLru NuvashaLauncherTextureLru;

typedef struct
{
  NuvashaLauncherTextureLru *lru;
  GApplication              *app;
  guint                      max_entries;
} NuvashaLauncherAppTextureCache;

/* Returns a borrowed GdkTexture for @key (promoting it to MRU), or NULL. */
GdkTexture *nuvashalauncher_app_texture_cache_lookup (
  NuvashaLauncherAppTextureCache *cache,
  const char                     *key);

/* Stores a reference to @texture under @key, evicting the oldest entry if
 * the cache exceeds @cache->max_entries. */
void nuvashalauncher_app_texture_cache_insert (
  NuvashaLauncherAppTextureCache *cache,
  const char                     *key,
  GdkTexture                     *texture);

/* Drops all cached textures while keeping the GApplication watch intact. */
void nuvashalauncher_app_texture_cache_clear (
  NuvashaLauncherAppTextureCache *cache);

/* Drops all cached textures and disconnects the GApplication weak ref.
 * Safe to call from a __attribute__((destructor)) cleanup function. */
void nuvashalauncher_app_texture_cache_dispose (
  NuvashaLauncherAppTextureCache *cache);

G_END_DECLS

#endif /* NUVASHALAUNCHER_TEXTURE_LRU_H */
