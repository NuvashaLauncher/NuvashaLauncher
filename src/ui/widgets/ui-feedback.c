/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "ui-feedback.h"
#include "icons.h"
#include "i18n.h"

void
nuvashalauncher_ui_ensure_icons (void)
{
  static gsize initialized = 0;
  if (g_once_init_enter (&initialized))
    {
      GdkDisplay *display = gdk_display_get_default ();
      if (display != NULL)
        {
          GtkIconTheme *icon_theme = gtk_icon_theme_get_for_display (display);
          gtk_icon_theme_add_resource_path (
            icon_theme, "/com/github/NuvashaLauncher/NuvashaLauncher/icons");
        }
      g_once_init_leave (&initialized, 1);
    }
}

GtkWidget *
nuvashalauncher_ui_loading_child (void)
{
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  AdwSpinner *spinner = ADW_SPINNER (adw_spinner_new ());

  gtk_widget_set_valign (GTK_WIDGET (box), GTK_ALIGN_CENTER);
  gtk_widget_set_halign (GTK_WIDGET (box), GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (GTK_WIDGET (box), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (box), TRUE);
  gtk_widget_set_size_request (GTK_WIDGET (spinner), 64, 64);
  gtk_widget_set_valign (GTK_WIDGET (spinner), GTK_ALIGN_CENTER);
  gtk_widget_set_halign (GTK_WIDGET (spinner), GTK_ALIGN_CENTER);
  gtk_box_append (box, GTK_WIDGET (spinner));

  return GTK_WIDGET (box);
}

void
nuvashalauncher_ui_clear_error_label (GtkLabel *label)
{
  gtk_label_set_text (label, NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (label), NULL);
  gtk_widget_set_visible (GTK_WIDGET (label), FALSE);
}

GtkWidget *
nuvashalauncher_ui_error_details (const GError *error)
{
  const char *detail =
    (error != NULL && error->message != NULL && *error->message != '\0')
      ? error->message
      : nuvashalauncher_error_message (error);
  GtkWidget *details = gtk_label_new (detail);
  GtkWidget *expander = gtk_expander_new (_("Technical details"));
  gtk_label_set_use_markup (GTK_LABEL (details), FALSE);
  gtk_label_set_wrap (GTK_LABEL (details), TRUE);
  gtk_label_set_selectable (GTK_LABEL (details), TRUE);
  gtk_label_set_xalign (GTK_LABEL (details), 0);
  gtk_expander_set_child (GTK_EXPANDER (expander), details);
  return expander;
}

void
nuvashalauncher_ui_show_error (GtkWidget *parent, const char *title,
                              const GError *error)
{
  AdwAlertDialog *dialog;

  if (nuvashalauncher_error_is_cancelled (error))
    return;
  if (parent == NULL || gtk_widget_get_root (parent) == NULL)
    {
      GApplication *app = g_application_get_default ();
      parent = GTK_IS_APPLICATION (app)
        ? GTK_WIDGET (gtk_application_get_active_window (GTK_APPLICATION (app))) : NULL;
    }
  if (parent == NULL)
    return;

  const char *friendly = error != NULL ? nuvashalauncher_error_message (error) : NULL;

  dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (title, friendly));
  adw_alert_dialog_set_heading_use_markup (dialog, FALSE);
  adw_alert_dialog_set_body_use_markup (dialog, FALSE);
  if (error != NULL && error->message != NULL && *error->message != '\0' &&
      g_strcmp0 (error->message, friendly) != 0)
    adw_alert_dialog_set_extra_child (dialog, nuvashalauncher_ui_error_details (error));
  adw_alert_dialog_add_response (dialog, "close", _("Close"));
  adw_alert_dialog_set_default_response (dialog, "close");
  adw_alert_dialog_set_close_response (dialog, "close");
  adw_dialog_present (ADW_DIALOG (dialog), parent);
}

void
nuvashalauncher_ui_error_label (GtkLabel *label, const GError *error)
{
  gtk_label_set_text (label, nuvashalauncher_error_message (error));
  /* Inline errors keep the original diagnostic available on hover. */
  gtk_widget_set_tooltip_text (
    GTK_WIDGET (label),
    (error != NULL && error->message != NULL && *error->message != '\0')
      ? error->message
      : NULL);
  gtk_widget_set_visible (GTK_WIDGET (label), TRUE);
}

static void
on_error_banner_details (AdwBanner *banner, gpointer user_data G_GNUC_UNUSED)
{
  const GError *error = g_object_get_data (G_OBJECT (banner), "nuvashalauncher-error");
  nuvashalauncher_ui_show_error (GTK_WIDGET (banner),
                                adw_banner_get_title (banner), error);
  adw_banner_set_revealed (banner, FALSE);
}

void
nuvashalauncher_ui_error_banner (AdwBanner *banner, const GError *error)
{
  if (nuvashalauncher_error_is_cancelled (error))
    return;
  g_object_set_data_full (G_OBJECT (banner), "nuvashalauncher-error",
                          error != NULL ? g_error_copy (error) : NULL,
                          (GDestroyNotify) g_error_free);
  adw_banner_set_use_markup (banner, FALSE);
  adw_banner_set_title (banner, nuvashalauncher_error_message (error));
  adw_banner_set_button_label (banner, _("Technical details"));
  if (g_object_get_data (G_OBJECT (banner), "nuvashalauncher-error-handler") == NULL)
    {
      g_signal_connect (banner, "button-clicked", G_CALLBACK (on_error_banner_details), NULL);
      g_object_set_data (G_OBJECT (banner), "nuvashalauncher-error-handler", GINT_TO_POINTER (1));
    }
  adw_banner_set_revealed (banner, TRUE);
}

typedef struct {
  GWeakRef parent;
  GError *error;
} ErrorToast;

static void
error_toast_free (gpointer data)
{
  ErrorToast *details = data;
  g_weak_ref_clear (&details->parent);
  g_clear_error (&details->error);
  g_free (details);
}

static void
on_error_toast_details (AdwToast *toast G_GNUC_UNUSED, gpointer user_data)
{
  ErrorToast *details = user_data;
  g_autoptr (GtkWidget) parent = g_weak_ref_get (&details->parent);
  nuvashalauncher_ui_show_error (parent, _("Technical details"), details->error);
}

void
nuvashalauncher_ui_error_toast (GtkWidget *page, GtkWidget *overlay, const GError *error)
{
  AdwToast *toast;
  ErrorToast *details;

  if (nuvashalauncher_error_is_cancelled (error))
    return;
  if (page == NULL || overlay == NULL || gtk_widget_get_root (page) == NULL)
    {
      nuvashalauncher_ui_show_error (page, _("Technical details"), error);
      return;
    }
  details = g_new0 (ErrorToast, 1);
  g_weak_ref_init (&details->parent, page);
  details->error = error != NULL ? g_error_copy (error) : NULL;
  toast = adw_toast_new (nuvashalauncher_error_message (error));
  adw_toast_set_use_markup (toast, FALSE);
  adw_toast_set_timeout (toast, 5);
  adw_toast_set_button_label (toast, _("Technical details"));
  g_object_set_data_full (G_OBJECT (toast), "nuvashalauncher-error", details, error_toast_free);
  g_signal_connect (toast, "button-clicked", G_CALLBACK (on_error_toast_details), details);
  adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (overlay), toast);
}

void
nuvashalauncher_ui_cancel_dialog (GtkButton *button G_GNUC_UNUSED, gpointer user_data)
{
  adw_dialog_close (ADW_DIALOG (user_data));
}

void
nuvashalauncher_ui_show_toast (GtkWidget  *page,
                   GtkWidget  *overlay,
                   const char *message)
{
  AdwToast *toast = NULL;

  if (page == NULL || overlay == NULL ||
      gtk_widget_get_root (page) == NULL)
    return;

  toast = adw_toast_new (message);
  adw_toast_set_use_markup (toast, FALSE);
  adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (overlay), toast);
}

void
nuvashalauncher_ui_set_action_label (GtkWidget *button, const char *label)
{
  g_return_if_fail (GTK_IS_WIDGET (button));
  g_return_if_fail (label != NULL);

  gtk_widget_set_tooltip_text (button, label);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

void
nuvashalauncher_ui_prepare_icon_button (GtkWidget *button, const char *label)
{
  g_return_if_fail (GTK_IS_WIDGET (button));
  g_return_if_fail (label != NULL);

  gtk_widget_add_css_class (button, "flat");
  nuvashalauncher_ui_set_action_label (button, label);
}

void
nuvashalauncher_ui_prepare_dialog_content (GtkWidget *content)
{
  g_return_if_fail (GTK_IS_WIDGET (content));
  gtk_widget_add_css_class (content, "nuvashalauncher-dialog-content");
  gtk_widget_set_hexpand (content, TRUE);
  gtk_widget_set_vexpand (content, TRUE);
}

static void
play_button_update (GtkWidget *play, NuvashaLauncher *launcher)
{
  gboolean busy = launcher != NULL &&
    nuvashalauncher_launch_state_is_busy (nuvashalauncher_launcher_get_state (launcher));
  const char *target_world =
    g_object_get_data (G_OBJECT (play), "nuvashalauncher-target-world");
  const char *target_server =
    g_object_get_data (G_OBJECT (play), "nuvashalauncher-target-server");
  gboolean has_target = (target_world != NULL || target_server != NULL);
  gboolean is_active_target = FALSE;

  if (busy)
    {
      if (!has_target)
        is_active_target = TRUE;
      else if (target_world != NULL)
        is_active_target = g_strcmp0 (
          nuvashalauncher_launcher_get_quick_play_world (launcher),
          target_world) == 0;
      else if (target_server != NULL)
        is_active_target = g_strcmp0 (
          nuvashalauncher_launcher_get_quick_play_server (launcher),
          target_server) == 0;
    }

  GtkWidget *icon =
    GTK_WIDGET (g_object_get_data (G_OBJECT (play), "nuvashalauncher-icon"));
  GtkWidget *label =
    GTK_WIDGET (g_object_get_data (G_OBJECT (play), "nuvashalauncher-label"));

  gtk_label_set_label (GTK_LABEL (label), is_active_target ? _("Stop") : _("Play"));
  gtk_image_set_from_icon_name (GTK_IMAGE (icon),
                                is_active_target ? "media-playback-stop-symbolic"
                                                 : "media-playback-start-symbolic");
  nuvashalauncher_ui_set_action_label (play, is_active_target ? _("Stop") : _("Play"));

  if (is_active_target)
    gtk_widget_remove_css_class (play, "suggested-action");
  else
    gtk_widget_add_css_class (play, "suggested-action");

  gtk_widget_set_sensitive (play, !busy || is_active_target);
}

static void
on_play_button_launcher_state (NuvashaLauncher *launcher,
                               NuvashaLauncherLaunchState state G_GNUC_UNUSED,
                               const char *detail G_GNUC_UNUSED,
                               gpointer user_data)
{
  play_button_update (GTK_WIDGET (user_data), launcher);
}

void
nuvashalauncher_ui_play_button_set_launcher (GtkWidget *button,
                                             NuvashaLauncher *launcher)
{
  gpointer previous;

  g_return_if_fail (GTK_IS_BUTTON (button));

  previous = g_object_steal_data (G_OBJECT (button), "nuvashalauncher-launcher");
  if (previous != NULL)
    {
      g_signal_handlers_disconnect_by_data (previous, button);
      g_object_unref (previous);
    }

  if (launcher != NULL)
    {
      g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-launcher",
                              g_object_ref (launcher), g_object_unref);
      g_signal_connect_object (launcher, "state",
                               G_CALLBACK (on_play_button_launcher_state),
                               button, 0);
    }

  play_button_update (button, launcher);
}

void
nuvashalauncher_ui_play_button_set_target (GtkWidget  *button,
                                           const char *world,
                                           const char *server)
{
  g_return_if_fail (GTK_IS_BUTTON (button));

  g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-target-world",
                          world != NULL && *world != '\0' ? g_strdup (world) : NULL,
                          g_free);
  g_object_set_data_full (G_OBJECT (button), "nuvashalauncher-target-server",
                          server != NULL && *server != '\0' ? g_strdup (server) : NULL,
                          g_free);

  NuvashaLauncher *launcher =
    g_object_get_data (G_OBJECT (button), "nuvashalauncher-launcher");
  play_button_update (button, launcher);
}

GtkWidget *
nuvashalauncher_ui_play_button_new_for_target (NuvashaLauncher *launcher,
                                               const char *world,
                                               const char *server)
{
  GtkButton *play = GTK_BUTTON (gtk_button_new ());
  GtkBox *play_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6));
  GtkImage *play_icon =
    GTK_IMAGE (gtk_image_new_from_icon_name ("media-playback-start-symbolic"));
  GtkLabel *play_label = GTK_LABEL (gtk_label_new (_("Play")));

  gtk_image_set_pixel_size (play_icon, 16);
  gtk_widget_set_size_request (GTK_WIDGET (play_icon), 16, 16);
  gtk_box_append (play_box, GTK_WIDGET (play_icon));
  gtk_box_append (play_box, GTK_WIDGET (play_label));
  gtk_button_set_child (play, GTK_WIDGET (play_box));
  gtk_widget_set_valign (GTK_WIDGET (play), GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (GTK_WIDGET (play), "suggested-action");
  nuvashalauncher_ui_set_action_label (GTK_WIDGET (play), _("Play"));

  g_object_set_data (G_OBJECT (play), "nuvashalauncher-icon", play_icon);
  g_object_set_data (G_OBJECT (play), "nuvashalauncher-label", play_label);
  if (world != NULL && *world != '\0')
    g_object_set_data_full (G_OBJECT (play), "nuvashalauncher-target-world",
                            g_strdup (world), g_free);
  if (server != NULL && *server != '\0')
    g_object_set_data_full (G_OBJECT (play), "nuvashalauncher-target-server",
                            g_strdup (server), g_free);

  if (launcher != NULL)
    nuvashalauncher_ui_play_button_set_launcher (GTK_WIDGET (play), launcher);

  return GTK_WIDGET (play);
}

GtkWidget *
nuvashalauncher_ui_play_button_new (NuvashaLauncher *launcher)
{
  return nuvashalauncher_ui_play_button_new_for_target (launcher, NULL, NULL);
}

static void
on_confirm_stop_chosen (GObject *source, GAsyncResult *result, gpointer user_data)
{
  NuvashaLauncher *launcher = NUVASHALAUNCHER_LAUNCHER (user_data);
  const char *response =
    adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);

  if (launcher != NULL && g_strcmp0 (response, "stop") == 0)
    nuvashalauncher_launcher_stop (launcher);

  g_clear_object (&launcher);
}

void
nuvashalauncher_ui_confirm_stop (GtkWidget *parent, NuvashaLauncher *launcher)
{
  NuvashaLauncherInstance *instance;
  g_autofree char *name = NULL;
  g_autofree char *heading = NULL;
  AdwAlertDialog *alert;

  g_return_if_fail (NUVASHALAUNCHER_IS_LAUNCHER (launcher));

  instance = nuvashalauncher_launcher_get_instance (launcher);
  if (instance != NULL)
    g_object_get (instance, "name", &name, NULL);

  heading = g_strdup_printf (
    _("Stop %s?"), name != NULL && *name != '\0' ? name : _("the game"));

  alert = ADW_ALERT_DIALOG (adw_alert_dialog_new (
      heading, _("The game is running and will close. Progress since the last "
                 "save is lost.")));
  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_response (alert, "cancel", _("Keep playing"));
  adw_alert_dialog_add_response (alert, "stop", _("Stop"));
  adw_alert_dialog_set_response_appearance (alert, "stop",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  adw_alert_dialog_choose (alert, parent, NULL, on_confirm_stop_chosen,
                           g_object_ref (launcher));
}
