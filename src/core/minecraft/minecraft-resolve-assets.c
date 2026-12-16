/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "minecraft-resolve-private.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/fs.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ASSET_BUCKET_LENGTH 2
#define ASSET_RESOURCE_PREFIX "minecraft/"
#define ASSET_SHA1_LENGTH 40
#define ASSET_STAMP_PREFIX "NLAS1 "

/* Asset-index planning, object downloads, and virtual asset copies. */

static char *
asset_object_path (const char *objects_dir, const char *hash, char **bucket)
{
  g_autofree char *name = NULL;
  g_autofree char *directory = NULL;

  if (objects_dir == NULL || hash == NULL || strlen (hash) != ASSET_SHA1_LENGTH)
    return NULL;

  for (const char *p = hash; *p != '\0'; p++)
    if (!g_ascii_isxdigit (*p))
      return NULL;

  name = g_strndup (hash, ASSET_BUCKET_LENGTH);
  directory = g_build_filename (objects_dir, name, NULL);

  if (bucket != NULL)
    *bucket = g_strdup (name);

  return g_build_filename (directory, hash, NULL);
}

typedef struct {
  char *source;
  char *target;
} VirtualCopyItem;

static void
virtual_copy_item_free (VirtualCopyItem *item)
{
  if (item == NULL)
    return;

  g_free (item->source);
  g_free (item->target);
  g_free (item);
}

typedef struct {
  ResolveRequest *request;
  GPtrArray *items;
  guint copied;
} VirtualCopiesOp;

static void
virtual_copies_op_free (VirtualCopiesOp *op)
{
  if (op == NULL)
    return;

  g_clear_pointer (&op->items, g_ptr_array_unref);
  g_free (op);
}

static gboolean
copy_file_with_ficlone (const char   *source,
                        const char   *target,
                        GCancellable *cancellable,
                        GError      **error)
{
  if (nuvashalauncher_fs_try_clone_path (source, target, TRUE))
    return TRUE;

  {
    g_autoptr (GFile) source_file = g_file_new_for_path (source);
    g_autoptr (GFile) target_file = g_file_new_for_path (target);

    return g_file_copy (source_file, target_file, G_FILE_COPY_OVERWRITE,
                        cancellable, NULL, NULL, error);
  }
}

static void
virtual_copies_thread (GTask        *task,
                       gpointer      source_object G_GNUC_UNUSED,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
  VirtualCopiesOp *op = task_data;
  g_autoptr (GError) error = NULL;

  for (guint i = 0; i < op->items->len; i++)
    {
      const VirtualCopyItem *item = g_ptr_array_index (op->items, i);
      GStatBuf st;

      if (g_task_return_error_if_cancelled (task))
        return;

      if (g_lstat (item->target, &st) == 0)
        continue;

      if (!nuvashalauncher_resolve_ensure_parent_directory (item->target, &error) ||
          !copy_file_with_ficlone (item->source, item->target, cancellable, &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      op->copied++;
    }

  g_task_return_boolean (task, TRUE);
}

static void
virtual_copies_ready (GObject      *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  VirtualCopiesOp *op = user_data;
  ResolveRequest *request = op->request;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      operation_finished (request, resolve_finish, g_steal_pointer (&error));
      return;
    }

  if (op->copied > 0)
    {
      request->total += op->copied;
      request->done += op->copied;
      report (request);
    }

  operation_finished (request, resolve_finish, NULL);
}

/* Copies the objects the index expects to find under the virtual
   directory of the assets. A copy that is already there is left alone,
   because a second resolve must not rewrite what the first one wrote. */
void
resolve_copies (ResolveRequest *request)
{
  VirtualCopiesOp *op = NULL;
  GHashTableIter iter;
  gpointer key, value;

  if (request->error != NULL)
    {
      resolve_finish (request);
      return;
    }

  op = g_new0 (VirtualCopiesOp, 1);
  op->request = request;
  op->items = g_ptr_array_new_with_free_func ((GDestroyNotify) virtual_copy_item_free);

  g_hash_table_iter_init (&iter, request->asset_paths);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      const char *path = key;
      const char *hash = value;
      g_autofree char *source = NULL;
      VirtualCopyItem *item = NULL;

      if (path == NULL || hash == NULL)
        continue;

      source = asset_object_path (request->objects_dir, hash, NULL);
      if (source == NULL)
        continue;

      item = g_new0 (VirtualCopyItem, 1);
      item->source = g_steal_pointer (&source);
      item->target = g_build_filename (request->virtual_dir,
                                       request->asset_index_name, path, NULL);
      g_ptr_array_add (op->items, item);
    }

  if (op->items->len == 0)
    {
      virtual_copies_op_free (op);
      report (request);
      resolve_finish (request);
      return;
    }

  operation_started (request);
  {
    GTask *worker = g_task_new (NULL, request->cancellable, virtual_copies_ready, op);
    g_task_set_task_data (worker, op, (GDestroyNotify) virtual_copies_op_free);
    g_task_run_in_thread (worker, virtual_copies_thread);
    g_object_unref (worker);
  }
}

static char *
asset_stamp_path (const char *indexes_dir, const char *asset_index_id)
{
  if (indexes_dir == NULL || asset_index_id == NULL)
    return NULL;

  g_autofree char *name = g_strdup_printf (".%s.verified", asset_index_id);
  return g_build_filename (indexes_dir, name, NULL);
}

typedef struct {
  guint64 ino;
  gint64 size;
  gint64 mtime_sec;
  long mtime_nsec;
} AssetStampEntry;

typedef struct {
  ResolveRequest *request;
  char *index_path;
  char *stamp_path;
  char *objects_dir;
  char *index_sha1;
  GPtrArray *hashes;
  GHashTable *verified_stats;
} WriteAssetStampOp;

static void
write_asset_stamp_op_free (gpointer ptr)
{
  WriteAssetStampOp *op = ptr;

  if (op == NULL)
    return;
  g_free (op->index_path);
  g_free (op->stamp_path);
  g_free (op->objects_dir);
  g_free (op->index_sha1);
  g_clear_pointer (&op->hashes, g_ptr_array_unref);
  g_clear_pointer (&op->verified_stats, g_hash_table_unref);
  g_free (op);
}

static void
after_asset_stamp (ResolveRequest *request)
{
  if (request->error != NULL)
    {
      resolve_finish (request);
      return;
    }

  /* Virtual and map_to_resources indexes are read as files, so the game is
     pointed at the copies; every other index is read from the objects themselves. */
  if (request->asset_virtual || request->asset_map_to_resources)
    resolve_copies (request);
  else
    resolve_finish (request);
}

static void
write_asset_stamp_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable)
{
  WriteAssetStampOp *op = task_data;
  GStatBuf idx_st;

  if (g_cancellable_is_cancelled (cancellable) ||
      op->stamp_path == NULL || op->index_path == NULL ||
      g_lstat (op->index_path, &idx_st) != 0 || !S_ISREG (idx_st.st_mode))
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  g_autoptr (GString) out = g_string_sized_new (op->hashes->len * 72 + 128);
  g_string_append_printf (out, ASSET_STAMP_PREFIX "%" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
                          " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %ld %s\n",
                          (guint64) idx_st.st_dev,
                          (guint64) idx_st.st_ino,
                          (gint64) idx_st.st_size,
                          (gint64) idx_st.st_mtim.tv_sec,
                          idx_st.st_mtim.tv_nsec,
                          (op->index_sha1 != NULL && *op->index_sha1 != '\0')
                            ? op->index_sha1 : "-");

  for (guint i = 0; i < op->hashes->len; i++)
    {
      const char *hash = g_ptr_array_index (op->hashes, i);
      const AssetStampEntry *cached =
        op->verified_stats != NULL ? g_hash_table_lookup (op->verified_stats, hash) : NULL;

      if (cached != NULL)
        {
          g_string_append_printf (out, "%s %" G_GUINT64_FORMAT " %" G_GINT64_FORMAT
                                  " %" G_GINT64_FORMAT " %ld\n",
                                  hash,
                                  cached->ino,
                                  cached->size,
                                  cached->mtime_sec,
                                  cached->mtime_nsec);
          continue;
        }

      g_autofree char *obj = asset_object_path (op->objects_dir, hash, NULL);
      GStatBuf st;

      if (obj == NULL || g_lstat (obj, &st) != 0 || !S_ISREG (st.st_mode))
        continue;

      g_string_append_printf (out, "%s %" G_GUINT64_FORMAT " %" G_GINT64_FORMAT
                              " %" G_GINT64_FORMAT " %ld\n",
                              hash,
                              (guint64) st.st_ino,
                              (gint64) st.st_size,
                              (gint64) st.st_mtim.tv_sec,
                              st.st_mtim.tv_nsec);
    }

  nuvashalauncher_fs_replace_contents (op->stamp_path, out->str, (gssize) out->len,
                                       0644, NULL);
  g_task_return_boolean (task, TRUE);
}

static void
write_asset_stamp_ready (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result G_GNUC_UNUSED,
                         gpointer user_data)
{
  WriteAssetStampOp *op = user_data;
  operation_finished (op->request, after_asset_stamp, NULL);
}

/* Every object of the index is on the disk now. */
static void
assets_downloaded (ResolveRequest *request)
{
  if (request->error != NULL)
    {
      resolve_finish (request);
      return;
    }

  if (request->asset_stamp_dirty && !request->asset_stamp_written &&
      request->indexes_dir != NULL && request->asset_index_id != NULL &&
      request->objects_dir != NULL && request->asset_hashes != NULL &&
      request->asset_hashes->len > 0)
    {
      WriteAssetStampOp *op = g_new0 (WriteAssetStampOp, 1);
      op->request = request;
      op->index_path = g_build_filename (request->indexes_dir, request->asset_index_id, NULL);
      op->stamp_path = asset_stamp_path (request->indexes_dir, request->asset_index_id);
      op->objects_dir = g_strdup (request->objects_dir);
      op->index_sha1 = (request->description != NULL && request->description->asset_index != NULL)
                         ? g_strdup (request->description->asset_index->sha1)
                         : NULL;
      op->hashes = g_ptr_array_new_full (request->asset_hashes->len, g_free);
      for (guint i = 0; i < request->asset_hashes->len; i++)
        g_ptr_array_add (op->hashes, g_strdup (g_ptr_array_index (request->asset_hashes, i)));
      if (request->asset_verified_stats != NULL)
        op->verified_stats = g_hash_table_ref (request->asset_verified_stats);

      request->asset_stamp_written = TRUE;
      operation_started (request);
      GTask *worker = g_task_new (NULL, request->cancellable, write_asset_stamp_ready, op);
      g_task_set_task_data (worker, op, write_asset_stamp_op_free);
      g_task_run_in_thread (worker, write_asset_stamp_thread);
      g_object_unref (worker);
      return;
    }

  after_asset_stamp (request);
}

static void
objects_downloaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                    gpointer user_data)
{
  PendingOperation *pending = user_data;
  ResolveRequest *request = pending->request;
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_download_file_finish (result, &error))
    operation_finished (request, assets_downloaded, g_steal_pointer (&error));
  else
    {
      request->done++;
      report (request);
      operation_finished (request, assets_downloaded, NULL);
    }

  g_free (pending);
}

typedef struct {
  char *hash;
  char *bucket;
  char *destination;
} MissingAsset;

static void
missing_asset_free (gpointer data)
{
  MissingAsset *m = data;
  if (m == NULL)
    return;
  g_free (m->hash);
  g_free (m->bucket);
  g_free (m->destination);
  g_free (m);
}

typedef struct
{
  ResolveRequest *request;
  char *path;
  char *objects_dir;
  char *stamp_path;
  char *index_sha1;
  gboolean asset_virtual;
  gboolean asset_map_to_resources;
  GHashTable *asset_paths;
  GPtrArray *asset_hashes;
  GPtrArray *missing_assets;
  GHashTable *verified_stats;
  guint verified_count;
  gboolean stamp_dirty;
} AssetIndexLoad;

static void
asset_index_load_free (AssetIndexLoad *load)
{
  if (load == NULL)
    return;

  g_free (load->path);
  g_free (load->objects_dir);
  g_free (load->stamp_path);
  g_free (load->index_sha1);
  g_clear_pointer (&load->asset_paths, g_hash_table_unref);
  g_clear_pointer (&load->asset_hashes, g_ptr_array_unref);
  g_clear_pointer (&load->missing_assets, g_ptr_array_unref);
  g_clear_pointer (&load->verified_stats, g_hash_table_unref);
  g_free (load);
}

static gboolean
file_matches_sha1 (const char *path, const char *expected_hash,
                   gint64 expected_size, GChecksum *checksum,
                   AssetStampEntry *out_stat)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  struct stat st;
  guint8 buf[65536];

  if (fd < 0)
    return FALSE;

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      close (fd);
      return FALSE;
    }

  /* Quick reject: if size is known and file size does not match, avoid reading */
  if (expected_size >= 0 && (gint64) st.st_size != expected_size)
    {
      close (fd);
      return FALSE;
    }

  g_checksum_reset (checksum);
  for (;;)
    {
      ssize_t n = read (fd, buf, sizeof buf);
      if (n > 0)
        g_checksum_update (checksum, buf, (gssize) n);
      else if (n == 0)
        break;
      else if (errno != EINTR)
        {
          close (fd);
          return FALSE;
        }
    }

  close (fd);
  if (g_ascii_strcasecmp (g_checksum_get_string (checksum), expected_hash) != 0)
    return FALSE;

  if (out_stat != NULL)
    {
      out_stat->ino = (guint64) st.st_ino;
      out_stat->size = (gint64) st.st_size;
      out_stat->mtime_sec = (gint64) st.st_mtim.tv_sec;
      out_stat->mtime_nsec = st.st_mtim.tv_nsec;
    }
  return TRUE;
}

typedef struct {
  char *hash;
  char *destination;
  char *bucket;
  gint64 expected_size;
  AssetStampEntry stat;
  gboolean verified;
} AssetVerifyItem;

static void
asset_verify_item_free (gpointer data)
{
  AssetVerifyItem *item = data;
  g_free (item->hash);
  g_free (item->destination);
  g_free (item->bucket);
  g_free (item);
}

static GPrivate asset_verify_checksum_key =
  G_PRIVATE_INIT ((GDestroyNotify) g_checksum_free);

static void
asset_verify_worker (gpointer data, gpointer user_data G_GNUC_UNUSED)
{
  AssetVerifyItem *item = data;
  GChecksum *checksum = g_private_get (&asset_verify_checksum_key);

  if (checksum == NULL)
    {
      checksum = g_checksum_new (G_CHECKSUM_SHA1);
      g_private_replace (&asset_verify_checksum_key, checksum);
    }
  item->verified = file_matches_sha1 (item->destination, item->hash,
                                      item->expected_size, checksum,
                                      &item->stat);
}

static GHashTable *
load_verified_stamp (const char *stamp_path,
                   const char *index_path,
                   const char *expected_index_sha1)
{
  GStatBuf idx_st;
  g_autofree char *contents = NULL;
  gsize length = 0;

  if (stamp_path == NULL || index_path == NULL ||
      g_lstat (index_path, &idx_st) != 0 || !S_ISREG (idx_st.st_mode))
    return NULL;

  if (!nuvashalauncher_fs_get_contents_within (stamp_path, NUVASHALAUNCHER_FS_MAX_ASSET_INDEX_SIZE,
                                               &contents, &length, NULL))
    return NULL;

  const char *newline = strchr (contents, '\n');
  if (newline == NULL)
    return NULL;

  g_autofree char *header = g_strndup (contents, (gsize) (newline - contents));
  guint64 dev = 0, ino = 0;
  gint64 size = 0, sec = 0;
  long nsec = 0;
  char sha1_buf[128] = { 0 };
  if (sscanf (header, ASSET_STAMP_PREFIX "%" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
              " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %ld %127s",
              &dev, &ino, &size, &sec, &nsec, sha1_buf) != 6)
    return NULL;

  if (dev != (guint64) idx_st.st_dev || ino != (guint64) idx_st.st_ino ||
      size != (gint64) idx_st.st_size ||
      sec != (gint64) idx_st.st_mtim.tv_sec ||
      nsec != idx_st.st_mtim.tv_nsec)
    return NULL;

  if (expected_index_sha1 != NULL && *expected_index_sha1 != '\0' &&
      g_ascii_strcasecmp (sha1_buf, expected_index_sha1) != 0)
    return NULL;

  GHashTable *map = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  const char *cursor = newline + 1;
  while (*cursor != '\0')
    {
      const char *end = strchr (cursor, '\n');
      gsize line_len = end != NULL ? (gsize) (end - cursor) : strlen (cursor);
      if (line_len > 0)
        {
          g_autofree char *line = g_strndup (cursor, line_len);
          char obj_hash[64] = { 0 };
          guint64 obj_ino = 0;
          gint64 obj_size = 0, obj_sec = 0;
          long obj_nsec = 0;
          if (sscanf (line, "%63s %" G_GUINT64_FORMAT " %" G_GINT64_FORMAT
                      " %" G_GINT64_FORMAT " %ld",
                      obj_hash, &obj_ino, &obj_size, &obj_sec, &obj_nsec) == 5 &&
              strlen (obj_hash) == ASSET_SHA1_LENGTH)
            {
              AssetStampEntry *entry = g_new0 (AssetStampEntry, 1);
              entry->ino = obj_ino;
              entry->size = obj_size;
              entry->mtime_sec = obj_sec;
              entry->mtime_nsec = obj_nsec;
              g_hash_table_replace (map, g_strdup (obj_hash), entry);
            }
        }
      if (end == NULL)
        break;
      cursor = end + 1;
    }

  return map;
}

static void
asset_index_parse_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable G_GNUC_UNUSED)
{
  AssetIndexLoad *load = task_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autofree char *text = NULL;
  gsize length = 0;

  if (!nuvashalauncher_fs_get_contents_within (load->path, NUVASHALAUNCHER_FS_MAX_ASSET_INDEX_SIZE,
                                               &text, &length, &error) ||
      !json_parser_load_from_data (parser, text, (gssize) length, &error) ||
      !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    {
      g_autoptr (GError) local = g_steal_pointer (&error);

      g_task_return_new_error (task,
                               NUVASHALAUNCHER_RESOLVE_ERROR,
                               NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                               "the asset index \"%s\" cannot be read: %s",
                               load->path,
                               local != NULL ? local->message
                                             : "it is not a JSON object");
      return;
    }

  {
    JsonObject *root = json_node_get_object (json_parser_get_root (parser));
    JsonNode *objects_node = json_object_has_member (root, "objects")
                               ? json_object_get_member (root, "objects")
                               : NULL;

    if (objects_node == NULL || !JSON_NODE_HOLDS_OBJECT (objects_node))
      {
        g_task_return_new_error (task,
                                 NUVASHALAUNCHER_RESOLVE_ERROR,
                                 NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                                 "the asset index \"%s\" has no objects",
                                 load->path);
        return;
      }

    {
      JsonNode *virtual_node = json_object_get_member (root, "virtual");
      load->asset_virtual = virtual_node != NULL &&
                            JSON_NODE_HOLDS_VALUE (virtual_node) &&
                            json_node_get_value_type (virtual_node) == G_TYPE_BOOLEAN &&
                            json_node_get_boolean (virtual_node);
      JsonNode *map_node = json_object_get_member (root, "map_to_resources");
      load->asset_map_to_resources = map_node != NULL &&
                                     JSON_NODE_HOLDS_VALUE (map_node) &&
                                     json_node_get_value_type (map_node) == G_TYPE_BOOLEAN &&
                                     json_node_get_boolean (map_node);
    }

    if (load->objects_dir != NULL)
      {
        JsonObject *objects = json_node_get_object (objects_node);
        JsonObjectIter iter;
        const char *name = NULL;
        JsonNode *node = NULL;
        g_autoptr (GHashTable) seen =
          g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
        g_autoptr (GHashTable) ensured_buckets =
          g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
        g_autoptr (GPtrArray) verify_items =
          g_ptr_array_new_with_free_func (asset_verify_item_free);

        load->asset_paths =
          g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
        load->asset_hashes = g_ptr_array_new_with_free_func (g_free);
        load->missing_assets = g_ptr_array_new_with_free_func (missing_asset_free);
        load->verified_stats =
          g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);

        g_autoptr (GHashTable) stamp_entries = load_verified_stamp (
          load->stamp_path, load->path, load->index_sha1);
        if (stamp_entries == NULL)
          load->stamp_dirty = TRUE;

        json_object_iter_init (&iter, objects);
        while (json_object_iter_next (&iter, &name, &node))
          {
            const char *hash = name;
            const char *asset_path = NULL;
            g_autofree char *bucket = NULL;
            g_autofree char *destination = NULL;
            gint64 expected_size = -1;

            if (g_task_return_error_if_cancelled (task))
              return;

            if (!JSON_NODE_HOLDS_OBJECT (node))
              {
                g_task_return_new_error (
                  task, NUVASHALAUNCHER_RESOLVE_ERROR,
                  NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                  "the asset \"%s\" of \"%s\" is not an object",
                  name, load->path);
                return;
              }

            {
              JsonObject *object = json_node_get_object (node);
              if (json_object_has_member (object, "hash"))
                {
                  JsonNode *hash_node = json_object_get_member (object, "hash");
                  if (!JSON_NODE_HOLDS_VALUE (hash_node) ||
                      json_node_get_value_type (hash_node) != G_TYPE_STRING)
                    {
                      g_task_return_new_error (
                        task, NUVASHALAUNCHER_RESOLVE_ERROR,
                        NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                        "the asset \"%s\" has an invalid hash", name);
                      return;
                    }
                  hash = json_node_get_string (hash_node);
                }
              if (json_object_has_member (object, "size"))
                {
                  JsonNode *size_node = json_object_get_member (object, "size");
                  if (JSON_NODE_HOLDS_VALUE (size_node) &&
                      json_node_get_value_type (size_node) == G_TYPE_INT64)
                    expected_size = json_object_get_int_member (object, "size");
                }
              if (json_object_has_member (object, "path"))
                {
                  JsonNode *path_node = json_object_get_member (object, "path");
                  if (JSON_NODE_HOLDS_VALUE (path_node) &&
                      json_node_get_value_type (path_node) == G_TYPE_STRING)
                    asset_path = json_node_get_string (path_node);
                }
              else if (load->asset_virtual || load->asset_map_to_resources)
                {
                  asset_path = name;
                }
            }

            if (asset_path != NULL &&
                !nuvashalauncher_resolve_entry_name_is_safe (asset_path))
              {
                g_task_return_new_error (
                  task, NUVASHALAUNCHER_RESOLVE_ERROR,
                  NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH,
                  "the asset \"%s\" of \"%s\" would be copied to "
                  "\"%s\", outside the assets directory",
                  hash, load->path, asset_path);
                return;
              }

            if (asset_path != NULL)
              g_hash_table_insert (load->asset_paths, g_strdup (asset_path),
                                   g_strdup (hash));

            if (hash == NULL || g_hash_table_contains (seen, hash))
              continue;
            g_hash_table_add (seen, g_strdup (hash));
            g_ptr_array_add (load->asset_hashes, g_strdup (hash));

            destination = asset_object_path (load->objects_dir, hash, &bucket);
            if (destination == NULL)
              {
                g_task_return_new_error (
                  task, NUVASHALAUNCHER_RESOLVE_ERROR,
                  NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                  "\"%s\" is not a usable asset name", hash);
                return;
              }

            if (stamp_entries != NULL && expected_size >= 0)
              {
                const AssetStampEntry *stamped = g_hash_table_lookup (stamp_entries, hash);
                GStatBuf st;
                if (stamped != NULL &&
                    g_lstat (destination, &st) == 0 &&
                    S_ISREG (st.st_mode) &&
                    (gint64) st.st_size == expected_size &&
                    (guint64) st.st_ino == stamped->ino &&
                    (gint64) st.st_size == stamped->size &&
                    (gint64) st.st_mtim.tv_sec == stamped->mtime_sec &&
                    st.st_mtim.tv_nsec == stamped->mtime_nsec)
                  {
                    AssetStampEntry *copy = g_new0 (AssetStampEntry, 1);
                    *copy = *stamped;
                    g_hash_table_replace (load->verified_stats, g_strdup (hash), copy);
                    load->verified_count++;
                    continue;
                  }
              }

            load->stamp_dirty = TRUE;
            AssetVerifyItem *item = g_new0 (AssetVerifyItem, 1);
            item->hash = g_strdup (hash);
            item->destination = g_steal_pointer (&destination);
            item->bucket = g_steal_pointer (&bucket);
            item->expected_size = expected_size;
            g_ptr_array_add (verify_items, item);
          }

        if (verify_items->len > 0)
          {
            guint threads = MIN (g_get_num_processors (), 8);
            GThreadPool *pool = g_thread_pool_new (asset_verify_worker, NULL,
                                                   (gint) MAX (threads, 1),
                                                   FALSE, NULL);
            for (guint i = 0; i < verify_items->len; i++)
              g_thread_pool_push (pool, g_ptr_array_index (verify_items, i), NULL);
            g_thread_pool_free (pool, FALSE, TRUE);

            for (guint i = 0; i < verify_items->len; i++)
              {
                AssetVerifyItem *item = g_ptr_array_index (verify_items, i);
                if (item->verified)
                  {
                    AssetStampEntry *copy = g_new0 (AssetStampEntry, 1);
                    *copy = item->stat;
                    g_hash_table_replace (load->verified_stats,
                                          g_strdup (item->hash), copy);
                    load->verified_count++;
                  }
                else
                  {
                    g_autoptr (GError) local = NULL;
                    if (item->bucket != NULL &&
                        !g_hash_table_contains (ensured_buckets, item->bucket))
                      {
                        if (!nuvashalauncher_resolve_ensure_parent_directory (
                              item->destination, &local))
                          {
                            g_task_return_error (task, g_steal_pointer (&local));
                            return;
                          }
                        g_hash_table_add (ensured_buckets, g_strdup (item->bucket));
                      }
                    MissingAsset *m = g_new0 (MissingAsset, 1);
                    m->hash = g_steal_pointer (&item->hash);
                    m->bucket = g_steal_pointer (&item->bucket);
                    m->destination = g_steal_pointer (&item->destination);
                    g_ptr_array_add (load->missing_assets, m);
                  }
              }
          }
      }
  }

  g_task_return_boolean (task, TRUE);
}

static void
asset_index_parsed_ready (GObject *source G_GNUC_UNUSED,
                          GAsyncResult *result,
                          gpointer user_data)
{
  AssetIndexLoad *load = user_data;
  ResolveRequest *request = load->request;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      asset_index_load_free (load);
      if (error != NULL &&
          (error->code == NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH ||
           error->code == NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS))
        {
          request_fail (request, g_steal_pointer (&error));
          g_cancellable_cancel (request->cancellable);
          operation_finished (request, assets_downloaded, NULL);
        }
      else
        {
          operation_finished (request, assets_downloaded, g_steal_pointer (&error));
        }
      return;
    }

  request->asset_virtual = load->asset_virtual;
  request->asset_map_to_resources = load->asset_map_to_resources;
  request->asset_stamp_dirty = load->stamp_dirty;

  if (load->asset_paths != NULL)
    {
      GHashTableIter piter;
      gpointer pkey, pval;
      g_hash_table_iter_init (&piter, load->asset_paths);
      while (g_hash_table_iter_next (&piter, &pkey, &pval))
        g_hash_table_insert (request->asset_paths, g_strdup (pkey), g_strdup (pval));
    }

  if (load->verified_stats != NULL)
    {
      g_clear_pointer (&request->asset_verified_stats, g_hash_table_unref);
      request->asset_verified_stats = g_steal_pointer (&load->verified_stats);
    }

  if (load->asset_hashes != NULL)
    {
      request->total = request->done + load->asset_hashes->len;
      for (guint i = 0; i < load->asset_hashes->len; i++)
        g_ptr_array_add (request->asset_hashes,
                         g_strdup (g_ptr_array_index (load->asset_hashes, i)));
    }
  else
    {
      request->total = request->done;
    }

  request->done += load->verified_count;

  if (load->missing_assets != NULL)
    {
      for (guint i = 0; i < load->missing_assets->len; i++)
        {
          MissingAsset *m = g_ptr_array_index (load->missing_assets, i);
          g_autofree char *url = g_strdup_printf ("%s/%s/%s",
                                                  request->asset_base_url,
                                                  m->bucket, m->hash);
          PendingOperation *pending = g_new0 (PendingOperation, 1);
          pending->request = request;
          pending->next = assets_downloaded;

          operation_started (request);
          nuvashalauncher_task_scope_release_when_done (
            nuvashalauncher_download_file_async (
              nuvashalauncher_downloads_get_service (),
              url, m->destination, m->hash, G_CHECKSUM_SHA1,
              NULL, objects_downloaded, pending),
            request->cancellable);
        }
    }

  report (request);
  asset_index_load_free (load);
  operation_finished (request, assets_downloaded, NULL);
}

/* The index is on the disk: parse it in a worker thread and queue every
   object it names. */
static void
resolve_objects (ResolveRequest *request)
{
  if (request->error != NULL)
    {
      resolve_finish (request);
      return;
    }

  AssetIndexLoad *load = g_new0 (AssetIndexLoad, 1);
  load->request = request;
  load->path = g_build_filename (request->indexes_dir, request->asset_index_id, NULL);
  load->objects_dir = g_strdup (request->objects_dir);
  load->stamp_path = asset_stamp_path (request->indexes_dir, request->asset_index_id);
  if (request->description != NULL && request->description->asset_index != NULL)
    load->index_sha1 = g_strdup (request->description->asset_index->sha1);

  operation_started (request);
  GTask *worker = g_task_new (NULL, request->cancellable, asset_index_parsed_ready, load);
  g_task_set_task_data (worker, load, NULL);
  g_task_run_in_thread (worker, asset_index_parse_thread);
  g_object_unref (worker);
}

void
resolve_assets (ResolveRequest *request)
{
  NuvashaLauncherVersionDescription *description = request->description;
  g_autofree char *path = NULL;
  g_autoptr (GError) error = NULL;

  if (description->asset_index == NULL ||
      description->asset_index->url == NULL)
    {
      /* A version this old needs no assets at all. */
      resolve_finish (request);
      return;
    }

  path = g_build_filename (request->indexes_dir, request->asset_index_id, NULL);

  if (!nuvashalauncher_resolve_ensure_parent_directory (path, &error))
    {
      request_fail (request, g_steal_pointer (&error));
      resolve_finish (request);
      return;
    }

  request->stage = "assets";
  request->done = 0;
  request->total = 1;

  download_file (request, resolve_objects, description->asset_index->url, path,
                 description->asset_index->sha1);
  report (request);
}

/* ---------------------------------------------------------- *
 * Entry point
 * ---------------------------------------------------------- */

/* Read logging and asset-index metadata from the resolved document. */
