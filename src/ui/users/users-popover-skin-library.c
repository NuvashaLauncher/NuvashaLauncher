/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Local/default skin library management. */
#include "users-popover-private.h"
#include "fs.h"
#include "i18n.h"
#include <string.h>

char *
skin_directory_path (void)
{
  return g_build_filename (g_get_user_data_dir (), "nuvashalauncher", "skins", NULL);
}

char *
skin_cache_directory_path (void)
{
  return g_build_filename (g_get_user_cache_dir (), "nuvashalauncher", "skins", NULL);
}

char *
skin_name_for_url (const char *url)
{
  if (url != NULL && (g_str_has_prefix (url, "http://") ||
                      g_str_has_prefix (url, "https://")))
    return g_compute_checksum_for_string (G_CHECKSUM_SHA256, url, -1);
  if (url != NULL && g_str_has_prefix (url, "file://"))
    {
      g_autoptr (GFile) file = g_file_new_for_uri (url);
      g_autofree char *basename = g_file_get_basename (file);
      if (basename != NULL)
        {
          gsize length = strlen (basename);
          if (length > 4 && g_ascii_strcasecmp (basename + length - 4, ".png") == 0)
            basename[length - 4] = '\0';
          return g_strdup (basename);
        }
    }
  return g_strdup (_("Skin"));
}

char *
skin_display_name (const char *filename)
{
  char *name = g_strdup (filename);
  gsize length;

  if (name == NULL)
    return NULL;
  length = strlen (name);
  if (length > 4 && g_ascii_strcasecmp (name + length - 4, ".png") == 0)
    name[length - 4] = '\0';
  return name;
}

char *
unique_skin_filename (const char *directory, const char *filename)
{
  g_autofree char *path = g_build_filename (directory, filename, NULL);
  const char *extension = NULL;
  g_autofree char *stem = NULL;

  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    return g_strdup (filename);

  {
    gsize length = strlen (filename);
    if (length > 4 &&
        g_ascii_strcasecmp (filename + length - 4, ".png") == 0)
      extension = filename + length - 4;
  }
  if (extension == NULL)
    extension = filename + strlen (filename);
  stem = g_strndup (filename, extension - filename);

  for (guint suffix = 1; ; suffix++)
    {
      g_autofree char *candidate =
        g_strdup_printf ("%s %u%s", stem, suffix, extension);
      g_autofree char *candidate_path =
        g_build_filename (directory, candidate, NULL);
      if (!g_file_test (candidate_path, G_FILE_TEST_EXISTS))
        return g_steal_pointer (&candidate);
    }
}

char *
cached_skin_path (const char *url)
{
  if (url == NULL || (!g_str_has_prefix (url, "http://") &&
                      !g_str_has_prefix (url, "https://")))
    return NULL;
  {
    g_autofree char *identity = skin_name_for_url (url);
    g_autofree char *name = g_strconcat (identity, ".png", NULL);
    g_autofree char *dir = skin_cache_directory_path ();
    return g_build_filename (dir, name, NULL);
  }
}

char *
cached_cape_path (const char *url)
{
  g_autofree char *identity = NULL;
  g_autofree char *name = NULL;
  g_autofree char *dir = NULL;

  if (url == NULL || (!g_str_has_prefix (url, "http://") &&
                      !g_str_has_prefix (url, "https://")))
    return NULL;
  identity = skin_name_for_url (url);
  name = g_strconcat (identity, ".png", NULL);
  dir = skin_cache_directory_path ();
  return g_build_filename (dir, "capes", name, NULL);
}

typedef struct {
  char *path;
  GBytes *bytes;
} CacheSkinWriteData;

static void
cache_skin_write_data_free (gpointer ptr)
{
  CacheSkinWriteData *data = ptr;

  if (data == NULL)
    return;
  g_free (data->path);
  g_clear_pointer (&data->bytes, g_bytes_unref);
  g_free (data);
}

static void
cache_skin_write_worker (GTask        *task,
                         gpointer      source_object G_GNUC_UNUSED,
                         gpointer      task_data,
                         GCancellable *cancellable G_GNUC_UNUSED)
{
  CacheSkinWriteData *data = task_data;
  g_autofree char *dir = g_path_get_dirname (data->path);
  gsize len = 0;
  gconstpointer raw = g_bytes_get_data (data->bytes, &len);

  if (nuvashalauncher_fs_make_directory (dir, 0755, NULL))
    nuvashalauncher_fs_replace_contents (data->path, raw, (gssize) len, 0600, NULL);

  g_task_return_boolean (task, TRUE);
}

void
cache_skin_bytes_async (const char *path, GBytes *bytes)
{
  if (path == NULL || *path == '\0' || bytes == NULL)
    return;

  CacheSkinWriteData *data = g_new0 (CacheSkinWriteData, 1);
  data->path = g_strdup (path);
  data->bytes = g_bytes_ref (bytes);

  g_autoptr (GTask) task = g_task_new (NULL, NULL, NULL, NULL);
  g_task_set_task_data (task, data, cache_skin_write_data_free);
  g_task_run_in_thread (task, cache_skin_write_worker);
}

/* The Mojang default characters are never fetched or bundled. A profile
 * lists them under these aliases when no custom skin is worn; they are
 * skipped so that nothing of theirs is shown or downloaded. */
gboolean
is_default_skin_alias (const char *alias)
{
  static const char *defaults[] = {
    "STEVE", "ALEX", "SUNNY", "KAI", "MAKENA", "ZURI", "EFE", "ARI", "NOOR"
  };

  if (alias == NULL)
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (defaults); i++)
    if (g_ascii_strcasecmp (alias, defaults[i]) == 0)
      return TRUE;
  return FALSE;
}

typedef struct
{
  char *display_name;
  char *uri;
} LocalSkinEntry;

static void
local_skin_entry_free (gpointer ptr)
{
  LocalSkinEntry *entry = ptr;

  if (entry == NULL)
    return;
  g_free (entry->display_name);
  g_free (entry->uri);
  g_free (entry);
}

typedef struct
{
  GWeakRef                         owner_ref;
  GHashTable                      *skin_urls;
  GHashTable                      *deleted_skin_ids;
  NuvashaLauncherSkinEntryCallback on_entry;
  gpointer                         user_data;
  GDestroyNotify                   user_data_destroy;
} LocalSkinsScanData;

static void
local_skins_scan_data_free (gpointer ptr)
{
  LocalSkinsScanData *scan = ptr;

  if (scan == NULL)
    return;
  g_weak_ref_clear (&scan->owner_ref);
  g_clear_pointer (&scan->skin_urls, g_hash_table_unref);
  g_clear_pointer (&scan->deleted_skin_ids, g_hash_table_unref);
  if (scan->user_data_destroy != NULL)
    scan->user_data_destroy (scan->user_data);
  g_free (scan);
}

static void
append_local_skins_thread (GTask        *task,
                           gpointer      source_object G_GNUC_UNUSED,
                           gpointer      task_data G_GNUC_UNUSED,
                           GCancellable *cancellable)
{
  g_autofree char *directory = skin_directory_path ();
  g_autoptr (GDir) dir = NULL;
  g_autoptr (GPtrArray) entries =
    g_ptr_array_new_with_free_func (local_skin_entry_free);
  const char *name;

  if (!nuvashalauncher_fs_make_directory (directory, 0755, NULL) ||
      (dir = g_dir_open (directory, 0, NULL)) == NULL)
    {
      g_task_return_pointer (task, g_steal_pointer (&entries),
                             (GDestroyNotify) g_ptr_array_unref);
      return;
    }

  while (!g_cancellable_is_cancelled (cancellable) &&
         (name = g_dir_read_name (dir)) != NULL)
    {
      g_autofree char *path = NULL;
      g_autofree char *uri = NULL;
      LocalSkinEntry *entry;

      if (strlen (name) <= 4 ||
          g_ascii_strcasecmp (name + strlen (name) - 4, ".png") != 0)
        continue;
      path = g_build_filename (directory, name, NULL);
      uri = g_filename_to_uri (path, NULL, NULL);
      if (uri == NULL)
        continue;

      entry = g_new0 (LocalSkinEntry, 1);
      entry->display_name = skin_display_name (name);
      entry->uri = g_steal_pointer (&uri);
      g_ptr_array_add (entries, entry);
    }

  g_task_return_pointer (task, g_steal_pointer (&entries),
                         (GDestroyNotify) g_ptr_array_unref);
}

static void
append_local_skins_done (GObject      *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  LocalSkinsScanData *scan = user_data;
  GCancellable *cancellable = g_task_get_cancellable (G_TASK (result));
  g_autoptr (GObject) owner = g_weak_ref_get (&scan->owner_ref);
  g_autoptr (GPtrArray) entries = NULL;

  entries = g_task_propagate_pointer (G_TASK (result), NULL);
  if ((cancellable != NULL && g_cancellable_is_cancelled (cancellable)) ||
      owner == NULL || entries == NULL)
    {
      local_skins_scan_data_free (scan);
      return;
    }

  for (guint i = 0; i < entries->len; i++)
    {
      LocalSkinEntry *entry = g_ptr_array_index (entries, i);
      g_autofree char *identity = skin_name_for_url (entry->uri);

      if (g_hash_table_contains (scan->skin_urls, identity) ||
          g_hash_table_contains (scan->deleted_skin_ids, identity))
        continue;

      if (scan->on_entry != NULL)
        scan->on_entry (entry->display_name, entry->uri, scan->user_data);
    }

  local_skins_scan_data_free (scan);
}

void
append_local_skins (GObject                         *owner,
                    GCancellable                    *cancellable,
                    GHashTable                      *skin_urls,
                    GHashTable                      *deleted_skin_ids,
                    NuvashaLauncherSkinEntryCallback on_entry,
                    gpointer                         user_data,
                    GDestroyNotify                   user_data_destroy)
{
  LocalSkinsScanData *scan = g_new0 (LocalSkinsScanData, 1);
  g_autoptr (GTask) task = NULL;

  g_weak_ref_init (&scan->owner_ref, owner);
  scan->skin_urls = g_hash_table_ref (skin_urls);
  scan->deleted_skin_ids = g_hash_table_ref (deleted_skin_ids);
  scan->on_entry = on_entry;
  scan->user_data = user_data;
  scan->user_data_destroy = user_data_destroy;

  task = g_task_new (NULL, cancellable, append_local_skins_done, scan);
  g_task_run_in_thread (task, append_local_skins_thread);
}
