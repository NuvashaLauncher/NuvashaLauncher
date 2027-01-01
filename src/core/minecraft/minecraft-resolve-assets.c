/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "minecraft-resolve-private.h"
#include "util/task.h"
#include "util/fs.h"
#include "util/json.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/xattr.h>
#include "util/i18n.h"

#define ASSET_BUCKET_LENGTH 2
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
    *bucket = g_steal_pointer (&name);

  return g_build_filename (directory, hash, NULL);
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

    return nuvashalauncher_fs_copy_file (source_file, target_file, G_FILE_COPY_OVERWRITE, cancellable, error);
  }
}

/* An error carries the exact paths and observed file identities through the
 * async launch chain. A later confirmation never authorizes a changed file. */
typedef struct {
  char *source;
  char *target;
  char *hash;
  GStatBuf before;
} RepairFile;

static void
repair_file_free (gpointer data)
{
  RepairFile *file = data;
  g_free (file->source);
  g_free (file->target);
  g_free (file->hash);
  g_free (file);
}

typedef struct {
  GPtrArray *files;
  char *library;
} RepairErrorPrivate;

static void
nuvashalauncher_repair_error_private_init (RepairErrorPrivate *priv)
{
  if (!priv)
    g_error ("Invalid repair error payload");
  priv->files = g_ptr_array_new_with_free_func (repair_file_free);
}

static void
nuvashalauncher_repair_error_private_copy (const RepairErrorPrivate *from, RepairErrorPrivate *to)
{
  if (!from)
    g_error ("Invalid repair error payload");
  if (!to)
    g_error ("Invalid repair error payload");
  g_ptr_array_unref (to->files);
  to->files = g_ptr_array_ref (from->files);
  to->library = g_strdup (from->library);
}

static void
nuvashalauncher_repair_error_private_clear (RepairErrorPrivate *priv)
{
  if (!priv)
    g_error ("Invalid repair error payload");
  g_ptr_array_unref (priv->files);
  g_free (priv->library);
}

G_DEFINE_EXTENDED_ERROR (RepairError, nuvashalauncher_repair_error)

static RepairErrorPrivate *
repair_details (const GError *problem)
{
  RepairErrorPrivate *priv = nuvashalauncher_repair_error_get_private (problem);
  if (!priv)
    g_error ("Invalid repair error payload");
  return priv;
}

static void
add_repair (GError *problem, const RepairFile *file)
{
  RepairFile *item = g_new0 (RepairFile, 1);
  item->source = g_strdup (file->source);
  item->target = g_strdup (file->target);
  item->hash = g_strdup (file->hash);
  item->before = file->before;
  g_ptr_array_add (repair_details (problem)->files, item);
}

GError *
missing_library_error (const char *path, const char *hash)
{
  GError *error = g_error_new (NUVASHALAUNCHER_REPAIR_ERROR, NUVASHALAUNCHER_REPAIR_LIBRARY,
                               _("Put the required library at “%s” and retry."), path);
  RepairFile file = { .target = (char *) path, .hash = (char *) hash };
  g_lstat (path, &file.before);
  add_repair (error, &file);
  return error;
}

#define ASSET_MARKER "user.nuvasha.asset-sha1"

static gboolean
unchanged_copy (const char *path)
{
  char old[ASSET_SHA1_LENGTH + 1] = { 0 };
  return lgetxattr (path, ASSET_MARKER, old, sizeof old) == ASSET_SHA1_LENGTH &&
         nuvashalauncher_fs_file_matches_sha1 (path, old);
}

static gboolean
commit_repair (const RepairFile *file, const char *tmp, GError **error)
{
  if (!file->before.st_ino)
    return nuvashalauncher_fs_rename_new (tmp, file->target, error);

  GStatBuf now;
  if (!S_ISREG (file->before.st_mode) || g_lstat (file->target, &now) ||
      now.st_ino != file->before.st_ino || now.st_dev != file->before.st_dev ||
      now.st_ctim.tv_sec != file->before.st_ctim.tv_sec ||
      now.st_ctim.tv_nsec != file->before.st_ctim.tv_nsec)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Check “%s” and retry."), file->target);
      return FALSE;
    }
  if (g_rename (tmp, file->target) == 0)
    return TRUE;
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s: %s", file->target, g_strerror (errno));
  return FALSE;
}

static gboolean
repair_file (const RepairFile *file, const char *library, GCancellable *cancel, GError **error)
{
  const char *source = library ? library : file->source;
  if (!source || !nuvashalauncher_resolve_ensure_parent_directory (file->target, error))
    return FALSE;
  g_autofree char *tmp = g_strconcat (file->target, ".repair-XXXXXX", NULL);
  g_autofd int fd = g_mkstemp (tmp);
  if (fd < 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "%s: %s", tmp, g_strerror (errno));
      return FALSE;
    }
  gboolean ok = copy_file_with_ficlone (source, tmp, cancel, error);
  if (ok && file->hash && *file->hash && !nuvashalauncher_fs_file_matches_sha1 (tmp, file->hash))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Could not verify “%s”."), source);
      ok = FALSE;
    }
  if (ok && library)
    {
      g_autofd int input = open (tmp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
      char header[4];
      if (input < 0 || read (input, header, 4) != 4 || memcmp (header, "PK\003\004", 4))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("“%s” is not a Java archive."), source);
          ok = FALSE;
        }
    }
  if (ok && !library)
    lsetxattr (tmp, ASSET_MARKER, file->hash, strlen (file->hash), 0);
  if (ok)
    ok = !g_cancellable_set_error_if_cancelled (cancel, error) && commit_repair (file, tmp, error);
  if (!ok)
    g_unlink (tmp);
  return ok;
}

static void
repair_worker (GTask *task, gpointer object G_GNUC_UNUSED, gpointer data, GCancellable *cancel)
{
  RepairErrorPrivate *priv = repair_details (data);
  g_autoptr (GError) error = NULL;
  for (guint i = 0; i < priv->files->len; i++)
    if (!repair_file (g_ptr_array_index (priv->files, i), priv->library, cancel, &error))
      {
        g_task_return_error (task, g_steal_pointer (&error));
        return;
      }
  g_task_return_boolean (task, TRUE);
}

void
nuvashalauncher_repair_async (const GError *problem, const char *library,
                              GAsyncReadyCallback callback, gpointer data)
{
  g_return_if_fail (problem && problem->domain == NUVASHALAUNCHER_REPAIR_ERROR);
  g_return_if_fail ((problem->code == NUVASHALAUNCHER_REPAIR_LIBRARY) == (library != NULL));
  GError *copy = g_error_copy (problem);
  repair_details (copy)->library = g_strdup (library);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, NULL, callback, data),
    repair_worker, copy, (GDestroyNotify) g_error_free);
}

gboolean
nuvashalauncher_repair_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
virtual_copies_thread (GTask        *task,
                       gpointer      source_object G_GNUC_UNUSED,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
  ResolveRequest *request = task_data;
  GHashTableIter iter;
  gpointer path, hash;
  guint copied = 0;
  g_autoptr (GError) conflicts = NULL;

  g_hash_table_iter_init (&iter, request->asset_paths);
  while (g_hash_table_iter_next (&iter, &path, &hash))
    {
      if (g_task_return_error_if_cancelled (task))
        return;

      g_autofree char *source = asset_object_path (request->objects_dir, hash, NULL);
      if (!source)
        continue;

      g_autofree char *target = g_build_filename (request->virtual_dir, request->asset_index_name,
                                                 (const char *) path, NULL);
      RepairFile file = { .source = source, .target = target, .hash = hash };
      if (g_lstat (target, &file.before) == 0)
        {
          if (S_ISREG (file.before.st_mode) && nuvashalauncher_fs_file_matches_sha1 (target, hash))
            continue;
          if (!S_ISREG (file.before.st_mode) || !unchanged_copy (target))
            {
              if (!conflicts)
                conflicts = g_error_new_literal (NUVASHALAUNCHER_REPAIR_ERROR, NUVASHALAUNCHER_REPAIR_ASSETS,
                                                  _("Replacing these game files will discard local changes:"));
              add_repair (conflicts, &file);
              continue;
            }
        }

      g_autoptr (GError) error = NULL;
      if (!repair_file (&file, NULL, cancellable, &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }
      copied++;
    }

  if (conflicts)
    {
      RepairErrorPrivate *priv = repair_details (conflicts);
      g_autoptr (GString) message = g_string_new (conflicts->message);
      for (guint i = 0; i < priv->files->len; i++)
        {
          RepairFile *file = g_ptr_array_index (priv->files, i);
          g_string_append_printf (message, "\n%s", file->target);
        }
      g_free (conflicts->message);
      conflicts->message = g_string_free (g_steal_pointer (&message), FALSE);
      g_task_return_error (task, g_steal_pointer (&conflicts));
      return;
    }
  g_task_return_int (task, copied);
}

static void
virtual_copies_ready (GObject      *source G_GNUC_UNUSED,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  ResolveRequest *request = user_data;
  g_autoptr (GError) error = NULL;
  gssize copied = g_task_propagate_int (G_TASK (result), &error);

  if (copied > 0)
    {
      request->total += copied;
      request->done += copied;
      report (request);
    }
  operation_finished (request, resolve_finish, g_steal_pointer (&error));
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

static AssetStampEntry
asset_stamp_from_stat (const GStatBuf *st)
{
  return (AssetStampEntry) {
    .ino = st->st_ino, .size = st->st_size,
    .mtime_sec = st->st_mtim.tv_sec, .mtime_nsec = st->st_mtim.tv_nsec
  };
}

static void
after_asset_stamp (ResolveRequest *request)
{
  if (request->error || !(request->asset_virtual || request->asset_map_to_resources))
    {
      resolve_finish (request);
      return;
    }

  /* Pending work keeps the request and its immutable asset tables alive. */
  operation_started (request);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, request->cancellable, virtual_copies_ready, request),
    virtual_copies_thread, request, NULL);
}

static void
write_asset_stamp_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable)
{
  ResolveRequest *request = task_data;
  g_autofree char *index_path = g_build_filename (request->indexes_dir, request->asset_index_id, NULL);
  g_autofree char *stamp_path = asset_stamp_path (request->indexes_dir, request->asset_index_id);
  const char *index_sha1 = request->description->asset_index->sha1;
  GStatBuf idx_st;

  if (g_cancellable_is_cancelled (cancellable) ||
      g_lstat (index_path, &idx_st) != 0 || !S_ISREG (idx_st.st_mode))
    {
      g_task_return_boolean (task, TRUE);
      return;
    }

  g_autoptr (GString) out = g_string_sized_new (request->asset_hashes->len * 72 + 128);
  g_string_append_printf (out, ASSET_STAMP_PREFIX "%" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
                          " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %ld %s\n",
                          (guint64) idx_st.st_dev,
                          (guint64) idx_st.st_ino,
                          (gint64) idx_st.st_size,
                          (gint64) idx_st.st_mtim.tv_sec,
                          idx_st.st_mtim.tv_nsec,
                          (index_sha1 != NULL && *index_sha1 != '\0')
                            ? index_sha1 : "-");

  for (guint i = 0; i < request->asset_hashes->len; i++)
    {
      const char *hash = g_ptr_array_index (request->asset_hashes, i);
      const AssetStampEntry *cached =
        g_hash_table_lookup (request->asset_verified_stats, hash);

      AssetStampEntry current;
      if (cached == NULL)
        {
          g_autofree char *obj = asset_object_path (request->objects_dir, hash, NULL);
          GStatBuf st;
          if (obj == NULL || g_lstat (obj, &st) != 0 || !S_ISREG (st.st_mode))
            continue;
          current = asset_stamp_from_stat (&st);
          cached = &current;
        }
      g_string_append_printf (out, "%s %" G_GUINT64_FORMAT " %" G_GINT64_FORMAT
                              " %" G_GINT64_FORMAT " %ld\n", hash, cached->ino,
                              cached->size, cached->mtime_sec, cached->mtime_nsec);
    }

  nuvashalauncher_fs_replace_contents (stamp_path, out->str, (gssize) out->len,
                                       0644, NULL);
  g_task_return_boolean (task, TRUE);
}

static void
write_asset_stamp_ready (GObject *source G_GNUC_UNUSED,
                         GAsyncResult *result G_GNUC_UNUSED,
                         gpointer user_data)
{
  operation_finished (user_data, after_asset_stamp, NULL);
}

static void
assets_downloaded (ResolveRequest *request)
{
  if (request->error || !request->asset_stamp_dirty || request->asset_hashes->len == 0)
    {
      after_asset_stamp (request);
      return;
    }

  operation_started (request);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, request->cancellable, write_asset_stamp_ready, request),
    write_asset_stamp_thread, request, NULL);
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
  if (item == NULL)
    return;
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
  GStatBuf st;
  item->verified = nuvashalauncher_fs_verify_sha1 (item->destination, item->hash,
                                                  item->expected_size, checksum, &st);
  if (item->verified)
    item->stat = asset_stamp_from_stat (&st);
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

  char *newline = strchr (contents, '\n');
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
  char *state = NULL;
  for (char *line = strtok_r (newline + 1, "\n", &state);
       line; line = strtok_r (NULL, "\n", &state))
    {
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

  return map;
}

static void
record_verified_asset (AssetIndexLoad *load, const char *hash, const AssetStampEntry *stat)
{
  g_hash_table_replace (load->verified_stats, g_strdup (hash), g_memdup2 (stat, sizeof *stat));
  load->verified_count++;
}

static gboolean
reuse_verified_asset (AssetIndexLoad *load, GHashTable *entries, const char *hash,
                      const char *path, gint64 expected_size)
{
  if (entries == NULL || expected_size < 0)
    return FALSE;
  const AssetStampEntry *stamp = g_hash_table_lookup (entries, hash);
  GStatBuf st;
  if (stamp == NULL || stamp->size != expected_size ||
      g_lstat (path, &st) != 0 || !S_ISREG (st.st_mode) ||
      st.st_size != expected_size || st.st_ino != stamp->ino ||
      st.st_mtim.tv_sec != stamp->mtime_sec || st.st_mtim.tv_nsec != stamp->mtime_nsec)
    return FALSE;
  record_verified_asset (load, hash, stamp);
  return TRUE;
}

static gboolean
verify_assets (AssetIndexLoad *load, GPtrArray *verify_items, GError **error)
{
  if (verify_items->len == 0)
    return TRUE;

  guint threads = MIN (g_get_num_processors (), 8);
  GThreadPool *pool = g_thread_pool_new (asset_verify_worker, NULL,
                                         (gint) MAX (threads, 1),
                                         FALSE, NULL);
  for (guint i = 0; i < verify_items->len; i++)
    g_thread_pool_push (pool, g_ptr_array_index (verify_items, i), NULL);
  g_thread_pool_free (pool, FALSE, TRUE);

  /* Missing items retain ownership of their bucket names. */
  g_autoptr (GHashTable) ensured = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < verify_items->len; i++)
    {
      AssetVerifyItem *item = g_ptr_array_index (verify_items, i);
      if (item->verified)
        {
          record_verified_asset (load, item->hash, &item->stat);
          continue;
        }

      if (g_hash_table_add (ensured, item->bucket) &&
          !nuvashalauncher_resolve_ensure_parent_directory (item->destination, error))
        return FALSE;
      g_ptr_array_add (load->missing_assets, g_steal_pointer (&g_ptr_array_index (verify_items, i)));
    }
  return TRUE;
}

static gboolean
record_asset_path (GTask *task, AssetIndexLoad *load, JsonObject *object,
                   const char *name, const char *hash)
{
  const char *asset_path = NULL;
  if (json_object_has_member (object, "path"))
    asset_path = nuvashalauncher_json_object_get_string (object, "path");
  else if (load->asset_virtual || load->asset_map_to_resources)
    asset_path = name;

  if (!asset_path)
    return TRUE;
  if (!nuvashalauncher_resolve_entry_name_is_safe (asset_path))
    {
      g_task_return_new_error (
        task, NUVASHALAUNCHER_RESOLVE_ERROR,
        NUVASHALAUNCHER_RESOLVE_ERROR_UNSAFE_PATH,
        "the asset \"%s\" of \"%s\" would be copied to "
        "\"%s\", outside the assets directory",
        hash, load->path, asset_path);
      return FALSE;
    }

  g_hash_table_insert (load->asset_paths, g_strdup (asset_path), g_strdup (hash));
  return TRUE;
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
      g_task_return_new_error (task,
                               NUVASHALAUNCHER_RESOLVE_ERROR,
                               NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                               "the asset index \"%s\" cannot be read: %s",
                               load->path,
                               error != NULL ? error->message
                                             : "it is not a JSON object");
      return;
    }

  {
    JsonObject *root = json_node_get_object (json_parser_get_root (parser));
    JsonObject *objects = nuvashalauncher_json_object_get_object (root, "objects");
    if (objects == NULL)
      {
        g_task_return_new_error (task,
                                 NUVASHALAUNCHER_RESOLVE_ERROR,
                                 NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                                 "the asset index \"%s\" has no objects",
                                 load->path);
        return;
      }

    load->asset_virtual = nuvashalauncher_json_object_get_boolean (root, "virtual", FALSE);
    load->asset_map_to_resources =
      nuvashalauncher_json_object_get_boolean (root, "map_to_resources", FALSE);

    {
      JsonObjectIter iter;
      const char *name = NULL;
      JsonNode *node = NULL;
      /* Hash strings belong to the JSON parser for the entire scan. */
      g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
      g_autoptr (GPtrArray) verify_items =
        g_ptr_array_new_with_free_func (asset_verify_item_free);

      load->asset_paths =
        g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
      load->asset_hashes = g_ptr_array_new_with_free_func (g_free);
      load->missing_assets = g_ptr_array_new_with_free_func (asset_verify_item_free);
      load->verified_stats =
        g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);

      g_autoptr (GHashTable) stamp_entries = load_verified_stamp (
        load->stamp_path, load->path, load->index_sha1);
      if (stamp_entries == NULL)
        load->stamp_dirty = TRUE;

      json_object_iter_init (&iter, objects);
      while (json_object_iter_next (&iter, &name, &node))
        {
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

          JsonObject *object = json_node_get_object (node);
          const char *hash = nuvashalauncher_json_object_get_string (object, "hash");
          if (hash == NULL)
            {
              g_task_return_new_error (
                task, NUVASHALAUNCHER_RESOLVE_ERROR,
                NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                "the asset \"%s\" has an invalid hash", name);
              return;
            }
          JsonNode *size = json_object_get_member (object, "size");
          if (size && (!nuvashalauncher_json_object_try_get_int (object, "size", &expected_size) ||
                       expected_size < 0 || json_node_get_double (size) != (double) expected_size))
            {
              g_task_return_new_error (task, NUVASHALAUNCHER_RESOLVE_ERROR,
                                       NUVASHALAUNCHER_RESOLVE_ERROR_ASSETS,
                                       "Invalid size for asset “%s”", name);
              return;
            }
          if (!record_asset_path (task, load, object, name, hash))
            return;

          if (!g_hash_table_add (seen, (gpointer) hash))
            continue;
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

          if (reuse_verified_asset (load, stamp_entries, hash, destination, expected_size))
            continue;

          load->stamp_dirty = TRUE;
          AssetVerifyItem *item = g_new0 (AssetVerifyItem, 1);
          item->hash = g_strdup (hash);
          item->destination = g_steal_pointer (&destination);
          item->bucket = g_steal_pointer (&bucket);
          item->expected_size = expected_size;
          g_ptr_array_add (verify_items, item);
        }

      if (!verify_assets (load, verify_items, &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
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
      operation_finished (request, assets_downloaded, g_steal_pointer (&error));
      return;
    }

  request->asset_virtual = load->asset_virtual;
  request->asset_map_to_resources = load->asset_map_to_resources;
  request->asset_stamp_dirty = load->stamp_dirty;
  request->asset_paths = g_steal_pointer (&load->asset_paths);
  request->asset_verified_stats = g_steal_pointer (&load->verified_stats);
  request->asset_hashes = g_steal_pointer (&load->asset_hashes);
  request->total = request->done + request->asset_hashes->len;
  request->done += load->verified_count;

  for (guint i = 0; i < load->missing_assets->len; i++)
    {
      AssetVerifyItem *item = g_ptr_array_index (load->missing_assets, i);
      g_autofree char *url = g_strdup_printf ("%s/%s/%s", request->asset_base_url,
                                             item->bucket, item->hash);
      download_file (request, assets_downloaded, url, item->destination, item->hash);
    }

  report (request);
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
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (NULL, request->cancellable, asset_index_parsed_ready, load),
    asset_index_parse_thread, load, (GDestroyNotify) asset_index_load_free);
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
