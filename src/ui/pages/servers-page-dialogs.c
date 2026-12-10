/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "servers-page-private.h"
#include "util/i18n.h"
#include "widgets/ui-feedback.h"

void
servers_page_join_server (NuvashaLauncherServersPage *self, guint index)
{
  if (self == NULL || self->launcher == NULL || index >= self->servers->len)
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


#define NUVASHALAUNCHER_TYPE_SERVER_DIALOG (nuvashalauncher_server_dialog_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherServerDialog, nuvashalauncher_server_dialog,
                      NUVASHALAUNCHER, SERVER_DIALOG, AdwDialog)

struct _NuvashaLauncherServerDialog
{
  AdwDialog parent_instance;

  GtkButton *cancel_button;
  GtkButton *save_button;
  AdwEntryRow *name_row;
  AdwEntryRow *ip_row;
  AdwComboRow *policy_row;

  NuvashaLauncherServersPage *page;
  gboolean is_edit;
  guint index;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherServerDialog, nuvashalauncher_server_dialog, ADW_TYPE_DIALOG)

static void
nuvashalauncher_server_dialog_dispose (GObject *object)
{
  NuvashaLauncherServerDialog *self = NUVASHALAUNCHER_SERVER_DIALOG (object);

  g_clear_object (&self->page);
  gtk_widget_dispose_template (GTK_WIDGET (object), NUVASHALAUNCHER_TYPE_SERVER_DIALOG);
  G_OBJECT_CLASS (nuvashalauncher_server_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_server_dialog_class_init (NuvashaLauncherServerDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = nuvashalauncher_server_dialog_dispose;

  gtk_widget_class_set_template_from_resource (
    widget_class, "/io/github/nuvashalauncher/nuvashalauncher/ui/server-dialog.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherServerDialog, cancel_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherServerDialog, save_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherServerDialog, name_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherServerDialog, ip_row);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherServerDialog, policy_row);
}

static void
nuvashalauncher_server_dialog_init (NuvashaLauncherServerDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  g_signal_connect_swapped (self->cancel_button, "clicked",
                            G_CALLBACK (adw_dialog_close), self);
}

static void
on_server_ip_changed (GObject *object G_GNUC_UNUSED,
                      GParamSpec *pspec G_GNUC_UNUSED,
                      gpointer user_data)
{
  NuvashaLauncherServerDialog *d = NUVASHALAUNCHER_SERVER_DIALOG (user_data);
  g_autofree char *ip = g_strdup (gtk_editable_get_text (GTK_EDITABLE (d->ip_row)));

  g_strstrip (ip);
  gtk_widget_set_sensitive (GTK_WIDGET (d->save_button), ip[0] != '\0');
}

static void
on_server_dialog_save (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherServerDialog *d = NUVASHALAUNCHER_SERVER_DIALOG (user_data);
  g_autofree char *name = g_strdup (gtk_editable_get_text (GTK_EDITABLE (d->name_row)));
  g_autofree char *ip = g_strdup (gtk_editable_get_text (GTK_EDITABLE (d->ip_row)));
  guint policy_idx = adw_combo_row_get_selected (d->policy_row);
  /* Minecraft servers.dat encoding: Ask = omit acceptTextures, Always = 1, Never = 0. */
  gboolean has_policy = (policy_idx == 1 || policy_idx == 2);
  gint8 policy = (policy_idx == 1) ? 1 : 0;

  g_strstrip (name);
  g_strstrip (ip);

  if (d->page != NULL && d->page->servers != NULL && ip[0] != '\0')
    {
      if (d->is_edit)
        {
          if (d->index < d->page->servers->len)
            {
              ServerEntry *s = g_ptr_array_index (d->page->servers, d->index);
              gboolean ip_changed = g_strcmp0 (s->ip, ip) != 0;
              g_free (s->name);
              s->name = g_strdup (name[0] != '\0' ? name : ip);
              g_free (s->ip);
              s->ip = g_strdup (ip);
              s->accept_textures = policy;
              s->has_accept_textures = has_policy;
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
          s->name = g_strdup (name[0] != '\0' ? name : ip);
          s->ip = g_strdup (ip);
          s->accept_textures = policy;
          s->has_accept_textures = has_policy;
          s->players_online = -1;
          s->players_max = -1;
          s->ping_ms = -1;
          servers_page_entry_refresh_search_key (s);
          g_ptr_array_add (d->page->servers, s);
        }

      servers_page_persist_and_reload (d->page);
    }

  adw_dialog_close (ADW_DIALOG (d));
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

  NuvashaLauncherServerDialog *d = g_object_new (NUVASHALAUNCHER_TYPE_SERVER_DIALOG, NULL);

  d->page = g_object_ref (self);
  d->is_edit = is_edit;
  d->index = index;

  adw_dialog_set_title (ADW_DIALOG (d), is_edit ? _("Edit server") : _("Add server"));
  gtk_editable_set_text (GTK_EDITABLE (d->name_row),
                         existing != NULL && existing->name != NULL ? existing->name : "");
  gtk_editable_set_text (GTK_EDITABLE (d->ip_row),
                         existing != NULL && existing->ip != NULL ? existing->ip : "");

  const char *policies[] = {
    _("Ask to download"),
    _("Always download"),
    _("Never download"),
    NULL
  };
  g_autoptr (GtkStringList) model = gtk_string_list_new (policies);
  adw_combo_row_set_model (d->policy_row, G_LIST_MODEL (model));

  guint sel = 0;
  if (existing != NULL && existing->has_accept_textures)
    sel = existing->accept_textures == 1 ? 1 : 2;
  adw_combo_row_set_selected (d->policy_row, sel);

  g_signal_connect (d->ip_row, "notify::text", G_CALLBACK (on_server_ip_changed), d);
  on_server_ip_changed (NULL, NULL, d);
  g_signal_connect (d->save_button, "clicked", G_CALLBACK (on_server_dialog_save), d);
  adw_dialog_present (ADW_DIALOG (d), GTK_WIDGET (self));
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
servers_page_delete_server (NuvashaLauncherServersPage *self, guint index)
{
  if (self == NULL || index >= self->servers->len)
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
