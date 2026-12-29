/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "content-page-private.h"
#include "widgets/filter-entry.h"
#include "util/fs.h"
#include "util/i18n.h"
#include <unistd.h>

typedef struct {
  NuvashaLauncherContentPage *page;
  char *temporary;
  char *destination;
} FileImport;

static void
copy_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  FileImport *import = user_data;
  NuvashaLauncherContentPage *self = import->page;
  g_autoptr (GError) error = NULL;

  if (nuvashalauncher_fs_copy_finish (G_FILE (source), result, &error) &&
      content_page_can_edit (self) &&
      nuvashalauncher_fs_rename_new (import->temporary, import->destination, &error))
    rescan_installed (self);
  else
    {
      nuvashalauncher_fs_unlink (import->temporary, NULL);
      if (error != NULL)
        show_error (self, _("The file could not be installed"), error);
    }

  nuvashalauncher_instance_track_file_change (self->instance, FALSE);
  g_object_unref (self);
  g_free (import->temporary);
  g_free (import->destination);
  g_free (import);
}

static void
file_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherContentPage) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (gtk_widget_get_root (GTK_WIDGET (self)) == NULL)
    return;
  if (file == NULL)
    {
      if (!g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        show_error (self, _("Could not open file"), error);
      return;
    }
  if (!content_page_can_edit (self))
    return;

  g_autofree char *name = g_file_get_basename (file);
  const char *extension = nuvashalauncher_content_type_extension (self->type);
  if (name == NULL || !g_str_has_suffix (name, extension))
    {
      g_autofree char *message = g_strdup_printf (_("Choose a %s file."), extension);
      show_toast (self, message);
      return;
    }

  /* Only publish a complete file. A name collision must never replace an install. */
  char *temporary = NULL;
  int fd = -1;
  if (nuvashalauncher_content_ensure_folder (self->folder, &error))
    fd = nuvashalauncher_fs_open_temporary_file (self->folder, ".import-XXXXXX", &temporary, &error);
  if (fd < 0)
    {
      show_error (self, _("The file could not be installed"), error);
      return;
    }
  close (fd);

  FileImport *import = g_new0 (FileImport, 1);
  import->page = g_object_ref (self);
  import->temporary = temporary;
  import->destination = g_build_filename (self->folder, name, NULL);
  g_autoptr (GFile) target = g_file_new_for_path (temporary);
  nuvashalauncher_instance_track_file_change (self->instance, TRUE);
  nuvashalauncher_fs_copy_async (file, target, G_FILE_COPY_OVERWRITE, G_PRIORITY_DEFAULT,
                                 NULL, NULL, NULL, copy_finished, import);
}

static void
add_file (NuvashaLauncherContentPage *self)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  const char *extension = nuvashalauncher_content_type_extension (self->type);
  g_autofree char *pattern = g_strconcat ("*", extension, NULL);
  gtk_file_filter_add_pattern (filter, pattern);
  gtk_file_filter_set_name (filter, pattern);
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, filter);
  gtk_file_dialog_set_title (dialog, _("Add from File"));
  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_open (dialog, NULL, NULL, file_chosen, g_object_ref (self));
}

static void
bulk_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (NuvashaLauncherContentPage) self = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if ((g_strcmp0 (response, "enable") != 0 && g_strcmp0 (response, "disable") != 0) ||
      !content_page_can_edit (self))
    return;

  gboolean enable = g_strcmp0 (response, "enable") == 0;
  if (self->installed.files != g_object_get_data (source, "confirmed-files"))
    {
      show_toast (self, _("The mod list changed. Try again."));
      return;
    }
  for (guint i = 0; self->installed.files != NULL && i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      if (file->enabled != enable && !nuvashalauncher_content_page_toggle_file (self, file))
        break;
    }
  rescan_installed (self);
}

static void
confirm_bulk (NuvashaLauncherContentPage *self, gboolean enable)
{
  const char *id = enable ? "enable" : "disable";
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
    enable ? _("Enable all mods?") : _("Disable all mods?"), NULL));
  g_object_set_data_full (G_OBJECT (dialog), "confirmed-files",
                          g_ptr_array_ref (self->installed.files), (GDestroyNotify) g_ptr_array_unref);
  adw_alert_dialog_add_response (dialog, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (dialog, id, enable ? _("Enable All") : _("Disable All"));
  adw_alert_dialog_set_default_response (dialog, "cancel");
  adw_alert_dialog_set_close_response (dialog, "cancel");
  adw_alert_dialog_choose (dialog, GTK_WIDGET (self), NULL, bulk_chosen, g_object_ref (self));
}

static void
activate_action (GSimpleAction *action, GVariant *parameter G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  const char *name = g_action_get_name (G_ACTION (action));

  if (g_str_equal (name, "open-folder"))
    nuvashalauncher_content_page_on_open_folder_clicked (NULL, self);
  else if (g_str_equal (name, "refresh"))
    reload_installed (self);
  else if (g_str_equal (name, "update"))
    nuvashalauncher_content_page_on_update_all_clicked (NULL, self);
  else if (content_page_can_edit (self))
    {
      if (g_str_equal (name, "add"))
        add_file (self);
      else if (self->installed.files != NULL)
        confirm_bulk (self, g_str_equal (name, "enable"));
    }
}

static void
sync_actions (GtkWidget *popover G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherContentPage *self = user_data;
  gboolean any_enabled = FALSE, any_disabled = FALSE, can_update = FALSE;
  gboolean ready = !gtk_widget_get_visible (GTK_WIDGET (self->installed.loading));
  gboolean editable = ready && !self->install_model->updating && self->installed.update_run == NULL;

  for (guint i = 0; self->installed.files != NULL && i < self->installed.files->len; i++)
    {
      NuvashaLauncherContentFile *file = g_ptr_array_index (self->installed.files, i);
      if ((file->sha1 != NULL && *file->sha1 != '\0') ||
          (g_strcmp0 (file->provider, "CurseForge") == 0 &&
           file->project_id != NULL && *file->project_id != '\0' &&
           file->version_id != NULL && *file->version_id != '\0'))
        can_update = TRUE;
      if (file->enabled)
        any_enabled = TRUE;
      else
        any_disabled = TRUE;
    }

  GActionMap *map = G_ACTION_MAP (self->installed.actions);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "refresh")), ready);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "update")),
                               editable && can_update);
  g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "add")), editable);
  if (self->type == NUVASHALAUNCHER_CONTENT_MOD)
    {
      g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "enable")),
                                   editable && any_disabled);
      g_simple_action_set_enabled (G_SIMPLE_ACTION (g_action_map_lookup_action (map, "disable")),
                                   editable && any_enabled);
    }
}

void
nuvashalauncher_content_page_build_actions (NuvashaLauncherContentPage *self)
{
  const struct {
    const char *name;
    const char *label;
    guint section;
    gboolean mods_only;
  } actions[] = {
    { "add", _("Add from File…"), 0, FALSE },
    { "open-folder", _("Open Folder"), 0, FALSE },
    { "refresh", _("Refresh"), 0, FALSE },
    { "update", _("Check for Updates"), 1, FALSE },
    { "enable", _("Enable All"), 2, TRUE },
    { "disable", _("Disable All"), 2, TRUE },
  };
  g_autoptr (GMenu) menu = g_menu_new ();
  g_autoptr (GSimpleActionGroup) group = g_simple_action_group_new ();
  g_autoptr (GMenu) section = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (actions); i++)
    {
      if (actions[i].mods_only && self->type != NUVASHALAUNCHER_CONTENT_MOD)
        continue;
      if (i == 0 || actions[i].section != actions[i - 1].section)
        {
          g_clear_object (&section);
          section = g_menu_new ();
          g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
        }
      g_autoptr (GSimpleAction) action = g_simple_action_new (actions[i].name, NULL);
      g_signal_connect_object (action, "activate", G_CALLBACK (activate_action), self, 0);
      g_action_map_add_action (G_ACTION_MAP (group), G_ACTION (action));
      g_autofree char *id = g_strconcat ("installed.", actions[i].name, NULL);
      g_menu_append (section, actions[i].label, id);
    }
  GtkWidget *popover = gtk_popover_menu_new_from_model (G_MENU_MODEL (menu));
  self->installed.actions_popover = GTK_POPOVER (popover);
  self->installed.actions = group;
  gtk_widget_insert_action_group (popover, "installed", G_ACTION_GROUP (group));
  g_signal_connect_object (popover, "show", G_CALLBACK (sync_actions), self, 0);
  nuvashalauncher_filter_entry_set_popover (
    NUVASHALAUNCHER_FILTER_ENTRY (self->installed.search_bar),
    GTK_POPOVER (popover), _("Actions for installed content"));
}
