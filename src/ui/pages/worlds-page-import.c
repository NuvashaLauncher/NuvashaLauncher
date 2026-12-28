/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "worlds-page-private.h"
#include "minecraft/world-import.h"
#include "util/task.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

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

  if (!nuvashalauncher_world_import (op->zip_path, op->saves_dir, &error))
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

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, on_add_world_extracted, NULL),
    extract_world_thread, op, (GDestroyNotify) extract_world_op_free);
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

