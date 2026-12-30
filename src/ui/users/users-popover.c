/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "users-popover.h"
#include "accounts/auth-microsoft.h"
#include "util/i18n.h"

#include "dialogs/offline-account-dialog.h"
#include "dialogs/sign-in-dialog.h"
#include "skin-view.h"
#include "util/fs.h"
#include "widgets/ui-feedback.h"
#include "users-popover-private.h"

#include <libsoup/soup.h>

/* The header button shows the active account's head (and name when wide). */
#define HEADER_AVATAR_SIZE 18

G_DEFINE_FINAL_TYPE (NuvashaLauncherUsersPopover, nuvashalauncher_users_popover, GTK_TYPE_POPOVER)

/* Update the header button for the active account. */
static void
update_the_button (NuvashaLauncherUsersPopover *self)
{
  const NuvashaLauncherAccount *active =
    self->accounts != NULL ? nuvashalauncher_accounts_get_active (self->accounts) : NULL;

  gtk_widget_set_tooltip_text (GTK_WIDGET (self), NULL);
  if (active != NULL && active->name != NULL && *active->name != '\0')
    {
      nuvashalauncher_users_show_account_head (self, self->avatar_image, active);
      gtk_label_set_text (self->name_label, active->name);
      gtk_widget_set_visible (GTK_WIDGET (self->name_label), !self->compact);
    }
  else
    {
      g_object_set_data (G_OBJECT (self->avatar_image), "nuvashalauncher-avatar-url", NULL);
      nuvashalauncher_users_set_avatar_icon (GTK_IMAGE (self->avatar_image));
      gtk_label_set_text (self->name_label, "");
      gtk_widget_set_visible (GTK_WIDGET (self->name_label), FALSE);
    }
}

/* ------------------------------------------------------ *
 * One account
 * ------------------------------------------------------ */

static void
show_error (NuvashaLauncherUsersPopover *self, const GError *error)
{
  nuvashalauncher_ui_error_label (self->error_label, error);
  nuvashalauncher_ui_show_error (GTK_WIDGET (self), _("Error"), error);
}

#define NUVASHALAUNCHER_TYPE_ACCOUNT_ROW (nuvashalauncher_account_row_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherAccountRow, nuvashalauncher_account_row,
                      NUVASHALAUNCHER, ACCOUNT_ROW, AdwActionRow)

struct _NuvashaLauncherAccountRow
{
  AdwActionRow parent_instance;

  NuvashaLauncherUsersPopover *popover; /* borrowed while row is in popover */
  GtkImage *image;
  char *account_id;
  char *account_name;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherAccountRow, nuvashalauncher_account_row, ADW_TYPE_ACTION_ROW)

static void
nuvashalauncher_account_row_finalize (GObject *object)
{
  NuvashaLauncherAccountRow *self = NUVASHALAUNCHER_ACCOUNT_ROW (object);

  g_clear_pointer (&self->account_id, g_free);
  g_clear_pointer (&self->account_name, g_free);
  G_OBJECT_CLASS (nuvashalauncher_account_row_parent_class)->finalize (object);
}

static void
nuvashalauncher_account_row_class_init (NuvashaLauncherAccountRowClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = nuvashalauncher_account_row_finalize;
}

static void
nuvashalauncher_account_row_init (NuvashaLauncherAccountRow *self G_GNUC_UNUSED)
{
}

typedef struct
{
  NuvashaLauncherUsersPopover *popover;
  char *account_id;
  guint selection;
} AccountRequest;

static void
account_request_free (AccountRequest *req)
{
  if (req == NULL)
    return;
  g_clear_object (&req->popover);
  g_free (req->account_id);
  g_free (req);
}

static void on_account_added (AdwDialog *dialog, NuvashaLauncherAccount *account,
                              gpointer user_data);

static void
open_microsoft_sign_in (NuvashaLauncherUsersPopover *self, gboolean switching_account)
{
  NuvashaLauncherSignInDialog *dialog = nuvashalauncher_sign_in_dialog_new ();

  g_signal_connect_object (dialog, "signed-in", G_CALLBACK (on_account_added),
                           self, 0);
  if (switching_account)
    g_signal_connect_object (dialog, "closed", G_CALLBACK (gtk_popover_popup),
                             self, G_CONNECT_SWAPPED);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
  gtk_popover_popdown (GTK_POPOVER (self));
}

static void
open_skin_menu_for_account (NuvashaLauncherUsersPopover *self, const char *id,
                            GtkImage *image)
{
  NuvashaLauncherAccount *account = nuvashalauncher_accounts_find (self->accounts, id);
  AdwDialog *dialog;

  if (account == NULL || image == NULL)
    return;
  gtk_popover_popdown (GTK_POPOVER (self));
  dialog = nuvashalauncher_users_skin_menu_new (self, image, account);
  gtk_widget_set_focusable (GTK_WIDGET (dialog), TRUE);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
  gtk_widget_grab_focus (GTK_WIDGET (dialog));
}

static void
on_skin_menu_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherAccountRow *row = NUVASHALAUNCHER_ACCOUNT_ROW (user_data);

  if (row->popover != NULL)
    open_skin_menu_for_account (row->popover, row->account_id, row->image);
}

static void
on_account_selection_refreshed (GObject *source,
                                GAsyncResult *result,
                                gpointer user_data)
{
  AccountRequest *req = user_data;
  NuvashaLauncherUsersPopover *self = req->popover;
  g_autoptr (GError) error = NULL;
  gboolean refreshed = nuvashalauncher_accounts_refresh_finish (
    NUVASHALAUNCHER_ACCOUNTS (source), result, &error);

  if (req->selection == self->account_selection && gtk_widget_get_root (GTK_WIDGET (self)) != NULL)
    {
      if (refreshed)
        {
          if (!nuvashalauncher_accounts_set_active (self->accounts, req->account_id, &error))
            show_error (self, error);
        }
      else if (g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_REAUTH) ||
               g_error_matches (error, NUVASHALAUNCHER_AUTH_ERROR, NUVASHALAUNCHER_AUTH_ERROR_DECLINED))
        {
          if (gtk_widget_get_visible (GTK_WIDGET (self)))
            open_microsoft_sign_in (self, TRUE);
        }
      else
        show_error (self, error);
    }

  account_request_free (req);
}

static void
on_row_activated (AdwActionRow *action_row, gpointer user_data G_GNUC_UNUSED)
{
  NuvashaLauncherAccountRow *row = NUVASHALAUNCHER_ACCOUNT_ROW (action_row);
  NuvashaLauncherUsersPopover *self = row->popover;
  g_autoptr (GError) error = NULL;
  if (self == NULL || self->accounts == NULL)
    return;
  NuvashaLauncherAccount *account = nuvashalauncher_accounts_find (self->accounts, row->account_id);
  self->account_selection++;

  if (account != NULL && !nuvashalauncher_account_token_is_valid (account, g_get_real_time () / G_USEC_PER_SEC))
    {
      AccountRequest *req = g_new0 (AccountRequest, 1);
      req->popover = g_object_ref (self);
      req->account_id = g_strdup (row->account_id);
      req->selection = self->account_selection;
      nuvashalauncher_accounts_refresh_async (self->accounts, req->account_id, NULL,
                                             on_account_selection_refreshed, req);
      return;
    }

  if (row->account_id != NULL &&
      !nuvashalauncher_accounts_set_active (self->accounts, row->account_id, &error))
    show_error (self, error);
}

static void
on_remove_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  AccountRequest *req = user_data;
  NuvashaLauncherUsersPopover *self = req->popover;
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (self != NULL && self->accounts != NULL && req->account_id != NULL &&
      g_strcmp0 (response, "remove") == 0)
    {
      g_autoptr (GError) error = NULL;

      if (!nuvashalauncher_accounts_remove (self->accounts, req->account_id, &error))
        show_error (self, error);
    }

  account_request_free (req);
}

/* Removing an account throws away its saved sign-in for good, so it is
 * asked for first. */
static void
on_remove_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherAccountRow *row = NUVASHALAUNCHER_ACCOUNT_ROW (user_data);
  NuvashaLauncherUsersPopover *self = row->popover;
  g_autofree char *heading = NULL;
  AdwAlertDialog *alert = NULL;
  AccountRequest *req = NULL;

  if (self == NULL || row->account_id == NULL)
    return;

  /* Move focus away from the popover before showing the confirmation. */
  gtk_popover_popdown (GTK_POPOVER (self));

  heading = g_strdup_printf (
    _("Remove %s?"),
    row->account_name != NULL && *row->account_name != '\0'
      ? row->account_name
      : _("this account"));

  alert = nuvashalauncher_ui_action_dialog (
    heading, _("Nuvasha Launcher will remove this account and its saved sign-in "
                 "details. Your game files will stay on this device."),
    "remove", _("Remove"), ADW_RESPONSE_DESTRUCTIVE);
  req = g_new0 (AccountRequest, 1);
  req->popover = g_object_ref (self);
  req->account_id = g_strdup (row->account_id);
  adw_alert_dialog_choose (alert, GTK_WIDGET (self), NULL, on_remove_chosen, req);
}

/* One account as a row of the list. The account that is active carries a
 * check mark, the skin button opens skin settings, and the trash button takes
 * an account out. Expired Microsoft accounts hide the skin button. */
static void
append_account_row (NuvashaLauncherUsersPopover *self, const NuvashaLauncherAccount *account)
{
  gboolean is_active =
    g_str_equal (nuvashalauncher_accounts_get_active_id (self->accounts) != NULL
                   ? nuvashalauncher_accounts_get_active_id (self->accounts)
                   : "",
                 account->id);
  gboolean needs_sign_in = nuvashalauncher_account_needs_sign_in (account, g_get_real_time () / G_USEC_PER_SEC);

  NuvashaLauncherAccountRow *row = g_object_new (NUVASHALAUNCHER_TYPE_ACCOUNT_ROW, NULL);
  GtkImage *image = GTK_IMAGE (gtk_image_new ());
  GtkButton *skin = NULL;
  GtkButton *remove = GTK_BUTTON (gtk_button_new_from_icon_name ("edit-delete-symbolic"));
  g_autofree char *tooltip = NULL;

  row->popover = self;
  row->image = image;
  row->account_id = g_strdup (account->id);
  row->account_name = g_strdup (account->name);

  /* The name and the kind are plain text: an account name may hold an
     "&". Owned by the row, which is itself the clickable target. */
  adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), account->name);

  adw_action_row_set_subtitle (ADW_ACTION_ROW (row),
                                needs_sign_in ? _("Microsoft · Needs sign-in")
                                             : nuvashalauncher_account_type_name (
                                                   account->type));

  if (needs_sign_in)
    gtk_widget_add_css_class (GTK_WIDGET (row), "warning");

  nuvashalauncher_users_show_account_head (self, GTK_IMAGE (image), account);
  gtk_image_set_pixel_size (GTK_IMAGE (image), AVATAR_SIZE);
  gtk_widget_set_valign (GTK_WIDGET (image), GTK_ALIGN_CENTER);
  adw_action_row_add_prefix (ADW_ACTION_ROW (row), GTK_WIDGET (image));

  /* The mark of the one a launch plays as, at the far end of the row. */
  if (is_active)
    {
      GtkImage *check = GTK_IMAGE (gtk_image_new_from_icon_name ("object-select-symbolic"));

      gtk_widget_add_css_class (GTK_WIDGET (check), "accent");
      gtk_widget_set_valign (GTK_WIDGET (check), GTK_ALIGN_CENTER);
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), GTK_WIDGET (check));
    }

  if (!needs_sign_in)
    {
      const char *skin_tooltip = _("Customize");
      skin = GTK_BUTTON (gtk_button_new_from_icon_name (
        "preferences-desktop-appearance-symbolic"));
      nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (skin), skin_tooltip);
      gtk_widget_set_valign (GTK_WIDGET (skin), GTK_ALIGN_CENTER);
      g_signal_connect_object (skin, "clicked", G_CALLBACK (on_skin_menu_clicked), row, 0);
      adw_action_row_add_suffix (ADW_ACTION_ROW (row), GTK_WIDGET (skin));
    }

  tooltip = g_strdup (_("Delete"));
  nuvashalauncher_ui_prepare_icon_button (GTK_WIDGET (remove), tooltip);
  gtk_widget_set_valign (GTK_WIDGET (remove), GTK_ALIGN_CENTER);
  g_signal_connect_object (remove, "clicked", G_CALLBACK (on_remove_clicked), row, 0);
  adw_action_row_add_suffix (ADW_ACTION_ROW (row), GTK_WIDGET (remove));

  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  g_signal_connect (row, "activated", G_CALLBACK (on_row_activated), NULL);

  gtk_list_box_append (GTK_LIST_BOX (self->list_box), GTK_WIDGET (row));
}

/* An account the user just signed in to, or typed a name for, goes into
   the store, which is what makes it the active one and writes it down. */
static void
add_account (NuvashaLauncherUsersPopover *self, NuvashaLauncherAccount *account)
{
  g_autoptr (GError) error = NULL;

  if (!nuvashalauncher_accounts_add (self->accounts, account, &error))
    show_error (self, error);
  else
    nuvashalauncher_ui_clear_error_label (self->error_label);
}

static void
on_account_added (AdwDialog *dialog, NuvashaLauncherAccount *account, gpointer user_data)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (user_data);

  self->account_selection++;
  add_account (self, account);
  adw_dialog_close (ADW_DIALOG (dialog));
  gtk_popover_popdown (GTK_POPOVER (self));
}

static void
on_add_microsoft_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (user_data);

  open_microsoft_sign_in (self, FALSE);
}

static void
on_add_offline_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (user_data);

  if (self->accounts == NULL ||
      !nuvashalauncher_accounts_has_microsoft (self->accounts))
    return;

  NuvashaLauncherOfflineAccountDialog *dialog = nuvashalauncher_offline_account_dialog_new ();

  nuvashalauncher_offline_account_dialog_set_accounts (dialog, self->accounts);

  g_signal_connect_object (dialog, "account-added",
                            G_CALLBACK (on_account_added), self, 0);

  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
  gtk_popover_popdown (GTK_POPOVER (self));
}

/* ------------------------------------------------------ *
 * The whole list
 * ------------------------------------------------------ */

/* What the store says, from scratch: every account in the order they were
   added, with the active one marked, and a sentence in place of the list
   when there are none. */
static void
rebuild (NuvashaLauncherUsersPopover *self)
{
  GPtrArray *accounts = nuvashalauncher_accounts_list (self->accounts);
  GtkWidget *child;

  /* Whatever was still on its way belongs to rows that are about to be
     gone. */
  g_cancellable_cancel (self->avatars);
  g_clear_object (&self->avatars);
  self->avatars = g_cancellable_new ();

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->list_box))) != NULL)
    gtk_list_box_remove (GTK_LIST_BOX (self->list_box), child);

  /* With no accounts the list is not there at all: an empty boxed list
     still draws a blank card, and the scroller around it leaves a gap
     above the two buttons that add one. */
  gtk_widget_set_visible (GTK_WIDGET (self->list_scroller), accounts->len > 0);

  /* Keep Microsoft accounts together at the top while preserving the
     insertion order within each account type. */
  for (guint pass = 0; pass < 2; pass++)
    for (guint i = 0; i < accounts->len; i++)
      {
        NuvashaLauncherAccount *account = g_ptr_array_index (accounts, i);
        gboolean microsoft = account->type == NUVASHALAUNCHER_ACCOUNT_MICROSOFT;

        if ((pass == 0 && microsoft) || (pass == 1 && !microsoft))
          append_account_row (self, account);
      }

  {
    gboolean has_microsoft = nuvashalauncher_accounts_has_microsoft (self->accounts);
    gtk_widget_set_sensitive (GTK_WIDGET (self->offline_button), has_microsoft);
    gtk_widget_set_tooltip_text (
      GTK_WIDGET (self->offline_button),
      has_microsoft ? NULL : _("Add a Microsoft account first to create offline accounts."));
  }

  update_the_button (self);
}

static void
on_accounts_changed (NuvashaLauncherAccounts *accounts G_GNUC_UNUSED,
                     gpointer    user_data)
{
  rebuild (user_data);
}

static void
nuvashalauncher_users_popover_init (NuvashaLauncherUsersPopover *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));

  g_signal_connect_object (self->microsoft_button, "clicked",
                           G_CALLBACK (on_add_microsoft_clicked), self, 0);
  g_signal_connect_object (self->offline_button, "clicked",
                           G_CALLBACK (on_add_offline_clicked), self, 0);

  /* What the header says about who is playing: the avatar of the active
     account, or the default one when there is none. It is filled from the
     same store as the list, so the two cannot disagree. */
  self->avatar_image = GTK_IMAGE (gtk_image_new_from_icon_name ("avatar-default-symbolic"));
  gtk_image_set_pixel_size (GTK_IMAGE (self->avatar_image),
                            HEADER_AVATAR_SIZE);
  gtk_widget_set_valign (GTK_WIDGET (self->avatar_image), GTK_ALIGN_CENTER);
  gtk_widget_set_overflow (GTK_WIDGET (self->avatar_image), GTK_OVERFLOW_HIDDEN);
  gtk_widget_add_css_class (GTK_WIDGET (self->avatar_image), "nuvashalauncher-account-avatar");

  self->name_label = GTK_LABEL (gtk_label_new (""));
  gtk_label_set_ellipsize (self->name_label, PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (self->name_label, 16);
  gtk_widget_set_valign (GTK_WIDGET (self->name_label), GTK_ALIGN_CENTER);
  gtk_widget_set_visible (GTK_WIDGET (self->name_label), FALSE);

  self->button_content = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  g_object_ref_sink (self->button_content);
  gtk_box_append (GTK_BOX (self->button_content), GTK_WIDGET (self->avatar_image));
  gtk_box_append (GTK_BOX (self->button_content), GTK_WIDGET (self->name_label));
}

static void
nuvashalauncher_users_popover_constructed (GObject *object)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (object);

  /* Weak, so that the handler does not keep the store alive for as long
     as the popover is connected to it. */
  g_signal_connect_object (self->accounts, "changed",
                           G_CALLBACK (on_accounts_changed), self, 0);

  G_OBJECT_CLASS (nuvashalauncher_users_popover_parent_class)->constructed (object);

  self->avatars = g_cancellable_new ();
  self->avatar_cache = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                              g_object_unref);
  self->profile_cache = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                               g_free);
  g_weak_ref_init (&self->toast_overlay, NULL);
  rebuild (self);
}

static void
nuvashalauncher_users_popover_dispose (GObject *object)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (object);

  /* An avatar that is still on its way is not needed by anything any
     more. */
  if (self->avatars != NULL)
    g_cancellable_cancel (self->avatars);
  g_clear_object (&self->avatars);
  g_clear_object (&self->accounts);
  g_clear_object (&self->button_content);
  g_clear_pointer (&self->avatar_cache, g_hash_table_unref);
  g_clear_pointer (&self->profile_cache, g_hash_table_unref);
  g_weak_ref_clear (&self->toast_overlay);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_USERS_POPOVER);
  G_OBJECT_CLASS (nuvashalauncher_users_popover_parent_class)->dispose (object);
}

static void
nuvashalauncher_users_popover_finalize (GObject *object)
{
  G_OBJECT_CLASS (nuvashalauncher_users_popover_parent_class)->finalize (object);
}

enum {
  PROP_ACCOUNTS = 1,
  PROP_LAST
};

static void
nuvashalauncher_users_popover_set_accounts (NuvashaLauncherUsersPopover *self, NuvashaLauncherAccounts *accounts);

static void
nuvashalauncher_users_popover_get_property (GObject    *object,
                                guint       property_id,
                                GValue     *value,
                                GParamSpec *pspec)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (object);

  switch (property_id)
    {
    case PROP_ACCOUNTS:
      g_value_set_object (value, self->accounts);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
      break;
    }
}

static void
nuvashalauncher_users_popover_set_property (GObject      *object,
                                guint         property_id,
                                const GValue *value,
                                GParamSpec   *pspec)
{
  NuvashaLauncherUsersPopover *self = NUVASHALAUNCHER_USERS_POPOVER (object);

  switch (property_id)
    {
    case PROP_ACCOUNTS:
      nuvashalauncher_users_popover_set_accounts (self, g_value_get_object (value));
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
      break;
    }
}

static void
nuvashalauncher_users_popover_class_init (NuvashaLauncherUsersPopoverClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->constructed = nuvashalauncher_users_popover_constructed;
  object_class->dispose = nuvashalauncher_users_popover_dispose;
  object_class->finalize = nuvashalauncher_users_popover_finalize;
  object_class->get_property = nuvashalauncher_users_popover_get_property;
  object_class->set_property = nuvashalauncher_users_popover_set_property;

  gtk_widget_class_set_template_from_resource (
    widget_class, NUVASHALAUNCHER_RESOURCE_PATH "/ui/users-popover.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherUsersPopover, list_scroller);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherUsersPopover, list_box);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherUsersPopover, microsoft_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherUsersPopover, offline_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherUsersPopover, error_label);

  /* The store has to be there before the popover is built, because what
     is built is what the store holds. */
  g_object_class_install_property (
      object_class, PROP_ACCOUNTS,
      g_param_spec_object ("accounts", NULL, NULL, NUVASHALAUNCHER_TYPE_ACCOUNTS,
                           G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY));
}

/* The store is taken by reference and never let go of before the
   popover is: it is what the whole widget is built from. */
static void
nuvashalauncher_users_popover_set_accounts (NuvashaLauncherUsersPopover *self, NuvashaLauncherAccounts *accounts)
{
  g_set_object (&self->accounts, accounts);
}

NuvashaLauncherUsersPopover *
nuvashalauncher_users_popover_new (NuvashaLauncherAccounts *accounts)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_ACCOUNTS (accounts), NULL);

  return g_object_new (NUVASHALAUNCHER_TYPE_USERS_POPOVER, "accounts", accounts, NULL);
}

/* The avatar and the name in the header, which is what the menu button of
 * the popover shows. It is built here rather than in the init because it
 * belongs to the popover and is handed over by the window. */
GtkWidget *
nuvashalauncher_users_popover_get_button_content (NuvashaLauncherUsersPopover *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_USERS_POPOVER (self), NULL);

  /* The same widget every time: a caller that asked twice is holding two
     references to one button, which is what it would want, and never two
     buttons over one avatar. */
  return GTK_WIDGET (g_object_ref (self->button_content));
}

void
nuvashalauncher_users_popover_set_toast_overlay (NuvashaLauncherUsersPopover *self,
                                                 GtkWidget                   *overlay)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_USERS_POPOVER (self));
  g_weak_ref_set (&self->toast_overlay, overlay);
}

void
nuvashalauncher_users_popover_set_compact (NuvashaLauncherUsersPopover *self,
                                           gboolean                     compact)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_USERS_POPOVER (self));

  if (self->compact == compact)
    return;

  self->compact = compact;
  update_the_button (self);
}
