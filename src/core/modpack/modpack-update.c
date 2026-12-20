/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE
#include "modpack-install-private.h"
#include "instance/instance-components.h"
#include "instance/instance-manager-private.h"
#include "util/fs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#define PACK_GROUP "Modpack"

GKeyFile *
nuvashalauncher_modpack_read_inventory (const char *directory)
{
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GKeyFile) record = g_key_file_new ();

  if (g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) !=
      G_FILE_TYPE_REGULAR ||
      !g_key_file_load_from_file (record, path, G_KEY_FILE_NONE, NULL))
    return NULL;
  return g_steal_pointer (&record);
}

gboolean
nuvashalauncher_modpack_link_publication (const char *directory, const char *archive_hash,
                                         const NuvashaLauncherModrinthVersion *version,
                                         GError **error)
{
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  g_autofree char *hash = record != NULL
    ? g_key_file_get_string (record, PACK_GROUP, "archive-sha1", NULL) : NULL;
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);

  if (hash == NULL || g_ascii_strcasecmp (hash, archive_hash) != 0 ||
      !nuvashalauncher_modrinth_version_has_hash (version, hash) ||
      version->project_id == NULL || version->version_id == NULL ||
      version->version_type == NULL || version->version_number == NULL || !version->has_published_usec)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the installed archive could not be matched to this publication");
      return FALSE;
    }

  g_key_file_set_string (record, PACK_GROUP, "project-id", version->project_id);
  g_key_file_set_string (record, PACK_GROUP, "publication-id", version->version_id);
  g_key_file_set_string (record, PACK_GROUP, "publication-version", version->version_number);
  g_key_file_set_string (record, PACK_GROUP, "channel", version->version_type);
  g_key_file_set_int64 (record, PACK_GROUP, "published-usec", version->published_usec);
  return g_key_file_save_to_file (record, path, error);
}

static void
on_publication_identified (GObject *source G_GNUC_UNUSED,
                           GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherInstance) instance = user_data;
  g_autoptr (NuvashaLauncherModrinthVersion) version =
    nuvashalauncher_modrinth_version_by_hash_finish (result, NULL);
  if (version == NULL || nuvashalauncher_instance_is_updating_modpack (instance))
    return;

  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  if (record != NULL)
    {
      g_autofree char *hash = g_key_file_get_string (record, PACK_GROUP, "archive-sha1", NULL);
      if (hash != NULL)
        nuvashalauncher_modpack_link_publication (directory, hash, version, NULL);
    }
}

void
nuvashalauncher_modpack_identify_publication (NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  if (record != NULL)
    {
      g_autofree char *project = g_key_file_get_string (record, PACK_GROUP, "project-id", NULL);
      g_autofree char *hash = g_key_file_get_string (record, PACK_GROUP, "archive-sha1", NULL);
      if (project == NULL && hash != NULL)
        nuvashalauncher_task_scope_release_when_done (
          nuvashalauncher_modrinth_version_by_hash_async (
            hash, on_publication_identified, g_object_ref (instance)), NULL);
    }
}

static gboolean
visit_tree (GFile *directory, const char *prefix, GPtrArray *inventory,
            GHashTable *omit, GFile *destination, guint depth,
            GCancellable *cancellable, GError **error)
{
  g_autoptr (GError) read_error = NULL;
  g_autoptr (GFileEnumerator) entries = NULL;

  if (depth > 128)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS,
                           "modpack directory exceeds maximum depth");
      return FALSE;
    }

  entries = g_file_enumerate_children (
    directory, G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable, error);
  if (entries == NULL)
    return FALSE;

  for (;;)
    {
      g_autoptr (GFileInfo) entry = g_file_enumerator_next_file (entries, cancellable, &read_error);
      if (entry == NULL)
        break;
      const char *name = g_file_info_get_name (entry);
      g_autofree char *relative = g_build_filename (prefix, name, NULL);
      g_autoptr (GFile) child = g_file_get_child (directory, name);
      g_autoptr (GFile) target = destination != NULL ? g_file_get_child (destination, name) : NULL;
      GFileType type = g_file_info_get_file_type (entry);
      GFileType target_type = target != NULL
        ? g_file_query_file_type (target, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable)
        : G_FILE_TYPE_UNKNOWN;

      if (destination != NULL && (g_str_equal (relative, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE) ||
          g_str_equal (relative, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE) ||
          g_hash_table_contains (omit, relative)))
        continue;

      if (type == G_FILE_TYPE_DIRECTORY)
        {
          if (target == NULL || target_type == G_FILE_TYPE_DIRECTORY)
            {
              if (!visit_tree (child, relative, inventory, omit, target, depth + 1,
                               cancellable, error))
                return FALSE;
            }
          else if (target_type == G_FILE_TYPE_UNKNOWN)
            {
              if (!g_file_make_directory (target, cancellable, error) ||
                  !visit_tree (child, relative, inventory, omit, target, depth + 1,
                               cancellable, error))
                return FALSE;
            }
          else
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                           "modpack file conflicts with directory %s", relative);
              return FALSE;
            }
        }
      else if (inventory != NULL)
        g_ptr_array_add (inventory, g_steal_pointer (&relative));
      else if (target_type == G_FILE_TYPE_UNKNOWN &&
               !g_file_copy (child, target, G_FILE_COPY_NOFOLLOW_SYMLINKS,
                             cancellable, NULL, NULL, error))
        return FALSE;
    }

  if (read_error != NULL)
    {
      g_propagate_error (error, g_steal_pointer (&read_error));
      return FALSE;
    }
  return TRUE;
}

gboolean
nuvashalauncher_modpack_write_inventory (NuvashaLauncherModpack *pack, const char *directory,
                                        GCancellable *cancellable, GError **error)
{
  g_autoptr (GFile) root = g_file_new_for_path (directory);
  g_autoptr (GPtrArray) files = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GKeyFile) record = g_key_file_new ();
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_INVENTORY_FILE, NULL);

  if (!visit_tree (root, "", files, NULL, NULL, 0, cancellable, error))
    return FALSE;

  g_autofree char *pending = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  if (g_file_test (path, G_FILE_TEST_EXISTS) || g_file_test (pending, G_FILE_TEST_EXISTS))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                           "the pack contains a reserved launcher path");
      return FALSE;
    }

  if (pack->archive_path != NULL)
    {
      g_autoptr (GFile) archive = g_file_new_for_path (pack->archive_path);
      g_autoptr (GFileInputStream) stream = g_file_read (archive, cancellable, error);
      g_autoptr (GChecksum) checksum = g_checksum_new (G_CHECKSUM_SHA1);
      guint8 buffer[65536];
      gssize length;

      if (stream == NULL)
        return FALSE;
      while ((length = g_input_stream_read (G_INPUT_STREAM (stream), buffer,
                                            sizeof buffer, cancellable, error)) > 0)
        g_checksum_update (checksum, buffer, length);
      if (length < 0)
        return FALSE;
      g_key_file_set_string (record, PACK_GROUP, "archive-sha1", g_checksum_get_string (checksum));
    }
  g_key_file_set_string_list (record, PACK_GROUP, "files",
                              (const char * const *) files->pdata, files->len);
  return g_key_file_save_to_file (record, path, error);
}

gboolean
nuvashalauncher_modpack_merge_instance (const char *directory, const char *stage,
                                       GCancellable *cancellable, GError **error)
{
  g_autoptr (GKeyFile) record = nuvashalauncher_modpack_read_inventory (directory);
  g_auto (GStrv) paths = NULL;
  g_autoptr (GHashTable) omit = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GFile) source = g_file_new_for_path (directory);
  g_autoptr (GFile) destination = g_file_new_for_path (stage);

  if (record == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the installed modpack inventory is unavailable");
      return FALSE;
    }

  paths = g_key_file_get_string_list (record, PACK_GROUP, "files", NULL, error);
  if (paths == NULL)
    return FALSE;
  for (guint i = 0; paths[i] != NULL; i++)
    {
      g_hash_table_add (omit, g_strdup (paths[i]));
      if (g_str_has_suffix (paths[i], ".jar"))
        g_hash_table_add (omit, g_strconcat (paths[i], ".disabled", NULL));
    }

  if (g_file_query_file_type (source, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable) !=
      G_FILE_TYPE_DIRECTORY)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                           "the instance path is not a real directory");
      return FALSE;
    }
  return visit_tree (source, "", NULL, omit, destination, 0, cancellable, error);
}

static gboolean
exchange_directories (const char *directory, const char *stage, GError **error)
{
  if (renameat2 (AT_FDCWD, directory, AT_FDCWD, stage, RENAME_EXCHANGE) == 0)
    return TRUE;

  int code = errno;
  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (code),
               "cannot exchange instance and staged modpack: %s", g_strerror (code));
  return FALSE;
}

gboolean
nuvashalauncher_modpack_commit_update (NuvashaLauncherInstanceManager *manager,
                                      NuvashaLauncherInstance *instance,
                                      NuvashaLauncherModpack *pack,
                                      const char *directory, const char *stage,
                                      GError **error)
{
  g_autofree char *game = NULL;
  g_autofree char *loader_version = NULL;
  g_autofree char *name = NULL;
  g_autofree char *summary = NULL;
  g_autofree char *version = NULL;
  NuvashaLauncherLoader loader;

  g_object_get (instance, "minecraft-version", &game, "loader", &loader,
                "loader-version", &loader_version, "modpack-name", &name,
                "modpack-summary", &summary, "modpack-version-id", &version, NULL);

  g_autofree char *marker = g_build_filename (stage, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  g_autoptr (GKeyFile) pending = g_key_file_new ();
  g_key_file_set_string (pending, PACK_GROUP, "instance-id", nuvashalauncher_instance_get_id (instance));
  g_key_file_set_string (pending, PACK_GROUP, "minecraft", pack->minecraft_version);
  g_key_file_set_integer (pending, PACK_GROUP, "loader", pack->loader);
  g_key_file_set_string (pending, PACK_GROUP, "loader-version", pack->loader_version != NULL ? pack->loader_version : "");
  g_key_file_set_string (pending, PACK_GROUP, "name", pack->name != NULL ? pack->name : "");
  g_key_file_set_string (pending, PACK_GROUP, "summary", pack->summary != NULL ? pack->summary : "");
  g_key_file_set_string (pending, PACK_GROUP, "version", pack->version_id != NULL ? pack->version_id : "");
  gsize marker_length = 0;
  g_autofree char *marker_text = g_key_file_to_data (pending, &marker_length, NULL);
  if (!nuvashalauncher_fs_replace_contents (marker, marker_text, marker_length, 0600, error) ||
      !exchange_directories (directory, stage, error))
    {
      nuvashalauncher_fs_remove_tree (stage);
      return FALSE;
    }

  g_object_freeze_notify (G_OBJECT (instance));
  gboolean updated = nuvashalauncher_instance_component_set_version (
    instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, pack->minecraft_version, error) &&
    nuvashalauncher_instance_set_loader (instance, pack->loader, pack->loader_version, error);

  if (updated)
    {
      g_object_set (instance, "modpack-name", pack->name, "modpack-summary", pack->summary,
                    "modpack-version-id", pack->version_id, NULL);
      updated = nuvashalauncher_instance_manager_save (manager, error) &&
                instance_manager_flush_sync (manager, error);
    }
  if (!updated)
    {
      g_autoptr (GError) rollback_error = NULL;
      if (!exchange_directories (directory, stage, &rollback_error))
        {
          g_prefix_error (error, "Rollback failed (%s). Original instance is at %s. ",
                          rollback_error->message, stage);
          g_object_thaw_notify (G_OBJECT (instance));
          return FALSE;
        }

      nuvashalauncher_instance_component_set_version (
        instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, game, NULL);
      nuvashalauncher_instance_set_loader (instance, loader, loader_version, NULL);
      g_object_set (instance, "modpack-name", name, "modpack-summary", summary,
                    "modpack-version-id", version, NULL);
      nuvashalauncher_instance_manager_save (manager, NULL);
    }
  g_object_thaw_notify (G_OBJECT (instance));
  if (updated)
    nuvashalauncher_modpack_clear_recovery (instance);
  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_fs_remove_tree_async (stage, NULL, NULL), NULL);
  return updated;
}


gboolean
nuvashalauncher_modpack_recover_update (NuvashaLauncherInstance *instance, gboolean *recovered, GError **error)
{
  *recovered = FALSE;
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GKeyFile) record = g_key_file_new ();

  if (g_file_query_file_type (file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) !=
      G_FILE_TYPE_REGULAR)
    return TRUE;
  if (!g_key_file_load_from_file (record, path, G_KEY_FILE_NONE, error))
    return FALSE;

  g_autofree char *id = g_key_file_get_string (record, PACK_GROUP, "instance-id", NULL);
  if (g_strcmp0 (id, nuvashalauncher_instance_get_id (instance)) != 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "modpack recovery record belongs to a different instance");
      return FALSE;
    }

  g_autofree char *game = g_key_file_get_string (record, PACK_GROUP, "minecraft", NULL);
  g_autofree char *loader_version = g_key_file_get_string (record, PACK_GROUP, "loader-version", NULL);
  g_autofree char *name = g_key_file_get_string (record, PACK_GROUP, "name", NULL);
  g_autofree char *summary = g_key_file_get_string (record, PACK_GROUP, "summary", NULL);
  g_autofree char *version = g_key_file_get_string (record, PACK_GROUP, "version", NULL);
  int loader = g_key_file_get_integer (record, PACK_GROUP, "loader", error);
  if (error != NULL && *error != NULL)
    return FALSE;

  if (!nuvashalauncher_instance_component_set_version (
        instance, NUVASHALAUNCHER_COMPONENT_MINECRAFT, game, error) ||
      !nuvashalauncher_instance_set_loader (instance, loader,
          loader_version != NULL && *loader_version != '\0' ? loader_version : NULL, error))
    return FALSE;
  g_object_set (instance, "modpack-name", name, "modpack-summary", summary,
                "modpack-version-id", version, NULL);
  *recovered = TRUE;
  return TRUE;
}


void
nuvashalauncher_modpack_clear_recovery (NuvashaLauncherInstance *instance)
{
  g_autofree char *directory = NULL;
  g_object_get (instance, "directory", &directory, NULL);
  g_autofree char *path = g_build_filename (directory, NUVASHALAUNCHER_MODPACK_RECOVERY_FILE, NULL);
  nuvashalauncher_fs_unlink (path, NULL);
}
