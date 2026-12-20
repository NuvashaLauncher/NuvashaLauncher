/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _GNU_SOURCE

#include "worlds-page-private.h"
#include "dialogs/dialogs.h"
#include "util/fs.h"
#include "util/i18n.h"
#include "minecraft/nbt.h"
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
  char *world_path;
  char *level_dat_path;
  GtkEntry *entry;
} RenameWorldData;

static void
rename_world_data_free (RenameWorldData *d)
{
  if (d == NULL)
    return;
  g_clear_object (&d->page);
  g_free (d->world_path);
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

static void
on_rename_world_done (GObject *source, GAsyncResult *result,
                      gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      if (error != NULL)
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
      g_autoptr (GTask) task = NULL;

      op->level_dat_path = g_steal_pointer (&d->level_dat_path);
      op->new_name = g_strdup (new_name);
      task = g_task_new (d->page, NULL, on_rename_world_done, NULL);
      g_task_set_task_data (task, op, (GDestroyNotify) rename_world_op_free);
      if (d->page->instance != NULL)
        nuvashalauncher_instance_track_file_change (d->page->instance, TRUE);
      g_task_run_in_thread (task, rename_world_thread);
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
  d->world_path = g_strdup (w->path);
  d->level_dat_path = g_strdup (w->level_dat_path);
  d->entry = GTK_ENTRY (entry);

  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_rename_world_response, d);
}

static gboolean
copy_dir_recursive (const char *src, const char *dst, GError **error)
{
  if (g_mkdir_with_parents (dst, 0755) != 0)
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

      if (g_lstat (s, &st) != 0 || S_ISLNK (st.st_mode))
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
              if (!g_file_copy (gf_src, gf_dst, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, error))
                return FALSE;
            }
        }
    }
  return TRUE;
}

char *
worlds_page_unique_folder_in (const char *parent, const char *base_name)
{
  g_autofree char *candidate = g_build_filename (parent, base_name, NULL);
  if (!g_file_test (candidate, G_FILE_TEST_EXISTS))
    return g_strdup (base_name);

  for (int i = 1; i < 1000; i++)
    {
      g_autofree char *name = g_strdup_printf ("%s (%d)", base_name, i);
      g_autofree char *path = g_build_filename (parent, name, NULL);
      if (!g_file_test (path, G_FILE_TEST_EXISTS))
        return g_steal_pointer (&name);
    }
  return g_strdup_printf ("%s_%ld", base_name, (long) g_get_real_time ());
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

static void
duplicate_world_thread (GTask *task, gpointer source_object G_GNUC_UNUSED,
                        gpointer task_data, GCancellable *cancellable G_GNUC_UNUSED)
{
  DuplicateWorldOp *op = task_data;
  g_autoptr (GError) error = NULL;

  if (!copy_dir_recursive (op->src_path, op->dest_path, &error))
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_autofree char *dest_level = g_build_filename (op->dest_path, "level.dat", NULL);
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_parse_file (dest_level, NULL);
  NuvashaLauncherNbtTag *data =
    root != NULL ? nuvashalauncher_nbt_compound_get (root, "Data") : NULL;
  if (data != NULL)
    {
      nuvashalauncher_nbt_compound_set (
        data, nuvashalauncher_nbt_new_string ("LevelName", op->copy_title));
      nuvashalauncher_nbt_write_file (root, dest_level, TRUE, NULL);
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_duplicate_world_done (GObject *source, GAsyncResult *result,
                         gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);
      return;
    }

  nuvashalauncher_worlds_page_reload (self);
}

void
worlds_page_duplicate_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !worlds_page_can_modify (self))
    return;

  g_autofree char *copy_base = g_strdup_printf ("%s Copy", w->folder_name);
  g_autofree char *dest_folder = worlds_page_unique_folder_in (self->saves_dir, copy_base);
  DuplicateWorldOp *op = g_new0 (DuplicateWorldOp, 1);
  g_autoptr (GTask) task = NULL;

  op->src_path = g_strdup (w->path);
  op->dest_path = g_build_filename (self->saves_dir, dest_folder, NULL);
  op->copy_title = g_strdup_printf ("%s (%s)", w->name, _("Copy"));

  task = g_task_new (self, NULL, on_duplicate_world_done, NULL);
  g_task_set_task_data (task, op, (GDestroyNotify) duplicate_world_op_free);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, TRUE);
  g_task_run_in_thread (task, duplicate_world_thread);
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
delete_world_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable G_GNUC_UNUSED)
{
  const char *world_path = task_data;

  nuvashalauncher_fs_remove_tree (world_path);
  g_task_return_boolean (task, TRUE);
}

static void
on_delete_world_done (GObject *source, GAsyncResult *result,
                      gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);

  g_task_propagate_boolean (G_TASK (result), NULL);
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
      g_autoptr (GTask) task =
        g_task_new (d->page, NULL, on_delete_world_done, NULL);

      g_task_set_task_data (task, g_steal_pointer (&d->world_path), g_free);
      if (d->page->instance != NULL)
        nuvashalauncher_instance_track_file_change (d->page->instance, TRUE);
      g_task_run_in_thread (task, delete_world_thread);
    }
  delete_world_data_free (d);
}

void
worlds_page_delete_world (NuvashaLauncherWorldsPage *self, WorldEntry *w)
{
  if (self == NULL || w == NULL || !worlds_page_can_modify (self))
    return;

  g_autofree char *body = g_strdup_printf (_("Delete world “%s”? This cannot be undone."), w->name);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Delete world"), body));
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert,
                                  "cancel", _("Cancel"),
                                  "delete", _("Delete"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (alert, "delete", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");

  DeleteWorldData *d = g_new0 (DeleteWorldData, 1);
  d->page = g_object_ref (self);
  d->world_path = g_strdup (w->path);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_delete_world_response, d);
}


static void
on_open_folder_finished (GObject      *source,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  g_autoptr (NuvashaLauncherWorldsPage) self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                    GTK_WIDGET (self->toasts), error);
}

void
worlds_page_on_open_folder_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (user_data);
  g_autoptr (GError) error = NULL;

  if (self->saves_dir == NULL)
    return;

  if (!nuvashalauncher_fs_make_directory (self->saves_dir, 0755, &error))
    {
      nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                      GTK_WIDGET (self->toasts), error);
      return;
    }

  g_autoptr (GFile) file = g_file_new_for_path (self->saves_dir);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_file_launcher_launch (launcher,
                            GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                            NULL, on_open_folder_finished,
                            g_object_ref (self));
}

