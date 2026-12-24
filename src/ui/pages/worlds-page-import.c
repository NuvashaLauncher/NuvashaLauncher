/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "worlds-page-private.h"
#include "instance/instance.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "minecraft/nbt.h"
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

WorldEntry *
worlds_page_read_world_entry (const char *saves_dir, const char *folder_name)
{
  g_autofree char *world_path = g_build_filename (saves_dir, folder_name, NULL);
  g_autofree char *level_dat = g_build_filename (world_path, "level.dat", NULL);

  if (!g_file_test (world_path, G_FILE_TEST_IS_DIR) ||
      !g_file_test (level_dat, G_FILE_TEST_IS_REGULAR))
    return NULL;

  WorldEntry *w = g_new0 (WorldEntry, 1);
  w->folder_name = g_strdup (folder_name);
  w->path = g_steal_pointer (&world_path);
  w->level_dat_path = g_steal_pointer (&level_dat);
  w->game_type = -1;

  g_autofree char *icon = g_build_filename (w->path, "icon.png", NULL);
  if (g_file_test (icon, G_FILE_TEST_IS_REGULAR))
    w->icon_path = g_steal_pointer (&icon);

  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_parse_file (w->level_dat_path, NULL);
  NuvashaLauncherNbtTag *data =
    root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;

  if (data != NULL)
    {
      const char *lvl = nuvashalauncher_nbt_compound_get_string (data, "LevelName");
      w->name = g_strdup (lvl != NULL && *lvl != '\0' ? lvl : folder_name);
      w->game_type = nuvashalauncher_nbt_compound_get_int (data, "GameType", -1);
      w->hardcore = nuvashalauncher_nbt_compound_get_byte (data, "hardcore", 0) != 0;
      w->allow_commands = nuvashalauncher_nbt_compound_get_byte (data, "allowCommands", 0) != 0;
      w->last_played = nuvashalauncher_nbt_compound_get_long (data, "LastPlayed", 0);

      NuvashaLauncherNbtTag *ver = nuvashalauncher_nbt_compound_get (data, "Version");
      if (ver != NULL)
        {
          const char *vname = nuvashalauncher_nbt_compound_get_string (ver, "Name");
          if (vname != NULL && *vname != '\0')
            w->mc_version = g_strdup (vname);
        }

      NuvashaLauncherNbtTag *wgs =
        nuvashalauncher_nbt_compound_get (data, "WorldGenSettings");
      if (wgs != NULL && nuvashalauncher_nbt_compound_get (wgs, "seed") != NULL)
        {
          w->seed = nuvashalauncher_nbt_compound_get_long (wgs, "seed", 0);
          w->has_seed = TRUE;
        }
      else if (nuvashalauncher_nbt_compound_get (data, "RandomSeed") != NULL)
        {
          w->seed = nuvashalauncher_nbt_compound_get_long (data, "RandomSeed", 0);
          w->has_seed = TRUE;
        }
    }
  else
    {
      w->name = g_strdup (folder_name);
    }

  {
    g_autofree char *name_folded = w->name != NULL ? g_utf8_casefold (w->name, -1) : NULL;
    g_autofree char *folder_folded = w->folder_name != NULL ? g_utf8_casefold (w->folder_name, -1) : NULL;

    w->search_key = g_strconcat (name_folded != NULL ? name_folded : "",
                                 " ", folder_folded != NULL ? folder_folded : "",
                                 NULL);
  }

  return w;
}

static gboolean
world_entry_path_is_safe (const char *path)
{
  const char *p = path;

  if (path == NULL || *path == '\0' || path[0] == '/' || strchr (path, '\\') != NULL)
    return FALSE;

  while (*p != '\0')
    {
      const char *slash = strchr (p, '/');
      gsize len = slash != NULL ? (gsize) (slash - p) : strlen (p);

      if (len == 0 ||
          (len == 1 && p[0] == '.') ||
          (len == 2 && p[0] == '.' && p[1] == '.'))
        return FALSE;

      if (slash == NULL)
        break;
      p = slash + 1;
    }

  return TRUE;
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

static gboolean
extract_world_zip (const char *zip_path, const char *saves_dir, GError **error)
{
  struct archive *a = archive_read_new ();
  archive_read_support_format_all (a);
  archive_read_support_filter_all (a);

  if (archive_read_open_filename (a, zip_path, 10240) != ARCHIVE_OK)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           archive_error_string (a) != NULL
                             ? archive_error_string (a)
                             : "Archive error");
      archive_read_free (a);
      return FALSE;
    }

  /* Detect whether level.dat sits at root or inside a single top-level dir. */
  g_autofree char *prefix = NULL;
  gboolean found_root_level = FALSE;
  struct archive_entry *entry = NULL;

  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *p = archive_entry_pathname (entry);
      if (p == NULL)
        continue;
      if (g_strcmp0 (p, "level.dat") == 0)
        {
          found_root_level = TRUE;
          break;
        }
      const char *slash = strchr (p, '/');
      if (slash != NULL && g_strcmp0 (slash + 1, "level.dat") == 0 && prefix == NULL)
        prefix = g_strndup (p, (gsize) (slash - p + 1));
    }
  archive_read_free (a);

  if (!found_root_level && prefix == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Archive does not contain a Minecraft world (level.dat missing)");
      return FALSE;
    }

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

  a = archive_read_new ();
  archive_read_support_format_all (a);
  archive_read_support_filter_all (a);
  if (archive_read_open_filename (a, zip_path, 10240) != ARCHIVE_OK)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           archive_error_string (a) != NULL
                             ? archive_error_string (a)
                             : "Archive error");
      archive_read_free (a);
      nuvashalauncher_fs_remove_tree (dest_dir);
      return FALSE;
    }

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
      while (*p == '/')
        p++;
      if (*p == '\0')
        continue;

      /* Trim trailing slash on directory entries before path validation. */
      gsize plen = strlen (p);
      while (plen > 0 && p[plen - 1] == '/')
        plen--;
      if (plen == 0)
        continue;
      g_autofree char *rel = g_strndup (p, plen);
      if (!world_entry_path_is_safe (rel))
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
  g_autoptr (GTask) task = NULL;

  op->zip_path = path;
  op->saves_dir = g_strdup (self->saves_dir);

  task = g_task_new (self, NULL, on_add_world_extracted, NULL);
  g_task_set_task_data (task, op, (GDestroyNotify) extract_world_op_free);
  g_task_run_in_thread (task, extract_world_thread);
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

