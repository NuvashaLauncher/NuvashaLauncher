/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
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
  GPtrArray *folders;
  GArray *selected;
} ExtractWorldOp;

static void
extract_world_op_free (ExtractWorldOp *op)
{
  g_free (op->zip_path);
  g_free (op->saves_dir);
  g_clear_pointer (&op->folders, g_ptr_array_unref);
  g_array_unref (op->selected);
  g_free (op);
}

static void
scan_worlds (GTask *task, gpointer source G_GNUC_UNUSED,
             gpointer data, GCancellable *cancel G_GNUC_UNUSED)
{
  ExtractWorldOp *op = data;
  g_autoptr (GError) error = NULL;
  op->folders = nuvashalauncher_world_folders (op->zip_path, &error);
  if (op->folders == NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
extract_world_thread (GTask *task, gpointer source G_GNUC_UNUSED,
                      gpointer data, GCancellable *cancel)
{
  ExtractWorldOp *op = data;
  g_autoptr (GString) report = g_string_new (NULL);
  for (guint i = 0; i < op->selected->len; i++)
    {
      if (g_cancellable_is_cancelled (cancel))
        break;
      guint index = g_array_index (op->selected, guint, i);
      g_autoptr (GError) error = NULL;
      const char *folder = g_ptr_array_index (op->folders, index);
      gboolean ok = nuvashalauncher_world_import_folder (op->zip_path, op->saves_dir,
                                                         op->folders, index, &error);
      if (!ok && error)
        g_debug ("Could not import world: %s", error->message);
      g_string_append_printf (report, "%s — %s\n", *folder ? folder : _("Archive Root"),
                              ok ? _("Imported") : nuvashalauncher_error_message (error));
    }
  g_task_return_pointer (task, g_string_free (g_steal_pointer (&report), FALSE), g_free);
}

static void
worlds_imported (GObject *source, GAsyncResult *result, gpointer data G_GNUC_UNUSED)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  g_autofree char *report = g_task_propagate_pointer (G_TASK (result), NULL);
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  nuvashalauncher_worlds_page_reload (self);
  if (!report || !gtk_widget_get_root (GTK_WIDGET (self)))
    return;
  g_strchomp (report);
  if (!strchr (report, '\n') && g_utf8_strlen (report, -1) < 65)
    worlds_page_show_toast (self, report);
  else
    {
      AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("World Import Results"), report));
      adw_alert_dialog_add_response (dialog, "close", _("Close"));
      adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
    }
}

static void
import_selected (NuvashaLauncherWorldsPage *self, ExtractWorldOp *op)
{
  if (!worlds_page_can_modify (self) || op->selected->len == 0)
    {
      extract_world_op_free (op);
      return;
    }
  if (self->instance != NULL)
    nuvashalauncher_instance_track_file_change (self->instance, TRUE);
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, worlds_imported, NULL),
    extract_world_thread, op, (GDestroyNotify) extract_world_op_free);
}

static void
update_import_response (GtkCheckButton *button G_GNUC_UNUSED, AdwAlertDialog *dialog)
{
  GtkWidget *box = g_object_get_data (G_OBJECT (dialog), "choices");
  gboolean selected = FALSE;
  for (GtkWidget *row = gtk_widget_get_first_child (box); row; row = gtk_widget_get_next_sibling (row))
    selected |= gtk_check_button_get_active (GTK_CHECK_BUTTON (row));
  adw_alert_dialog_set_response_enabled (dialog, "import", selected);
}

static void
on_worlds_chosen (AdwAlertDialog *dialog, const char *response, NuvashaLauncherWorldsPage *self)
{
  if (!g_str_equal (response, "import"))
    return;
  ExtractWorldOp *op = g_object_steal_data (G_OBJECT (dialog), "worlds");
  GtkWidget *box = g_object_get_data (G_OBJECT (dialog), "choices");
  guint i = 0;
  for (GtkWidget *row = gtk_widget_get_first_child (box); row;
       row = gtk_widget_get_next_sibling (row), i++)
    if (gtk_check_button_get_active (GTK_CHECK_BUTTON (row)))
      g_array_append_val (op->selected, i);
  import_selected (self, op);
}

static void
worlds_scanned (GObject *source, GAsyncResult *result, gpointer data)
{
  NuvashaLauncherWorldsPage *self = NUVASHALAUNCHER_WORLDS_PAGE (source);
  ExtractWorldOp *op = data;
  g_autoptr (GError) error = NULL;
  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      nuvashalauncher_ui_error_toast (GTK_WIDGET (self), GTK_WIDGET (self->toasts), error);
      extract_world_op_free (op);
      return;
    }
  if (op->folders->len == 1)
    {
      guint index = 0;
      g_array_append_val (op->selected, index);
      import_selected (self, op);
      return;
    }
  AdwAlertDialog *dialog = nuvashalauncher_ui_action_dialog (
    _("Import Worlds"), _("Choose the worlds to import."), "import", _("Import"), ADW_RESPONSE_SUGGESTED);
  GtkBox *box = nuvashalauncher_ui_file_choices (dialog);
  for (guint i = 0; i < op->folders->len; i++)
    {
      const char *path = g_ptr_array_index (op->folders, i);
      g_autofree char *name = g_path_get_basename (*path ? path : op->zip_path);
      g_autofree char *label = g_strdup_printf ("%s — %s", name, *path ? path : _("Archive Root"));
      GtkCheckButton *button = nuvashalauncher_ui_add_file_choice (box, label);
      g_signal_connect_object (button, "toggled", G_CALLBACK (update_import_response), dialog, 0);
    }
  g_object_set_data_full (G_OBJECT (dialog), "worlds", op, (GDestroyNotify) extract_world_op_free);
  g_object_set_data (G_OBJECT (dialog), "choices", box);
  adw_alert_dialog_set_response_enabled (dialog, "import", FALSE);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_worlds_chosen), self, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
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
  if (self->saves_dir == NULL || !worlds_page_can_modify (self))
    return;

  char *path = g_file_get_path (file);
  if (path == NULL)
    return;

  ExtractWorldOp *op = g_new0 (ExtractWorldOp, 1);

  op->zip_path = path;
  op->saves_dir = g_strdup (self->saves_dir);

  op->selected = g_array_new (FALSE, FALSE, sizeof (guint));
  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, worlds_scanned, op), scan_worlds, op, NULL);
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

