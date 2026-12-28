/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "worlds-page-private.h"
#include "util/task.h"
#include "instance/instance.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "widgets/reorder-list.h"
#include "widgets/ui-feedback.h"

#define MAX_WORLD_UNPACKED_BYTES (G_GUINT64_CONSTANT (64) * 1024 * 1024 * 1024)

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *
worlds_page_game_type_label (gint32 game_type)
{
  switch (game_type)
    {
    case 0:
      return _("Survival");
    case 1:
      return _("Creative");
    case 2:
      return _("Adventure");
    case 3:
      return _("Spectator");
    default:
      return _("Unknown");
    }
}

gint
worlds_page_compare_worlds (gconstpointer a, gconstpointer b)
{
  const WorldEntry *wa = *(const WorldEntry *const *) a;
  const WorldEntry *wb = *(const WorldEntry *const *) b;

  if (wa->last_played != wb->last_played)
    return wa->last_played > wb->last_played ? -1 : 1;

  return g_utf8_collate (wa->name, wb->name);
}

static gboolean
write_archive_entry_to_path (struct archive *a, const char *target,
                             guint64 *total_bytes, GError **error)
{
  int fd = open (target, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd < 0)
    {
      int errsv = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
                   "Could not create world file \"%s\": %s",
                   target, g_strerror (errsv));
      return FALSE;
    }

  guint8 chunk[65536];
  la_ssize_t n = 0;
  while ((n = archive_read_data (a, chunk, sizeof chunk)) > 0)
    {
      if ((guint64) n > MAX_WORLD_UNPACKED_BYTES - *total_bytes)
        {
          close (fd);
          g_unlink (target);
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "World archive exceeds maximum unpacked size");
          return FALSE;
        }
      *total_bytes += (guint64) n;

      gsize off = 0;
      while (off < (gsize) n)
        {
          ssize_t w = write (fd, chunk + off, (gsize) n - off);
          if (w < 0)
            {
              if (errno == EINTR)
                continue;
              int errsv = errno;
              close (fd);
              g_unlink (target);
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
                           "Could not write world file \"%s\": %s",
                           target, g_strerror (errsv));
              return FALSE;
            }
          off += (gsize) w;
        }
    }

  if (n < 0)
    {
      close (fd);
      g_unlink (target);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           archive_error_string (a) != NULL
                             ? archive_error_string (a)
                             : "Archive error");
      return FALSE;
    }

  if (close (fd) != 0)
    {
      int errsv = errno;
      g_unlink (target);
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
                   "Could not finalize world file \"%s\": %s",
                   target, g_strerror (errsv));
      return FALSE;
    }

  return TRUE;
}

static struct archive *
open_world_archive (const char *zip_path, GError **error)
{
  struct archive *a = archive_read_new ();
  archive_read_support_format_all (a);
  archive_read_support_filter_all (a);

  if (archive_read_open_filename (a, zip_path, 10240) == ARCHIVE_OK)
    return a;

  const char *message = archive_error_string (a);
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, message ? message : "Archive error");
  archive_read_free (a);
  return NULL;
}

static gboolean
find_world_prefix (const char *zip_path, char **prefix, GError **error)
{
  struct archive *a = open_world_archive (zip_path, error);
  if (a == NULL)
    return FALSE;
  gboolean found_root_level = FALSE;
  struct archive_entry *entry = NULL;

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      if (g_strcmp0 (p, NUVASHALAUNCHER_WORLD_LEVEL_FILE) == 0)
        {
          found_root_level = TRUE;
          break;
        }
      const char *slash = strchr (p, '/');
      if (slash != NULL && g_strcmp0 (slash + 1, NUVASHALAUNCHER_WORLD_LEVEL_FILE) == 0 && *prefix == NULL)
        *prefix = g_strndup (p, (gsize) (slash - p + 1));
    }
  archive_read_free (a);

  if (!found_root_level && *prefix == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Archive does not contain a Minecraft world (level.dat missing)");
      return FALSE;
    }
  return TRUE;
}

static gboolean
extract_world_zip (const char *zip_path, const char *saves_dir, GError **error)
{
  g_autofree char *prefix = NULL;
  if (!find_world_prefix (zip_path, &prefix, error))
    return FALSE;

  g_autofree char *base = g_path_get_basename (zip_path);
  char *dot = strrchr (base, '.');
  if (dot != NULL)
    *dot = '\0';
  g_autofree char *raw_name = prefix != NULL
    ? g_strndup (prefix, strlen (prefix) - 1)
    : g_strdup (base);
  g_autofree char *safe_name = nuvashalauncher_instance_sanitize_name (raw_name);
  g_autofree char *dest_folder = worlds_page_unique_folder_in (saves_dir, safe_name);
  g_autofree char *dest_dir = g_build_filename (saves_dir, dest_folder, NULL);

  if (g_mkdir_with_parents (dest_dir, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "Could not create world directory");
      return FALSE;
    }

  struct archive *a = open_world_archive (zip_path, error);
  if (a == NULL)
    {
      nuvashalauncher_fs_remove_tree (dest_dir);
      return FALSE;
    }

  struct archive_entry *entry = NULL;
  gboolean ok = TRUE;
  guint64 total_bytes = 0;
  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      if (prefix != NULL)
        {
          if (!g_str_has_prefix (p, prefix))
            continue;
          p += strlen (prefix);
        }
      p += strspn (p, "/");
      gsize plen = strlen (p);
      while (plen > 0 && p[plen - 1] == '/')
        plen--;
      g_autofree char *rel = g_strndup (p, plen);
      if (!nuvashalauncher_fs_archive_path_is_safe (rel))
        continue;

      g_autofree char *target = g_build_filename (dest_dir, rel, NULL);
      if (archive_entry_filetype (entry) == AE_IFDIR)
        {
          g_mkdir_with_parents (target, 0755);
          continue;
        }
      if (archive_entry_filetype (entry) != AE_IFREG)
        continue;

      g_autofree char *parent = g_path_get_dirname (target);
      g_mkdir_with_parents (parent, 0755);

      if (!write_archive_entry_to_path (a, target, &total_bytes, error))
        {
          ok = FALSE;
          break;
        }
    }

  archive_read_free (a);
  if (!ok)
    nuvashalauncher_fs_remove_tree (dest_dir);
  return ok;
}

typedef struct
{
  char *zip_path;
  char *saves_dir;
} ExtractWorldOp;

static void
extract_world_op_free (ExtractWorldOp *op)
{
  g_free (op->zip_path);
  g_free (op->saves_dir);
  g_free (op);
}

static void
extract_world_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                      gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  ExtractWorldOp *op = task_data;
  g_autoptr (GError) error = NULL;

  if (!extract_world_zip (op->zip_path, op->saves_dir, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_add_world_extracted (GObject *source, GAsyncResult *result,
                        gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  g_autoptr (GError) error = NULL;

  if (self->saves_dir == NULL || self->worlds == NULL)
    return;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);
      return;
    }

  nuvashalauncher_worlds_page_reload (self);
}

static void
on_add_world_file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherWorldsPage) self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      if (error != NULL && self->toasts != NULL &&
          !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
          !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);
      return;
    }
  if (self->saves_dir == NULL)
    return;

  char *path = g_file_get_path (file);
  if (path == NULL)
    return;

  ExtractWorldOp *op = g_new0 (ExtractWorldOp, 1);

  op->zip_path = path;
  op->saves_dir = g_strdup (self->saves_dir);

  nuvashalauncher_task_run_worker (self, NULL,
                                  extract_world_thread, op, (GDestroyNotify) extract_world_op_free,
                                  on_add_world_extracted, NULL);
}

void
worlds_page_on_add_world_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_filter_set_name (filter, _("World archives (*.zip)"));
  gtk_file_filter_add_suffix (filter, "zip");
  g_list_store_append (filters, filter);

  gtk_file_dialog_set_title (dialog, _("Add World"));
  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));

  gtk_file_dialog_open (dialog, NULL,
                        NULL, on_add_world_file_chosen, g_object_ref (self));
}

