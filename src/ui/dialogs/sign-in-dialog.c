/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "sign-in-dialog.h"
#include "dialogs.h"
#include "widgets/ui-feedback.h"
#include "util/i18n.h"

#include "accounts/auth-microsoft.h"
#include "util/task.h"

/* Status message shown while waiting for the user in the browser. */
#define STEP_SIGN_IN _("Waiting for sign-in in browser…")

struct _NuvashaLauncherSignInDialog
{
  AdwDialog parent_instance;

  GCancellable *cancellable;

  AdwSpinner *loading_spinner;
  AdwSpinner *spinner;
  GtkBox *waiting;              /* spinner and status message */
  GtkLabel *waiting_label;
  GtkLabel *instruction_label;  /* instructions for the code */
  GtkLabel *code_label;
  GtkLabel *uri_label;
  GtkButton *open_button;
  GtkLabel *error_label;
  GtkButton *retry_button;
  GtkBox *body;

  /* Device-code state used while the user signs in in the browser. */
  NuvashaLauncherDeviceCode *code;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSignInDialog, nuvashalauncher_sign_in_dialog, ADW_TYPE_DIALOG)

static guint nuvashalauncher_sign_in_dialog_signals[NUVASHALAUNCHER_SIGN_IN_DIALOG_N_SIGNALS];

static void begin_sign_in (NuvashaLauncherSignInDialog *self);

static void finish_sign_in (GObject      *source,
                           GAsyncResult *result,
                           gpointer      user_data);

/* Show the service error and the retry action. */
static void
show_error (NuvashaLauncherSignInDialog *self, const GError *error,
            const char *explanation)
{
  if (error != NULL)
    nuvashalauncher_ui_error_label (self->error_label, error);
  if (explanation != NULL)
    {
      gtk_label_set_text (self->error_label, explanation);
      gtk_widget_set_visible (GTK_WIDGET (self->error_label), TRUE);
    }
  gtk_widget_set_visible (GTK_WIDGET (self->retry_button), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->loading_spinner), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->waiting), FALSE);
}

static void
clear_error (NuvashaLauncherSignInDialog *self)
{
  gtk_label_set_text (GTK_LABEL (self->error_label), NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->error_label), NULL);
  gtk_widget_set_visible (GTK_WIDGET (self->error_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->retry_button), FALSE);
}

/* Show the current sign-in step. */
static void
set_step (NuvashaLauncherSignInDialog *self, const char *step)
{
  gtk_label_set_text (GTK_LABEL (self->waiting_label), step);
  gtk_widget_set_visible (GTK_WIDGET (self->waiting), TRUE);
}

static gboolean
is_safe_verification_uri (const char *address)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GUri) uri = NULL;
  const char *scheme = NULL;
  const char *host = NULL;
  gint port;

  if (address == NULL)
    return FALSE;

  uri = g_uri_parse (address, G_URI_FLAGS_NONE, &error);
  if (uri == NULL)
    return FALSE;

  scheme = g_uri_get_scheme (uri);
  host = g_uri_get_host (uri);
  port = g_uri_get_port (uri);

  /* Microsoft currently returns www.microsoft.com/link, while older
   * responses used microsoft.com/devicelogin. Keep the allowlist exact: a
   * lookalike subdomain must not be enough to launch an arbitrary URL. */
  return scheme != NULL && g_ascii_strcasecmp (scheme, "https") == 0 &&
         host != NULL &&
         (g_ascii_strcasecmp (host, "microsoft.com") == 0 ||
          g_ascii_strcasecmp (host, "www.microsoft.com") == 0) &&
         (port == -1 || port == 443);
}

static void
on_open_page_finished (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  g_autoptr (NuvashaLauncherSignInDialog) self =
    NUVASHALAUNCHER_SIGN_IN_DIALOG (user_data);
  g_autoptr (GError) error = NULL;

  if (self->cancellable == NULL || self->error_label == NULL)
    return;

  if (!gtk_uri_launcher_launch_finish (GTK_URI_LAUNCHER (source), result, &error))
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ||
          g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
        return;
      gtk_label_set_text (
        self->error_label,
        _("Could not open the browser. Open the displayed address manually."));
      gtk_widget_set_visible (GTK_WIDGET (self->error_label), TRUE);
      gtk_widget_set_visible (GTK_WIDGET (self->uri_label), TRUE);
    }
}

/* Open Microsoft's page through GtkUriLauncher (XDG OpenURI portal on Wayland/Flatpak).
   The dialog also displays the address for manual opening. */
static gboolean
open_the_page (NuvashaLauncherSignInDialog *self)
{
  if (self->code == NULL)
    return FALSE;

  if (!is_safe_verification_uri (self->code->verification_uri))
    {
      show_error (self, NULL,
        _("Microsoft returned an unsafe sign-in address. Update the launcher before trying again."));
      return FALSE;
    }

  g_autoptr (GtkUriLauncher) launcher =
    gtk_uri_launcher_new (self->code->verification_uri);
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gtk_uri_launcher_launch (launcher,
                           GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
                           self->cancellable,
                           on_open_page_finished, g_object_ref (self));
  return TRUE;
}

static void
on_code_ready (GObject      *source G_GNUC_UNUSED,
               GAsyncResult *result,
               gpointer      user_data)
{
  g_autoptr (NuvashaLauncherSignInDialog) self = user_data;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherDeviceCode *code = NULL;

  code = nuvashalauncher_auth_device_code_finish (result, &error);
  if (self->cancellable == NULL || self->code_label == NULL)
    {
      g_clear_pointer (&code, nuvashalauncher_device_code_free);
      return;
    }

  if (code == NULL)
    {
      if (error != NULL &&
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;

      show_error (self, error, NULL);
      return;
    }

  g_clear_pointer (&self->code, nuvashalauncher_device_code_free);
  self->code = code;

  /* Show the code and verification URI. */
  gtk_widget_set_visible (GTK_WIDGET (self->loading_spinner), FALSE);
  gtk_label_set_text (GTK_LABEL (self->code_label), self->code->user_code);
  gtk_label_set_text (GTK_LABEL (self->uri_label),
                      self->code->verification_uri);

  gtk_widget_set_visible (GTK_WIDGET (self->instruction_label), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->code_label), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->open_button), TRUE);

  /* The page opens by itself, and the button is there for a user who
     closed the tab it opened. */
  if (!open_the_page (self))
    return;

  set_step (self, STEP_SIGN_IN);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_auth_sign_in_async (self->code, finish_sign_in, g_object_ref (self)),
    self->cancellable);
}

static void
finish_sign_in (GObject      *source G_GNUC_UNUSED,
                GAsyncResult *result,
                gpointer      user_data)
{
  g_autoptr (NuvashaLauncherSignInDialog) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_auth_sign_in_finish (result, &error);
  if (self->cancellable == NULL || self->code_label == NULL)
    return;

  if (account == NULL)
    {

      if (error != NULL &&
          g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;

      show_error (self, error, NULL);
      return;
    }

  g_signal_emit (self,
                 nuvashalauncher_sign_in_dialog_signals[NUVASHALAUNCHER_SIGN_IN_DIALOG_SIGNAL_SIGNED_IN],
                 0, account);
}

/* Request a device code and restart the sign-in flow. */
static void
begin_sign_in (NuvashaLauncherSignInDialog *self)
{
  g_cancellable_cancel (self->cancellable);

  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();

  g_clear_pointer (&self->code, nuvashalauncher_device_code_free);

  clear_error (self);
  gtk_widget_set_visible (GTK_WIDGET (self->waiting), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->loading_spinner), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->instruction_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->code_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->uri_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->open_button), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->waiting), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->loading_spinner), TRUE);

  nuvashalauncher_task_scope_release_when_done (
    nuvashalauncher_auth_device_code_async (on_code_ready, g_object_ref (self)),
    self->cancellable);
}

void
nuvashalauncher_sign_in_dialog_retry (NuvashaLauncherSignInDialog *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SIGN_IN_DIALOG (self));

  begin_sign_in (self);
}

static void
on_retry_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  nuvashalauncher_sign_in_dialog_retry (user_data);
}

static void
on_open_clicked (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSignInDialog *self = NUVASHALAUNCHER_SIGN_IN_DIALOG (user_data);

  if (self->code != NULL && self->code->user_code != NULL)
    {
      GdkClipboard *clipboard = gtk_widget_get_clipboard (GTK_WIDGET (self));
      if (clipboard != NULL)
        gdk_clipboard_set_text (clipboard, self->code->user_code);
    }

  open_the_page (self);
}

/* Closing the dialog stops the waiting: the token endpoint is not polled
   for a sign-in nobody is looking at any more. */
static void
on_closed (AdwDialog *dialog G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSignInDialog *self = NUVASHALAUNCHER_SIGN_IN_DIALOG (user_data);

  g_cancellable_cancel (self->cancellable);
}

/* A button with an icon and a word, as used for actions that do
 * one clear thing is written. */
static void
sync_sign_in_dialog_height (AdwDialog  *dialog,
                            GParamSpec *pspec G_GNUC_UNUSED,
                            gpointer    user_data G_GNUC_UNUSED)
{
  gboolean narrow = gtk_widget_has_css_class (GTK_WIDGET (dialog), "narrow");
  adw_dialog_set_content_height (dialog, narrow ? 420 : 340);
}

static void
nuvashalauncher_sign_in_dialog_init (NuvashaLauncherSignInDialog *self)
{
  gtk_widget_init_template (GTK_WIDGET (self));
  gtk_widget_set_size_request (GTK_WIDGET (self), 320, 120);
  AdwBreakpoint *compact = adw_breakpoint_new (
    adw_breakpoint_condition_new_length (ADW_BREAKPOINT_CONDITION_MAX_WIDTH,
                                         380, ADW_LENGTH_UNIT_PX));
  adw_breakpoint_add_setters (compact,
                              G_OBJECT (self->body), "margin-start", 12,
                              self->body, "margin-end", 12,
                              self->body, "margin-top", 12,
                              self->body, "margin-bottom", 12,
                              NULL);
  adw_dialog_add_breakpoint (ADW_DIALOG (self), compact);
  g_signal_connect_object (self, "notify::css-classes",
                           G_CALLBACK (sync_sign_in_dialog_height), self, 0);
  sync_sign_in_dialog_height (ADW_DIALOG (self), NULL, NULL);
  self->cancellable = g_cancellable_new ();

  gtk_label_set_text (self->instruction_label,
                      _("Open the page in your browser, then enter this code:"));
  gtk_label_set_wrap (self->instruction_label, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (self->instruction_label), "title-3");
  gtk_label_set_justify (self->instruction_label, GTK_JUSTIFY_CENTER);
  gtk_label_set_wrap_mode (self->instruction_label, PANGO_WRAP_WORD_CHAR);
  gtk_label_set_selectable (self->code_label, TRUE);
  gtk_label_set_wrap (self->code_label, TRUE);
  gtk_label_set_wrap_mode (self->code_label, PANGO_WRAP_CHAR);
  gtk_label_set_justify (self->code_label, GTK_JUSTIFY_CENTER);
  gtk_label_set_xalign (self->code_label, 0.5f);
  gtk_widget_set_halign (GTK_WIDGET (self->code_label), GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (GTK_WIDGET (self->code_label), FALSE);
   gtk_widget_add_css_class (GTK_WIDGET (self->code_label), "title-1");
   gtk_widget_add_css_class (GTK_WIDGET (self->code_label), "monospace");
   gtk_widget_add_css_class (GTK_WIDGET (self->code_label), "card");
   gtk_widget_add_css_class (GTK_WIDGET (self->code_label), "nuvashalauncher-sign-in-code");
  gtk_widget_add_css_class (GTK_WIDGET (self->open_button), "pill");
  gtk_widget_add_css_class (GTK_WIDGET (self->open_button), "suggested-action");
  gtk_widget_set_halign (GTK_WIDGET (self->open_button), GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (GTK_WIDGET (self->open_button), TRUE);
  gtk_widget_set_margin_start (GTK_WIDGET (self->open_button), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (self->open_button), 12);
  gtk_widget_add_css_class (GTK_WIDGET (self->uri_label), "dim-label");
  gtk_widget_add_css_class (GTK_WIDGET (self->uri_label), "caption");
  gtk_label_set_selectable (self->uri_label, TRUE);
  gtk_label_set_justify (self->uri_label, GTK_JUSTIFY_CENTER);
  gtk_label_set_xalign (self->uri_label, 0.5f);
  gtk_label_set_wrap (self->uri_label, TRUE);
  gtk_label_set_wrap_mode (self->uri_label, PANGO_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (GTK_WIDGET (self->waiting_label), "dim-label");
  gtk_label_set_wrap (self->waiting_label, TRUE);
  gtk_label_set_wrap_mode (self->waiting_label, PANGO_WRAP_WORD_CHAR);
  gtk_label_set_natural_wrap_mode (self->waiting_label, GTK_NATURAL_WRAP_NONE);
  gtk_label_set_justify (self->waiting_label, GTK_JUSTIFY_CENTER);
  gtk_label_set_xalign (self->waiting_label, 0.5f);
  gtk_widget_set_halign (GTK_WIDGET (self->spinner), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (self->spinner), GTK_ALIGN_CENTER);
  gtk_widget_set_halign (GTK_WIDGET (self->waiting), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (self->waiting), GTK_ALIGN_CENTER);
  gtk_label_set_wrap (self->error_label, TRUE);
  gtk_label_set_xalign (self->error_label, 0.5f);
  gtk_label_set_justify (self->error_label, GTK_JUSTIFY_CENTER);
   gtk_widget_set_halign (GTK_WIDGET (self->retry_button), GTK_ALIGN_CENTER);

  gtk_widget_set_visible (GTK_WIDGET (self->waiting), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->loading_spinner), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self->instruction_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->code_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->open_button), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->uri_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->error_label), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (self->retry_button), FALSE);

  nuvashalauncher_ui_ensure_icons ();

  GtkWidget *open_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *open_label = gtk_label_new (_("Open in browser"));
  GtkWidget *open_icon = gtk_image_new_from_icon_name ("external-link-symbolic");
  gtk_label_set_wrap (GTK_LABEL (open_label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (open_label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_justify (GTK_LABEL (open_label), GTK_JUSTIFY_CENTER);
  gtk_widget_set_halign (open_box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (open_box), open_label);
  gtk_box_append (GTK_BOX (open_box), open_icon);
  gtk_button_set_child (self->open_button, open_box);
  gtk_button_set_label (self->retry_button, _("Try again"));
  g_signal_connect_object (self->open_button, "clicked", G_CALLBACK (on_open_clicked), self, 0);
  g_signal_connect_object (self->retry_button, "clicked", G_CALLBACK (on_retry_clicked), self, 0);
}

static void
nuvashalauncher_sign_in_dialog_dispose (GObject *object)
{
  NuvashaLauncherSignInDialog *self = NUVASHALAUNCHER_SIGN_IN_DIALOG (object);

  /* A dialog that is going away stops waiting: the code stops being
     polled and nothing comes back to widgets that are not on screen. */
  if (self->cancellable != NULL)
    g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);

  gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_SIGN_IN_DIALOG);

  G_OBJECT_CLASS (nuvashalauncher_sign_in_dialog_parent_class)->dispose (object);
}

static void
nuvashalauncher_sign_in_dialog_finalize (GObject *object)
{
  NuvashaLauncherSignInDialog *self = NUVASHALAUNCHER_SIGN_IN_DIALOG (object);

  g_clear_pointer (&self->code, nuvashalauncher_device_code_free);

  G_OBJECT_CLASS (nuvashalauncher_sign_in_dialog_parent_class)->finalize (object);
}

static void
nuvashalauncher_sign_in_dialog_class_init (NuvashaLauncherSignInDialogClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  gtk_widget_class_set_template_from_resource (widget_class,
      "/io/github/nuvashalauncher/nuvashalauncher/ui/sign-in.ui");
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, loading_spinner);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, spinner);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, waiting);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, waiting_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, instruction_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, code_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, uri_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, open_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, error_label);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, retry_button);
  gtk_widget_class_bind_template_child (widget_class, NuvashaLauncherSignInDialog, body);

  object_class->dispose = nuvashalauncher_sign_in_dialog_dispose;
  object_class->finalize = nuvashalauncher_sign_in_dialog_finalize;

  nuvashalauncher_sign_in_dialog_signals[NUVASHALAUNCHER_SIGN_IN_DIALOG_SIGNAL_SIGNED_IN] =
    g_signal_new ("signed-in", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 1, NUVASHALAUNCHER_TYPE_ACCOUNT);
}

NuvashaLauncherSignInDialog *
nuvashalauncher_sign_in_dialog_new (void)
{
  NuvashaLauncherSignInDialog *self = g_object_new (NUVASHALAUNCHER_TYPE_SIGN_IN_DIALOG, NULL);

  /* Weak, so that the handler does not keep the dialog alive for as long
     as it is connected to it. */
  g_signal_connect_object (self, "closed", G_CALLBACK (on_closed), self, 0);

  /* The chain starts when the dialog is made rather than when it is
     presented, so that the code is there by the time a user looks at it.
     A dialog that is never shown has asked Microsoft for one code and
     stopped there. */
  begin_sign_in (self);

  return self;
}
