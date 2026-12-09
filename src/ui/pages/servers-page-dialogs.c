/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "servers-page-private.h"
#include "i18n.h"
#include "ui-feedback.h"

void
servers_page_on_join_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "nuvashalauncher-idx"));

  if (self->launcher == NULL || index >= self->servers->len)
    return;

  ServerEntry *s = g_ptr_array_index (self->servers, index);
  if (s->ip == NULL || *s->ip == '\0')
    return;

  if (nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (self->launcher)))
    {
      if (g_strcmp0 (nuvashalauncher_launcher_get_quick_play_server (self->launcher),
                     s->ip) == 0)
        nuvashalauncher_ui_confirm_stop (GTK_WIDGET (self), self->launcher);
      return;
    }

  nuvashalauncher_launcher_set_quick_play (self->launcher, NULL, s->ip);
  nuvashalauncher_launcher_start (self->launcher);
}


typedef struct {
  NuvashaLauncherServersPage *page;
  gboolean is_edit;
  guint index;
  AdwEntryRow *name_row;
  AdwEntryRow *ip_row;
  AdwComboRow *policy_row;
  AdwDialog *dialog;
} ServerDialogData;

static void
server_dialog_data_free (ServerDialogData *d)
{
  if (d == NULL)
    return;
  g_clear_object (&d->page);
  g_free (d);
}

static void
on_server_dialog_save (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  ServerDialogData *d = user_data;
  const char *name = gtk_editable_get_text (GTK_EDITABLE (d->name_row));
  const char *ip = gtk_editable_get_text (GTK_EDITABLE (d->ip_row));
  guint policy_idx = adw_combo_row_get_selected (d->policy_row);
  gint8 policy = policy_idx == 1 ? 1 : (policy_idx == 2 ? 2 : 0);

  if (d->page != NULL && d->page->servers != NULL && ip != NULL && *ip != '\0')
    {
      if (d->is_edit)
        {
          if (d->index < d->page->servers->len)
            {
              ServerEntry *s = g_ptr_array_index (d->page->servers, d->index);
              gboolean ip_changed = g_strcmp0 (s->ip, ip) != 0;
              g_free (s->name);
              s->name = g_strdup (name != NULL && *name != '\0' ? name : ip);
              g_free (s->ip);
              s->ip = g_strdup (ip);
              s->accept_textures = policy;
              s->has_accept_textures = TRUE;
              if (ip_changed)
                {
                  s->ping_done = FALSE;
                  s->ping_in_flight = FALSE;
                  s->online = FALSE;
                  s->players_online = -1;
                  s->players_max = -1;
                  s->ping_ms = -1;
                }
              servers_page_entry_refresh_search_key (s);
            }
        }
      else
        {
          ServerEntry *s = g_new0 (ServerEntry, 1);
          s->name = g_strdup (name != NULL && *name != '\0' ? name : ip);
          s->ip = g_strdup (ip);
          s->accept_textures = policy;
          s->has_accept_textures = TRUE;
          s->players_online = -1;
          s->players_max = -1;
          s->ping_ms = -1;
          servers_page_entry_refresh_search_key (s);
          g_ptr_array_add (d->page->servers, s);
        }

      servers_page_persist_and_reload (d->page);
    }

  adw_dialog_close (d->dialog);
}

static void
on_server_dialog_closed (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  ServerDialogData *d = user_data;
  server_dialog_data_free (d);
}

void
servers_page_present_dialog (NuvashaLauncherServersPage *self,
                       gboolean is_edit,
                       guint index)
{
  ServerEntry *existing =
    (is_edit && index < self->servers->len)
      ? g_ptr_array_index (self->servers, index)
      : NULL;

  AdwDialog *dialog = adw_dialog_new ();
  adw_dialog_set_title (dialog, is_edit ? _("Edit server") : _("Add server"));
  adw_dialog_set_content_width (dialog, 440);
  adw_dialog_set_follows_content_size (dialog, TRUE);

  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *header = ADW_HEADER_BAR (adw_header_bar_new ());
  adw_header_bar_set_show_start_title_buttons (header, FALSE);
  adw_header_bar_set_show_end_title_buttons (header, FALSE);

  GtkWidget *cancel_btn = gtk_button_new_with_label (_("Cancel"));
  g_signal_connect_swapped (cancel_btn, "clicked", G_CALLBACK (adw_dialog_close), dialog);
  adw_header_bar_pack_start (header, cancel_btn);

  GtkWidget *save_btn = gtk_button_new_with_label (_("Save"));
  gtk_widget_add_css_class (save_btn, "suggested-action");
  adw_header_bar_pack_end (header, save_btn);

  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  AdwPreferencesGroup *form = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  AdwEntryRow *name_row = ADW_ENTRY_ROW (adw_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (name_row), _("Name"));
  gtk_editable_set_text (GTK_EDITABLE (name_row),
                         existing != NULL && existing->name != NULL ? existing->name : "");

  AdwEntryRow *ip_row = ADW_ENTRY_ROW (adw_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ip_row), _("Address"));
  gtk_editable_set_text (GTK_EDITABLE (ip_row),
                         existing != NULL && existing->ip != NULL ? existing->ip : "");

  const char *policies[] = {
    _("Ask to download"),
    _("Always download"),
    _("Never download"),
    NULL
  };
  GtkStringList *model = gtk_string_list_new (policies);
  AdwComboRow *policy_row = ADW_COMBO_ROW (adw_combo_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (policy_row), _("Resource packs"));
  adw_combo_row_set_model (policy_row, G_LIST_MODEL (model));
  g_object_unref (model);

  guint sel = 0;
  if (existing != NULL && existing->has_accept_textures)
    sel = existing->accept_textures == 1 ? 1 : (existing->accept_textures == 2 ? 2 : 0);
  adw_combo_row_set_selected (policy_row, sel);

  adw_preferences_group_add (form, GTK_WIDGET (name_row));
  adw_preferences_group_add (form, GTK_WIDGET (ip_row));
  adw_preferences_group_add (form, GTK_WIDGET (policy_row));
  adw_preferences_page_add (page, form);

  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (page));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
  adw_dialog_set_default_widget (dialog, save_btn);

  ServerDialogData *d = g_new0 (ServerDialogData, 1);
  d->page = g_object_ref (self);
  d->is_edit = is_edit;
  d->index = index;
  d->name_row = name_row;
  d->ip_row = ip_row;
  d->policy_row = policy_row;
  d->dialog = dialog;

  g_signal_connect (save_btn, "clicked", G_CALLBACK (on_server_dialog_save), d);
  g_signal_connect (dialog, "closed", G_CALLBACK (on_server_dialog_closed), d);

  adw_dialog_present (dialog, GTK_WIDGET (self));
}

void
servers_page_on_edit_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);
  GtkWidget *popover = g_object_get_data (G_OBJECT (button), "nuvashalauncher-popover");
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "nuvashalauncher-idx"));

  if (popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (popover));
  servers_page_present_dialog (self, TRUE, index);
}

typedef struct {
  NuvashaLauncherServersPage *page;
  guint index;
} DeleteServerData;

static void
delete_server_data_free (DeleteServerData *d)
{
  if (d == NULL)
    return;
  g_clear_object (&d->page);
  g_free (d);
}

static void
on_delete_server_response (GObject      *source,
                           GAsyncResult *result,
                           gpointer      user_data)
{
  DeleteServerData *d = user_data;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (g_strcmp0 (response, "delete") == 0 && d->page != NULL &&
      d->page->servers != NULL && d->index < d->page->servers->len)
    {
      servers_page_clear_items (d->page);
      g_ptr_array_remove_index (d->page->servers, d->index);
      servers_page_persist_and_reload (d->page);
    }
  delete_server_data_free (d);
}

void
servers_page_on_delete_clicked (GtkButton *button, gpointer user_data)
{
  NuvashaLauncherServersPage *self = NUVASHALAUNCHER_SERVERS_PAGE (user_data);
  GtkWidget *popover = g_object_get_data (G_OBJECT (button), "nuvashalauncher-popover");
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (button), "nuvashalauncher-idx"));

  if (popover != NULL)
    gtk_popover_popdown (GTK_POPOVER (popover));
  if (index >= self->servers->len)
    return;

  ServerEntry *s = g_ptr_array_index (self->servers, index);
  g_autofree char *body =
    g_strdup_printf (_("Remove server “%s”?"), s->name != NULL ? s->name : s->ip);
  AdwAlertDialog *alert = ADW_ALERT_DIALOG (
    adw_alert_dialog_new (_("Remove server"), body));
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_responses (alert,
                                  "cancel", _("Cancel"),
                                  "delete", _("Delete"),
                                  NULL);
  adw_alert_dialog_set_response_appearance (alert, "delete", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");

  DeleteServerData *d = g_new0 (DeleteServerData, 1);
  d->page = g_object_ref (self);
  d->index = index;
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL,
                           on_delete_server_response, d);
}
