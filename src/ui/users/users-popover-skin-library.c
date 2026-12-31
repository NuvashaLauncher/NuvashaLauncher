/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Local/default skin library management. */
#include "users-popover-skin-private.h"
#include "util/task.h"
#include "download/cache.h"
#include "util/fs.h"
#include "util/i18n.h"
#include <string.h>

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
        return skin_display_name (basename);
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
cached_cape_path (const char *url)
{
  g_autofree char *identity = NULL;
  g_autofree char *name = NULL;

  if (url == NULL || (!g_str_has_prefix (url, "http://") &&
                      !g_str_has_prefix (url, "https://")))
    return NULL;
  identity = skin_name_for_url (url);
  name = g_strconcat (identity, ".png", NULL);
  g_autofree char *dir = nuvashalauncher_cache_get_capes_directory ();
  return g_build_filename (dir, name, NULL);
}

typedef struct {
  char *path;
  GBytes *bytes;
} CacheCapeWriteData;

static void
cache_cape_write_data_free (gpointer ptr)
{
  CacheCapeWriteData *data = ptr;

  if (data == NULL)
    return;
  g_free (data->path);
  g_clear_pointer (&data->bytes, g_bytes_unref);
  g_free (data);
}

static void
cache_cape_write_worker (GTask        *task,
                         gpointer      source_object G_GNUC_UNUSED,
                         gpointer      task_data,
                         GCancellable *cancellable G_GNUC_UNUSED)
{
  CacheCapeWriteData *data = task_data;
  g_autofree char *dir = g_path_get_dirname (data->path);
  gsize len = 0;
  gconstpointer raw = g_bytes_get_data (data->bytes, &len);

  if (nuvashalauncher_fs_make_directory (dir, 0755, NULL))
    nuvashalauncher_fs_replace_contents (data->path, raw, (gssize) len, 0600, NULL);

  g_task_return_boolean (task, TRUE);
}

void
cache_cape_bytes_async (const char *path, GBytes *bytes)
{
  if (path == NULL || *path == '\0' || bytes == NULL)
    return;

  CacheCapeWriteData *data = g_new0 (CacheCapeWriteData, 1);
  data->path = g_strdup (path);
  data->bytes = g_bytes_ref (bytes);

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, NULL, NULL),
    cache_cape_write_worker, data, cache_cape_write_data_free);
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

static void
append_local_skins_thread (GTask        *task,
                           gpointer      source_object G_GNUC_UNUSED,
                           gpointer      task_data G_GNUC_UNUSED,
                           GCancellable *cancellable)
{
  g_autofree char *directory = nuvashalauncher_data_get_skins_directory ();
  g_autoptr (GDir) dir = g_dir_open (directory, 0, NULL);
  g_autoptr (GPtrArray) entries = g_ptr_array_new_with_free_func (g_free);
  const char *name;

  while (dir != NULL && !g_cancellable_is_cancelled (cancellable) &&
         (name = g_dir_read_name (dir)) != NULL)
    {
      g_autofree char *path = NULL;
      g_autofree char *uri = NULL;

      if (strlen (name) <= 4 ||
          g_ascii_strcasecmp (name + strlen (name) - 4, ".png") != 0)
        continue;
      path = g_build_filename (directory, name, NULL);
      if (!g_file_test (path, G_FILE_TEST_IS_REGULAR))
        continue;
      uri = g_filename_to_uri (path, NULL, NULL);
      if (uri != NULL)
        g_ptr_array_add (entries, g_steal_pointer (&uri));
    }

  g_task_return_pointer (task, g_steal_pointer (&entries),
                         (GDestroyNotify) g_ptr_array_unref);
}

static void
append_local_skins_done (GObject      *source G_GNUC_UNUSED,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr (NuvashaLauncherSkinMenu) menu = user_data;
  g_autoptr (GPtrArray) entries = g_task_propagate_pointer (G_TASK (result), NULL);

  if (menu->closed || entries == NULL)
    return;

  for (guint i = 0; i < entries->len; i++)
    {
      const char *uri = g_ptr_array_index (entries, i);
      g_autofree char *name = skin_name_for_url (uri);
      if (!g_hash_table_contains (menu->skin_urls, name) &&
          !g_hash_table_contains (menu->deleted_skin_ids, name))
        skin_menu_add_item (menu, name, uri, -1);
    }
}

void
append_local_skins (NuvashaLauncherSkinMenu *menu)
{
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, menu->cancellable, append_local_skins_done,
                                   g_object_ref (menu)),
    append_local_skins_thread, NULL, NULL);
}
