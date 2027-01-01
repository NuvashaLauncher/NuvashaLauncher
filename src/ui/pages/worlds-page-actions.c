/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "worlds-page-private.h"
#include "util/task.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "minecraft/nbt.h"
#include "minecraft/world-import.h"
#include "widgets/ui-feedback.h"

#include <errno.h>
#include <glib/gstdio.h>

gboolean
worlds_page_can_modify (NuvashaLauncherWorldsPage *self)
{
  if (nuvashalauncher_instance_is_updating_modpack (self->instance))
    {
      nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts),
                                     _("The instance is updating its modpack."));
      return FALSE;
    }

  if (self->launcher == NULL ||
      !nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    return TRUE;

  nuvashalauncher_ui_show_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts),
                                 _("Stop Minecraft before changing this world."));
  return FALSE;
}

void
worlds_page_join_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || self->launcher == NULL || w == NULL)
    return;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    {
      if (g_strcmp0 (nuvashalauncher_launcher_get_quick_play_world (self->launcher),
                     w->folder_name) == 0)
        nuvashalauncher_ui_confirm_stop (GTK_WIDGET (self), self->launcher);
      return;
    }

  nuvashalauncher_launcher_set_quick_play (self->launcher, w->folder_name, NULL);
  nuvashalauncher_launcher_start (self->launcher);
}

typedef struct {
  NuvashaLauncherWorldsPage *page;
  char *level_dat_path;
  GtkEntry *entry;
} RenameWorldData;

static void
rename_world_data_free (RenameWorldData *d)
{
  if (d == NULL)
    return;
  g_clear_object (&d->page);
  g_free (d->level_dat_path);
  g_free (d);
}

typedef struct {
  char *level_dat_path;
  char *new_name;
} RenameWorldOp;

static void
rename_world_op_free (RenameWorldOp *op)
{
  if (op == NULL)
    return;
  g_free (op->level_dat_path);
  g_free (op->new_name);
  g_free (op);
}

static void
rename_world_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable G_GNUC_UNUSED)
{
  RenameWorldOp *op = task_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_parse_file (op->level_dat_path, &error);
  NuvashaLauncherNbtTag *data =
    root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;

  if (data == NULL)
    {
      if (error == NULL)
        g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                             "World level.dat is missing Data tag");
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  nuvashalauncher_nbt_compound_set (
    data, nuvashalauncher_nbt_new_string ("LevelName", op->new_name));
  if (!nuvashalauncher_nbt_write_file (root, op->level_dat_path, TRUE, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_boolean (task, TRUE);
}

void
worlds_page_on_change_done (GObject *source, GAsyncResult *result,
                      gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY))
        {
          nuvashalauncher_worlds_page_reload (self);
          worlds_page_show_toast (self, error->message);
        }
      else if (error != NULL)
        nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                        GTK_WIDGET (self->toasts), error);
      return;
    }

  nuvashalauncher_worlds_page_reload (self);
}

static void
on_rename_world_response (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  RenameWorldData *d = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "rename") != 0 || !worlds_page_can_modify (d->page))
    {
      rename_world_data_free (d);
      return;
    }

  const char *new_name = gtk_editable_get_text (GTK_EDITABLE (d->entry));
  if (new_name != NULL && *new_name != '\0')
    {
      RenameWorldOp *op = g_new0 (RenameWorldOp, 1);

      op->level_dat_path = g_steal_pointer (&d->level_dat_path);
      op->new_name = g_strdup (new_name);
      if (d->page->instance != NULL)
        nuvashalauncher_instance_track_file_change (d->page->instance, TRUE);
      nuvashalauncher_task_scope_run_worker (
        nuvashalauncher_task_scope_new (d->page, NULL, worlds_page_on_change_done, NULL),
        rename_world_thread, op, (GDestroyNotify) rename_world_op_free);
    }
  rename_world_data_free (d);
}

void
worlds_page_rename_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !worlds_page_can_modify (self))
    return;

  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Rename world"), NULL));
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  GtkWidget *entry = gtk_entry_new ();
  gtk_editable_set_text (GTK_EDITABLE (entry), w->name);
  adw_alert_dialog_set_extra_child (alert, entry);
  adw_alert_dialog_add_responses (alert,
                                  "cancel", _("Cancel"),
                                  "rename", _("Rename"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (alert, "rename", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response (alert, "rename");
  adw_alert_dialog_set_close_response (alert, "cancel");

  RenameWorldData *d = g_new0 (RenameWorldData, 1);
  d->page = g_object_ref (self);
  d->level_dat_path = g_strdup (w->level_dat_path);
  d->entry = GTK_ENTRY (entry);

  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_rename_world_response, d);
}

static gboolean
copy_dir_recursive (const char *src, const char *dst, GError **error)
{
  if (g_mkdir (dst, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   "Could not create directory %s", dst);
      return FALSE;
    }

  g_autoptr (GDir) dir = g_dir_open (src, 0, error);
  if (dir == NULL)
    return FALSE;

  const char *name = NULL;
  while ((name = g_dir_read_name (dir)) != NULL)
    {
      if (g_strcmp0 (name, "session.lock") == 0)
        continue;
      g_autofree char *s = g_build_filename (src, name, NULL);
      g_autofree char *d = g_build_filename (dst, name, NULL);
      GStatBuf st;

      if (g_lstat (s, &st) != 0)
        {
          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                       "Could not inspect %s", s);
          return FALSE;
        }
      if (S_ISLNK (st.st_mode))
        continue;

      if (S_ISDIR (st.st_mode))
        {
          if (!copy_dir_recursive (s, d, error))
            return FALSE;
        }
      else if (S_ISREG (st.st_mode))
        {
          if (!nuvashalauncher_fs_try_clone_path (s, d, FALSE))
            {
              g_autoptr (GFile) gf_src = g_file_new_for_path (s);
              g_autoptr (GFile) gf_dst = g_file_new_for_path (d);
              if (!nuvashalauncher_fs_copy_file (gf_src, gf_dst, G_FILE_COPY_NONE, NULL, error))
                return FALSE;
            }
        }
    }
  return TRUE;
}

typedef struct
{
  char *src_path;
  char *dest_path;
  char *copy_title;
} DuplicateWorldOp;

static void
duplicate_world_op_free (DuplicateWorldOp *op)
{
  g_free (op->src_path);
  g_free (op->dest_path);
  g_free (op->copy_title);
  g_free (op);
}

static gboolean
prepare_world_copy (DuplicateWorldOp *op, const char *stage, GCancellable *cancel, GError **error)
{
  if (!copy_dir_recursive (op->src_path, stage, error) ||
      g_cancellable_set_error_if_cancelled (cancel, error))
    return FALSE;

  g_autofree char *level = g_build_filename (stage, NUVASHALAUNCHER_WORLD_LEVEL_FILE, NULL);
  g_autoptr (NuvashaLauncherNbtTag) root = nuvashalauncher_nbt_parse_file (level, error);
  if (root == NULL)
    return FALSE;
  NuvashaLauncherNbtTag *data = nuvashalauncher_nbt_compound_get (root, "Data");
  if (data == NULL || data->type != NUVASHALAUNCHER_NBT_COMPOUND)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Missing world data");
      return FALSE;
    }
  nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_string ("LevelName", op->copy_title));
  return nuvashalauncher_nbt_write_file (root, level, TRUE, error) &&
         !g_cancellable_set_error_if_cancelled (cancel, error) &&
         nuvashalauncher_fs_rename_new (stage, op->dest_path, error);
}

static void
duplicate_world_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable)
{
  DuplicateWorldOp *op = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *parent = g_path_get_dirname (op->dest_path);
  g_autofree char *tmp = g_build_filename (parent, ".world-XXXXXX", NULL);
  if (g_mkdtemp (tmp) == NULL)
    {
      g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (errno),
                               "Cannot create a temporary folder in %s", parent);
      return;
    }
  g_autofree char *stage = g_build_filename (tmp, "copy", NULL);
  prepare_world_copy (op, stage, cancellable, &error);
  nuvashalauncher_fs_remove_tree (tmp);
  if (g_file_test (tmp, G_FILE_TEST_EXISTS))
    {
      if (error)
        g_debug ("World copy failed: %s", error->message);
      g_clear_error (&error);
      g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY, _("Temporary files remain in “%s”."), tmp);
    }
  if (error != NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

void
worlds_page_duplicate_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !worlds_page_can_modify (self))
    return;

  g_autofree char *copy_base = g_strdup_printf ("%s Copy", w->folder_name);
  g_autofree char *dest_folder = nuvashalauncher_world_unique_folder (self->saves_dir, copy_base);
  DuplicateWorldOp *op = g_new0 (DuplicateWorldOp, 1);

  op->src_path = g_strdup (w->path);
  op->dest_path = g_build_filename (self->saves_dir, dest_folder, NULL);
  op->copy_title = g_strdup_printf ("%s (%s)", w->name, _("Copy"));

  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, TRUE);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, worlds_page_on_change_done, NULL),
    duplicate_world_thread, op, (GDestroyNotify) duplicate_world_op_free);
}

void
worlds_page_copy_seed (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !w->has_seed)
    return;

  g_autofree char *seed_str = g_strdup_printf ("%" G_GINT64_FORMAT, w->seed);
  GdkClipboard *clipboard = gtk_widget_get_clipboard (GTK_WIDGET (self));
  gdk_clipboard_set_text (clipboard, seed_str);
  worlds_page_show_toast (self, _("Seed copied to clipboard"));
}

typedef struct {
  NuvashaLauncherWorldsPage *page;
  char *world_path;
} DeleteWorldData;

static void
on_delete_world_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                      gpointer user_data)
{
  g_autoptr (NuvashaLauncherWorldsPage) self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);

  if (!nuvashalauncher_fs_remove_tree_finish (result, &error) && error != NULL)
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);
  nuvashalauncher_worlds_page_reload (self);
}

static void
delete_world_data_free (DeleteWorldData *d)
{
  if (d == NULL)
    return;
  g_clear_object (&d->page);
  g_free (d->world_path);
  g_free (d);
}

static void
on_delete_world_response (GObject      *source,
                          GAsyncResult *result,
                          gpointer      user_data)
{
  DeleteWorldData *d = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "delete") == 0 && d->world_path != NULL &&
      worlds_page_can_modify (d->page))
    {
      if (d->page->instance != NULL)
        nuvashalauncher_instance_track_file_change (d->page->instance, TRUE);
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_fs_remove_tree_async (d->world_path, on_delete_world_done,
                                              g_object_ref (d->page)),
        NULL);
    }
  delete_world_data_free (d);
}

void
worlds_page_delete_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !worlds_page_can_modify (self))
    return;

  g_autofree char *body = g_strdup_printf (_("Delete world “%s”? This cannot be undone."), w->name);
  AdwAlertDialog *alert = nuvashalauncher_ui_delete_dialog_new (_("Delete world"), body);

  DeleteWorldData *d = g_new0 (DeleteWorldData, 1);
  d->page = g_object_ref (self);
  d->world_path = g_strdup (w->path);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_delete_world_response, d);
}

