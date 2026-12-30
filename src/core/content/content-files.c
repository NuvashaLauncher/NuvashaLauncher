/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* File discovery, hashing, and enabled/disabled filename handling for an
 * instance's content folder. This is independent of the page widgets. */

#include "content-files.h"
#include "app/errors.h"
#include "content-files-private.h"
#include "content-index.h"
#include "download/download.h"
#include "util/task.h"
#include "util/fs.h"

#include <archive.h>
#include <archive_entry.h>
#include <json-glib/json-glib.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * The files of the instance folder
 * ---------------------------------------------------------- */

void
nuvashalauncher_content_file_free (NuvashaLauncherContentFile *file)
{
  if (file == NULL)
    return;

  g_free (file->path);
  g_free (file->filename);
  g_free (file->sha1);
  g_free (file->sha512);
  g_free (file->download_url);
  g_free (file->provider);
  g_free (file->project_id);
  g_free (file->local_id);
  g_free (file->local_version);
  g_clear_pointer (&file->provided_ids, g_ptr_array_unref);
  g_free (file->project_name);
  g_free (file->search_key);
  g_free (file->description);
  g_free (file->authors);
  g_free (file->homepage);
  g_free (file->license);
  g_free (file->icon_url);
  g_free (file->local_icon_member);
  g_free (file->local_icon_path);
  g_free (file->version_id);
  g_free (file->version_name);
  g_free (file->version_number);
  g_clear_pointer (&file->required_dependencies, g_ptr_array_unref);
  g_clear_pointer (&file->optional_dependencies, g_ptr_array_unref);
  g_clear_pointer (&file->incompatible_dependencies, g_ptr_array_unref);
  g_free (file);
}

void
nuvashalauncher_content_file_refresh_search_key (NuvashaLauncherContentFile *file)
{
  const char *title = file->project_name != NULL && *file->project_name != '\0'
                        ? file->project_name : file->filename;
  g_autofree char *title_folded = g_utf8_casefold (title != NULL ? title : "",
                                                   -1);
  g_autofree char *file_folded =
    g_utf8_casefold (file->filename != NULL ? file->filename : "", -1);

  g_free (file->search_key);
  file->search_key = g_strconcat (title_folded != NULL ? title_folded : "",
                                  " ", file_folded != NULL ? file_folded : "",
                                  NULL);
}

char *
nuvashalauncher_content_folder_path (const char *instance_directory, NuvashaLauncherContentType type)
{
  g_return_val_if_fail (instance_directory != NULL, NULL);

  return g_build_filename (instance_directory,
                           nuvashalauncher_content_type_folder (type), NULL);
}

char *
nuvashalauncher_content_disabled_name (const char *filename, gboolean enabled)
{
  const char *suffix = NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX;
  gsize length = 0;

  g_return_val_if_fail (filename != NULL, NULL);

  length = strlen (filename);

  if (enabled)
    {
      if (length > strlen (suffix) && g_str_has_suffix (filename, suffix))
        return g_strndup (filename, length - strlen (suffix));

      return g_strdup (filename);
    }

  if (g_str_has_suffix (filename, suffix))
    return g_strdup (filename);

  return g_strconcat (filename, suffix, NULL);
}

char *
nuvashalauncher_content_set_disabled (const char *path, gboolean disabled, GError **error)
{
  g_autofree char *directory = NULL;
  g_autofree char *base = NULL;
  g_autofree char *name = NULL;
  g_autofree char *target = NULL;
  g_autoptr (GFile) from = NULL;
  g_autoptr (GFile) to = NULL;

  g_return_val_if_fail (path != NULL, NULL);

  directory = g_path_get_dirname (path);
  base = g_path_get_basename (path);
  name = nuvashalauncher_content_disabled_name (base, !disabled);
  target = g_build_filename (directory, name, NULL);

  if (g_strcmp0 (path, target) == 0)
    return g_steal_pointer (&target);

  from = g_file_new_for_path (path);
  to = g_file_new_for_path (target);

  /* A rename of a local file is one system call: it waits for nothing
   * and moves no byte of the file itself. */
  if (!nuvashalauncher_fs_move_file (from, to, G_FILE_COPY_NONE, NULL, error))
    return NULL;

  return g_steal_pointer (&target);
}

gboolean
nuvashalauncher_content_remove_file (const char *path, GError **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  return nuvashalauncher_fs_unlink (path, error);
}

gboolean
nuvashalauncher_content_ensure_folder (const char *path, GError **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  return nuvashalauncher_fs_make_directory (path, 0755, error);
}

static void
delete_directory_thread (GTask *task, gpointer source_object,
                         gpointer task_data G_GNUC_UNUSED,
                         GCancellable *cancellable G_GNUC_UNUSED)
{
  g_autofree char *path = g_file_get_path (G_FILE (source_object));

  if (path == NULL)
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                               "Directory has no local path");
      return;
    }

  nuvashalauncher_fs_remove_tree (path);
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
                               "Could not remove directory \"%s\"", path);
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static const char delete_dir_tag[] = "nuvashalauncher-content-delete-dir";

void
nuvashalauncher_content_delete_async (GFile *file, int io_priority,
                          GCancellable *cancellable,
                          GAsyncReadyCallback callback, gpointer user_data)
{
  if (file != NULL &&
      g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) ==
        G_FILE_TYPE_DIRECTORY)
    {
      g_autoptr (GTask) task = nuvashalauncher_task_new (file, cancellable, callback, user_data);
      nuvashalauncher_task_scope_attach_task (task);
      g_task_set_source_tag (task, (gpointer) delete_dir_tag);
      nuvashalauncher_task_run_in_thread (task, delete_directory_thread);
      return;
    }

  nuvashalauncher_fs_delete_async (file, io_priority, cancellable, callback, user_data);
}

gboolean
nuvashalauncher_content_delete_finish (GFile *file, GAsyncResult *result, GError **error)
{
  if (G_IS_TASK (result) &&
      g_task_get_source_tag (G_TASK (result)) == (gpointer) delete_dir_tag)
    return g_task_propagate_boolean (G_TASK (result), error);

  return nuvashalauncher_fs_delete_finish (file, result, error);
}

/* TRUE when @name is a file of this content, suffix or not: the loaders
 * and the game only pick up the ones that do not carry the suffix. */
static gboolean
name_is_content (const char *name, const char *extension)
{
  g_autofree char *plain = nuvashalauncher_content_disabled_name (name, TRUE);

  return g_str_has_suffix (plain, extension);
}

/* The scan: what the folder holds and the hash of each file, which is
 * what Modrinth is then asked about. */
typedef struct
{
  /* Borrowed: the caller's handle keeps the operation alive, and every
     path that frees this run has already answered it. */
  NuvashaLauncherTaskScope *scope;
  GFile *folder;
  GFileEnumerator *enumerator; /* while the batches are read */
  char *instance_directory;
  NuvashaLauncherContentType type;
  char *extension;
  GPtrArray *files; /* NuvashaLauncherContentFile* */
  GPtrArray *index_entries; /* NuvashaLauncherContentIndexEntry* */
  GHashTable *index_by_name; /* filename -> NuvashaLauncherContentIndexEntry*, borrowed */
  guint hash_pending;
  guint hash_next_index;
  gboolean hash_cancelled;

  /* The index load that has to finish before the scan can move on. */
  NuvashaLauncherTaskScope *index_operation;
} ScanRun;

static void scan_hash_next (ScanRun *run);
static void scan_hash_start_more (ScanRun *run);
static void batch_read_next (ScanRun *run);
static int compare_files (gconstpointer a, gconstpointer b);
static void scan_free (ScanRun *run);

typedef struct {
  ScanRun *run;
  NuvashaLauncherContentFile *file;
} HashInput;

static void
scan_finish (ScanRun *run)
{
  g_ptr_array_sort (run->files, compare_files);
  nuvashalauncher_task_scope_return_pointer (run->scope, g_steal_pointer (&run->files),
                                 (GDestroyNotify) g_ptr_array_unref);
  scan_free (run);
}

typedef struct
{
  NuvashaLauncherTaskScope *scope;
  GPtrArray *files;   /* NuvashaLauncherContentFile * (main thread only) */
  GPtrArray *results; /* NuvashaLauncherContentFile * scratch copies */
  NuvashaLauncherContentType type;
  gint pending;
} MetadataRun;

typedef struct
{
  MetadataRun *run;
  NuvashaLauncherContentFile *scratch;
  gboolean needs_metadata;
} MetadataWork;

static GThreadPool *metadata_pool;
static void metadata_run_free (MetadataRun *run);

static void
take_metadata (char **dest, char **src, gboolean overwrite)
{
  if (*src == NULL || **src == '\0' || (!overwrite && *dest != NULL && **dest != '\0'))
    return;
  g_free (*dest);
  *dest = g_steal_pointer (src);
}

static void
merge_local_metadata_on_main (NuvashaLauncherContentFile *dest,
                              NuvashaLauncherContentFile *src)
{
  if (dest == NULL || src == NULL)
    return;

  take_metadata (&dest->local_id, &src->local_id, TRUE);
  take_metadata (&dest->local_version, &src->local_version, TRUE);
  take_metadata (&dest->local_icon_member, &src->local_icon_member, TRUE);
  take_metadata (&dest->local_icon_path, &src->local_icon_path, TRUE);

  /* Fill gaps without replacing richer project metadata. */
  take_metadata (&dest->project_name, &src->project_name, FALSE);
  take_metadata (&dest->description, &src->description, FALSE);
  take_metadata (&dest->version_name, &src->version_name, FALSE);
  take_metadata (&dest->authors, &src->authors, FALSE);
  take_metadata (&dest->homepage, &src->homepage, FALSE);
  take_metadata (&dest->license, &src->license, FALSE);

  nuvashalauncher_content_merge_dependencies (&dest->provided_ids, src->provided_ids);
  nuvashalauncher_content_merge_dependencies (&dest->required_dependencies,
                                              src->required_dependencies);
  nuvashalauncher_content_merge_dependencies (&dest->optional_dependencies,
                                              src->optional_dependencies);
  nuvashalauncher_content_merge_dependencies (&dest->incompatible_dependencies,
                                              src->incompatible_dependencies);
  if (src->local_metadata)
    dest->local_metadata = TRUE;
}

static gboolean
metadata_run_finish_on_main (gpointer user_data)
{
  MetadataRun *run = user_data;

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (run->scope)))
    {
      nuvashalauncher_task_scope_return_error (
        run->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled"));
    }
  else
    {
      for (guint i = 0; i < run->files->len && i < run->results->len; i++)
        {
          NuvashaLauncherContentFile *file = g_ptr_array_index (run->files, i);
          NuvashaLauncherContentFile *scratch = g_ptr_array_index (run->results, i);

          if (scratch != NULL && scratch->metadata_dirty)
            {
              merge_local_metadata_on_main (file, scratch);
              file->metadata_dirty = TRUE;
            }
          file->metadata_checked = TRUE;
          nuvashalauncher_content_file_refresh_search_key (file);
        }

      nuvashalauncher_task_scope_return_boolean (run->scope, TRUE);
    }

  metadata_run_free (run);
  return G_SOURCE_REMOVE;
}

static void
metadata_run_complete (MetadataRun *run)
{
  if (!g_atomic_int_dec_and_test (&run->pending))
    return;

  g_idle_add (metadata_run_finish_on_main, run);
}

static void
metadata_work (gpointer data, gpointer user_data G_GNUC_UNUSED)
{
  MetadataWork *work = data;
  MetadataRun *run = work->run;

  if (!g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (run->scope)))
    {
      if (work->needs_metadata && work->scratch != NULL)
        {
          nuvashalauncher_content_apply_local_metadata (work->scratch, run->type);
          work->scratch->metadata_dirty = TRUE;
        }
    }

  metadata_run_complete (run);
  g_free (work);
}

static void
metadata_run_free (MetadataRun *run)
{
  g_clear_pointer (&run->results, g_ptr_array_unref);
  g_ptr_array_unref (run->files);
  nuvashalauncher_task_scope_unref (run->scope);
  g_free (run);
}

static void
local_metadata_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  MetadataRun *run = user_data;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    nuvashalauncher_task_scope_return_error (run->scope, g_steal_pointer (&error));
  else
    nuvashalauncher_task_scope_return_boolean (run->scope, TRUE);

  metadata_run_free (run);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_metadata_async (GPtrArray *files, NuvashaLauncherContentType type,
                            GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  MetadataRun *run = g_new0 (MetadataRun, 1);
  GTask *task = NULL;

  run->scope = nuvashalauncher_task_scope_ref (scope);
  run->files = g_ptr_array_ref (files);
  run->results = g_ptr_array_new_with_free_func (
    (GDestroyNotify) nuvashalauncher_content_file_free);
  run->type = type;

  if (metadata_pool == NULL)
    metadata_pool = g_thread_pool_new (metadata_work, NULL, 4, FALSE, NULL);

  guint needed = 0;
  for (guint i = 0; i < files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (files, i);
      if (!file->metadata_checked || file->sha1 == NULL || *file->sha1 == '\0')
        needed++;
    }

  if (needed == 0 || metadata_pool == NULL)
    {
      task = nuvashalauncher_task_new (NULL, nuvashalauncher_task_scope_get_cancellable (scope),
                         local_metadata_done, run);
      nuvashalauncher_task_scope_attach_task (task);
      g_task_return_boolean (task, TRUE);
      g_object_unref (task);
      return g_steal_pointer (&scope);
    }

  g_atomic_int_set (&run->pending, needed);
  for (guint i = 0; i < files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (files, i);
      if (file->metadata_checked && file->sha1 != NULL && *file->sha1 != '\0')
        {
          g_ptr_array_add (run->results, NULL);
          continue;
        }
      NuvashaLauncherContentFile *scratch = g_new0 (NuvashaLauncherContentFile, 1);
      MetadataWork *work = g_new0 (MetadataWork, 1);
      g_autoptr (GError) push_error = NULL;

      scratch->path = g_strdup (file->path);
      scratch->sha1 = g_strdup (file->sha1);
      g_ptr_array_add (run->results, scratch);

      work->run = run;
      work->scratch = scratch;
      work->needs_metadata = !file->metadata_checked;

      if (!g_thread_pool_push (metadata_pool, work, &push_error))
        {
          metadata_run_complete (run);
          g_free (work);
        }
    }

  return g_steal_pointer (&scope);
}

gboolean
nuvashalauncher_content_metadata_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
scan_free (ScanRun *run)
{
  g_clear_pointer (&run->scope, nuvashalauncher_task_scope_unref);
  g_clear_object (&run->enumerator);
  g_clear_object (&run->folder);
  if (run->index_operation != NULL)
    nuvashalauncher_task_scope_unref (run->index_operation);
  g_clear_pointer (&run->files, g_ptr_array_unref);
  g_clear_pointer (&run->index_by_name, g_hash_table_unref);
  g_clear_pointer (&run->index_entries, g_ptr_array_unref);
  g_free (run->instance_directory);
  g_free (run->extension);
  g_free (run);
}

static NuvashaLauncherContentIndexEntry *
scan_index_entry (ScanRun *run, NuvashaLauncherContentFile *file)
{
  const char *slash;
  const char *name;
  NuvashaLauncherContentIndexEntry *entry;

  if (run->index_by_name == NULL)
    return NULL;

  slash = strrchr (file->path, G_DIR_SEPARATOR);
  name = slash != NULL ? slash + 1 : file->path;
  g_autofree char *plain = nuvashalauncher_content_disabled_name (name, TRUE);
  entry = g_hash_table_lookup (run->index_by_name, plain);
  if (entry == NULL && g_strcmp0 (plain, name) != 0)
    entry = g_hash_table_lookup (run->index_by_name, name);
  if (entry != NULL &&
      entry->size == file->size &&
      ((file->mtime_usec > 0 && entry->mtime_usec == file->mtime_usec) ||
       (entry->hash != NULL && *entry->hash != '\0' &&
        file->sha1 != NULL && g_ascii_strcasecmp (file->sha1, entry->hash) == 0)))
    return entry;
  return NULL;
}

static void
copy_index_text (char **dest, const char *value)
{
  if (value != NULL && *value != '\0')
    g_set_str (dest, value);
}

static void
apply_index_entry (ScanRun *run, NuvashaLauncherContentFile *file)
{
  NuvashaLauncherContentIndexEntry *entry = scan_index_entry (run, file);

  if (entry == NULL)
    return;
  if (file->sha1 == NULL && entry->hash != NULL && *entry->hash != '\0')
    file->sha1 = g_strdup (entry->hash);
  if (file->murmur2 == 0 && entry->murmur2 != 0)
    file->murmur2 = entry->murmur2;
  copy_index_text (&file->provider, entry->provider);
  copy_index_text (&file->project_id, entry->project_id);
  copy_index_text (&file->local_id, entry->local_id);
  copy_index_text (&file->local_version, entry->local_version);
  if (entry->metadata_checked)
    nuvashalauncher_content_merge_dependencies (&file->provided_ids, entry->provided_ids);
  copy_index_text (&file->sha512, entry->hash512);
  copy_index_text (&file->download_url, entry->download_url);
  if (!file->local_metadata && g_strcmp0 (entry->project_name, entry->project_id) != 0)
    copy_index_text (&file->project_name, entry->project_name);
  copy_index_text (&file->icon_url, entry->icon_url);
  copy_index_text (&file->description, entry->description);
  copy_index_text (&file->authors, entry->authors);
  copy_index_text (&file->homepage, entry->homepage);
  copy_index_text (&file->license, entry->license);
  file->update_locked = entry->update_locked;
  file->metadata_checked = entry->metadata_checked;
  copy_index_text (&file->local_icon_member, entry->local_icon_member);
  copy_index_text (&file->local_icon_path, entry->local_icon_path);
  copy_index_text (&file->version_id, entry->version_id);
  copy_index_text (&file->version_name, entry->version_name);
  if (entry->metadata_checked)
    {
      nuvashalauncher_content_merge_dependencies (&file->required_dependencies,
                          entry->required_dependencies);
      nuvashalauncher_content_merge_dependencies (&file->optional_dependencies,
                          entry->optional_dependencies);
      nuvashalauncher_content_merge_dependencies (&file->incompatible_dependencies,
                          entry->incompatible_dependencies);
    }
}

static gboolean
is_directory_pack (GFile *child, NuvashaLauncherContentType type)
{
  g_autofree char *path = g_file_get_path (child);
  if (!path)
    return FALSE;
  gboolean shader = type == NUVASHALAUNCHER_CONTENT_SHADER_PACK;
  g_autofree char *marker = g_build_filename (path, shader ? "shaders" : NUVASHALAUNCHER_PACK_METADATA_FILE, NULL);
  return g_file_test (marker, shader ? G_FILE_TEST_IS_DIR : G_FILE_TEST_IS_REGULAR);
}

static gboolean
is_content_entry (GFile                     *child,
                  GFileInfo                 *info,
                  NuvashaLauncherContentType type,
                  const char                *extension)
{
  const char *name = g_file_info_get_name (info);
  GFileType kind = g_file_info_get_file_type (info);

  if (name == NULL || name[0] == '.')
    return FALSE;
  if (kind == G_FILE_TYPE_DIRECTORY)
    return type != NUVASHALAUNCHER_CONTENT_MOD && is_directory_pack (child, type);
  return kind == G_FILE_TYPE_REGULAR && name_is_content (name, extension);
}

guint
nuvashalauncher_content_count (const char                *instance_directory,
                               NuvashaLauncherContentType type,
                               GCancellable              *cancellable)
{
  g_autofree char *path = nuvashalauncher_content_folder_path (instance_directory, type);
  const char *extension = nuvashalauncher_content_type_extension (type);
  GFileInfo *info;
  GFile *child;
  guint count = 0;

  if (path == NULL || g_cancellable_is_cancelled (cancellable))
    return 0;

  g_autoptr (GFile) folder = g_file_new_for_path (path);
  g_autoptr (GFileEnumerator) entries = g_file_enumerate_children (
    folder, G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, NULL);

  while (entries != NULL &&
         g_file_enumerator_iterate (entries, &info, &child, cancellable, NULL) && info != NULL)
    if (is_content_entry (child, info, type, extension))
      count++;

  return count;
}

/* One batch of the folder, then the next, so that a folder with a
 * thousand files in it is read without the main loop waiting. */
static void
batch_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  ScanRun *run = user_data;
  g_autoptr (GError) error = NULL;
  g_autolist (GFileInfo) children = NULL;

  children = g_file_enumerator_next_files_finish (run->enumerator, result,
                                                  &error);

  if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (run->scope)))
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        {
          g_clear_error (&error);
          error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                       "cancelled");
        }
      nuvashalauncher_task_scope_return_error (run->scope,
                                               g_steal_pointer (&error));
      scan_free (run);
      return;
    }

  /* No list and no error is how an enumeration says it has read the
   * whole folder. */
  if (children == NULL && error != NULL)
    {
      nuvashalauncher_task_scope_return_error (run->scope, g_steal_pointer (&error));
      scan_free (run);
      return;
    }

  for (GList *item = children; item != NULL; item = item->next)
    {
      GFileInfo *info = item->data;
      /* Borrowed from @info, which is dropped with the list. */
      const char *name = g_file_info_get_name (info);
      g_autoptr (GFile) child = NULL;
      NuvashaLauncherContentFile *file = NULL;

      GFileType ftype = g_file_info_get_file_type (info);
      gboolean is_dir_pack = ftype == G_FILE_TYPE_DIRECTORY;

      if (name == NULL)
        continue;

      child = g_file_get_child (run->folder, name);
      if (!is_content_entry (child, info, run->type, run->extension))
        continue;

      guint64 mtime_sec = g_file_info_get_attribute_uint64 (
        info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
      guint32 mtime_subsec = g_file_info_get_attribute_uint32 (
        info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);

      file = g_new0 (NuvashaLauncherContentFile, 1);
      file->path = g_file_get_path (child);
      file->filename = is_dir_pack
                         ? g_strdup (name)
                         : nuvashalauncher_content_disabled_name (name, TRUE);
      file->size = is_dir_pack ? 0 : g_file_info_get_size (info);
      file->mtime_usec = mtime_sec <= (guint64) (G_MAXINT64 / G_USEC_PER_SEC - 1)
                           ? (gint64) mtime_sec * G_USEC_PER_SEC +
                             (gint64) mtime_subsec
                           : 0;
      file->enabled = is_dir_pack || g_strcmp0 (name, file->filename) == 0;
      file->is_directory = is_dir_pack;
      apply_index_entry (run, file);
      g_ptr_array_add (run->files, file);
    }

  if (children != NULL)
    {
      batch_read_next (run);
      return;
    }

  scan_hash_next (run);
}

static void
batch_read_next (ScanRun *run)
{
  g_file_enumerator_next_files_async (run->enumerator, 64, G_PRIORITY_DEFAULT,
                                       nuvashalauncher_task_scope_get_cancellable (run->scope),
                                      batch_ready, run);
}

static void
scan_children_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  ScanRun *run = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFileEnumerator) enumerator = NULL;

  enumerator = g_file_enumerate_children_finish (G_FILE (source), result,
                                                 &error);

  if (enumerator == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
        nuvashalauncher_task_scope_return_pointer (
          run->scope, g_steal_pointer (&run->files),
          (GDestroyNotify) g_ptr_array_unref);
      else
        nuvashalauncher_task_scope_return_error (run->scope, g_steal_pointer (&error));
      scan_free (run);
      return;
    }

  run->enumerator = g_steal_pointer (&enumerator);
  batch_read_next (run);
}

static void
scan_index_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  ScanRun *run = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) entries =
    nuvashalauncher_content_index_load_finish (result, &error);

  if (run->index_operation != NULL)
    {
      nuvashalauncher_task_scope_unref (run->index_operation);
      run->index_operation = NULL;
    }

  /* A missing or damaged index is recoverable. Rebuild what the hash lookup
   * can determine and keep the folder usable offline. */
  if (entries == NULL)
    {
      g_clear_error (&error);
      entries = g_ptr_array_new_with_free_func (
        (GDestroyNotify) nuvashalauncher_content_index_entry_free);
    }
  run->index_entries = g_steal_pointer (&entries);
  run->index_by_name = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < run->index_entries->len; i++)
    {
      NuvashaLauncherContentIndexEntry *entry =
        g_ptr_array_index (run->index_entries, i);

      if (entry->filename != NULL &&
          !g_hash_table_contains (run->index_by_name, entry->filename))
        g_hash_table_insert (run->index_by_name, entry->filename, entry);
    }

  g_file_enumerate_children_async (
    run->folder,
    G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE ","
    G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED ","
    G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, G_PRIORITY_DEFAULT,
     nuvashalauncher_task_scope_get_cancellable (run->scope), scan_children_ready, run);
}

static void
scan_hash_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  HashInput *input = user_data;
  ScanRun *run = input->run;
  NuvashaLauncherContentFile *file = input->file;
  g_autoptr (GError) error = NULL;
  g_autofree char *digest = NULL;

  digest = nuvashalauncher_download_hash_file_finish (result, &error);

   if (g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (run->scope)))
    run->hash_cancelled = TRUE;

  if (digest != NULL)
    {
      file->sha1 = g_steal_pointer (&digest);
      apply_index_entry (run, file);
    }
  else
    {
      /* A file that cannot be read is still a file that is there: it is
       * listed under its own name, without an answer from Modrinth. */
      g_clear_error (&error);
    }

  g_free (input);
  run->hash_pending--;
  if (run->hash_cancelled)
    {
      if (run->hash_pending == 0)
        {
          nuvashalauncher_task_scope_return_error (
            run->scope,
            g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                 "cancelled"));
          scan_free (run);
        }
      return;
    }

  scan_hash_start_more (run);
}

static void
scan_hash_next (ScanRun *run)
{
  run->hash_pending = 0;
  run->hash_next_index = 0;
  scan_hash_start_more (run);
}

static void
scan_hash_start_more (ScanRun *run)
{
  while (run->hash_pending < 8 && run->hash_next_index < run->files->len)
    {
      NuvashaLauncherContentFile *file =
        g_ptr_array_index (run->files, run->hash_next_index++);

      if (file->sha1 != NULL || file->is_directory)
        continue;

      g_autoptr (GFile) handle = g_file_new_for_path (file->path);
      HashInput *input = g_new (HashInput, 1);
      input->run = run;
      input->file = file;
      nuvashalauncher_task_scope_release_when_done (
           nuvashalauncher_download_hash_file_async (handle, G_CHECKSUM_SHA1,
                                         scan_hash_ready, input),
           nuvashalauncher_task_scope_get_cancellable (run->scope));
      run->hash_pending++;
    }

  if (run->hash_pending == 0 && run->hash_next_index >= run->files->len)
    scan_finish (run);
}

static int
compare_files (gconstpointer a, gconstpointer b)
{
  const NuvashaLauncherContentFile *left = *(const NuvashaLauncherContentFile *const *) a;
  const NuvashaLauncherContentFile *right = *(const NuvashaLauncherContentFile *const *) b;

  return g_utf8_collate (left->filename, right->filename);
}

NuvashaLauncherTaskScope *
nuvashalauncher_content_scan_async (const char *instance_directory, NuvashaLauncherContentType type,
                        GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  ScanRun *run = NULL;
  g_autofree char *folder = NULL;

  g_return_val_if_fail (instance_directory != NULL, NULL);

  folder = nuvashalauncher_content_folder_path (instance_directory, type);
  run = g_new0 (ScanRun, 1);
  run->scope = nuvashalauncher_task_scope_ref (scope);
  nuvashalauncher_task_scope_set_check_cancellable (run->scope, FALSE);
  run->folder = g_file_new_for_path (folder);
  run->instance_directory = g_strdup (instance_directory);
  run->type = type;
  run->extension = g_strdup (nuvashalauncher_content_type_extension (type));
  run->files =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_content_file_free);

  run->index_operation = nuvashalauncher_content_index_load_async (instance_directory, type,
                                                       scan_index_ready, run);

  return g_steal_pointer (&scope);
}

GPtrArray *
nuvashalauncher_content_scan_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, NULL), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
