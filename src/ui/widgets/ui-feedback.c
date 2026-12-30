/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "ui-feedback.h"
#include "download/downloads.h"
#include "icons.h"
#include "util/i18n.h"

AdwAlertDialog *
nuvashalauncher_ui_delete_dialog_new (const char *heading, const char *body)
{
  return nuvashalauncher_ui_action_dialog (heading, body, "delete", _("Delete"),
                                          ADW_RESPONSE_DESTRUCTIVE);
}

void
nuvashalauncher_ui_set_drag_preview (GtkDragSource *source,
                                    GdkDrag *drag G_GNUC_UNUSED,
                                    gpointer user_data G_GNUC_UNUSED)
{
  GtkWidget *widget = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (source));
  g_autoptr (GdkPaintable) preview = gtk_widget_paintable_new (widget);
  gtk_drag_source_set_icon (source, preview, 0, 0);
}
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
            icon_theme, NUVASHALAUNCHER_RESOURCE_PATH "/icons");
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

char *
nuvashalauncher_ui_shorten_label (const char *text, glong max_chars)
{
  if (text == NULL || g_utf8_strlen (text, -1) <= max_chars)
    return g_strdup (text);

  g_autofree char *prefix = g_utf8_substring (text, 0, max_chars - 1);
  return g_strconcat (prefix, "…", NULL);
}

void
nuvashalauncher_ui_compact_version_row (AdwActionRow *row)
{
  const char *title = adw_preferences_row_get_title (ADW_PREFERENCES_ROW (row));
  const char *subtitle = adw_action_row_get_subtitle (row);
  g_autofree char *short_title = nuvashalauncher_ui_shorten_label (title, 36);
  g_autofree char *short_subtitle = nuvashalauncher_ui_shorten_label (subtitle, 36);

  adw_action_row_set_title_lines (row, 1);
  adw_action_row_set_subtitle_lines (row, 1);
  if (g_strcmp0 (title, short_title) == 0 && g_strcmp0 (subtitle, short_subtitle) == 0)
    return;

  g_autofree char *tooltip = subtitle != NULL && *subtitle != '\0'
    ? g_strdup_printf ("%s\n%s", title, subtitle) : g_strdup (title);
  gtk_widget_set_tooltip_text (GTK_WIDGET (row), tooltip);
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), short_title);
  adw_action_row_set_subtitle (row, short_subtitle);
}

void
nuvashalauncher_ui_clear_error_label (GtkLabel *label)
{
  gtk_label_set_text (label, NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (label), NULL);
  gtk_widget_set_visible (GTK_WIDGET (label), FALSE);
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

void
nuvashalauncher_ui_error_toast (GtkWidget *page, GtkWidget *overlay, const GError *error)
{
  AdwToast *toast;

  if (nuvashalauncher_error_is_cancelled (error))
    return;
  if (page == NULL || overlay == NULL || gtk_widget_get_root (page) == NULL)
    {
      nuvashalauncher_ui_show_error (page, _("Error"), error);
      return;
    }
  toast = adw_toast_new (nuvashalauncher_error_message (error));
  adw_toast_set_use_markup (toast, FALSE);
  adw_toast_set_timeout (toast, 5);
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

  if (page == NULL || overlay == NULL || message == NULL ||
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

GtkWidget *
nuvashalauncher_ui_append_popover_button (GtkBox *box, const char *label,
                                          GCallback cb, gpointer user_data)
{
  GtkWidget *btn = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (btn, "flat");
  gtk_widget_set_halign (btn, GTK_ALIGN_FILL);
  g_signal_connect (btn, "clicked", cb, user_data);
  gtk_box_append (box, btn);
  return btn;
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
      heading, _("Minecraft will close. You’ll lose any "
                 "unsaved progress.")));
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

static void
on_cancel_download_response (GObject *source, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GCancellable) cancellable = user_data;
  const char *response = adw_alert_dialog_choose_finish (ADW_ALERT_DIALOG (source), result);
  if (g_strcmp0 (response, "stop") == 0)
    g_cancellable_cancel (cancellable);
}

void
nuvashalauncher_ui_confirm_cancel_download (GtkWidget *widget, const char *ns, const char *key)
{
  GCancellable *cancellable = nuvashalauncher_downloads_ref_active_cancellable (ns, key);
  if (cancellable == NULL)
    return;

  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("Cancel download?"), NULL));
  adw_alert_dialog_add_responses (dialog, "keep", _("Keep downloading"),
                                  "stop", _("Cancel download"), NULL);
  adw_alert_dialog_set_close_response (dialog, "keep");
  adw_alert_dialog_set_default_response (dialog, "keep");
  adw_alert_dialog_set_response_appearance (dialog, "stop", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_choose (dialog, widget, NULL, on_cancel_download_response, cancellable);
}

AdwAlertDialog *
nuvashalauncher_ui_install_dialog (const char *heading, GString *body)
{
  while (body->len > 0 && body->str[body->len - 1] == '\n')
    g_string_truncate (body, body->len - 1);

  return nuvashalauncher_ui_action_dialog (heading, body->str, "install", _("Install"),
                                          ADW_RESPONSE_SUGGESTED);
}

AdwAlertDialog *
nuvashalauncher_ui_action_dialog (const char *heading, const char *body,
                                 const char *response, const char *label,
                                 AdwResponseAppearance appearance)
{
  AdwAlertDialog *alert =
    ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, body));

  adw_alert_dialog_set_heading_use_markup (alert, FALSE);
  adw_alert_dialog_set_body_use_markup (alert, FALSE);
  adw_alert_dialog_add_response (alert, "cancel", _("Cancel"));
  adw_alert_dialog_add_response (alert, response, label);
  adw_alert_dialog_set_response_appearance (alert, response, appearance);
  adw_alert_dialog_set_default_response (alert, "cancel");
  adw_alert_dialog_set_close_response (alert, "cancel");
  return alert;
}

GtkBox *
nuvashalauncher_ui_append_row_labels (GtkBox *card, GtkLabel **title, GtkLabel **subtitle)
{
  GtkBox *labels = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 2));
  gtk_widget_set_hexpand (GTK_WIDGET (labels), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (labels), GTK_ALIGN_CENTER);

  *title = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (*title, 0.0f);
  gtk_label_set_ellipsize (*title, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (*title), "heading");

  *subtitle = GTK_LABEL (gtk_label_new (NULL));
  gtk_label_set_xalign (*subtitle, 0.0f);
  gtk_label_set_lines (*subtitle, 2);
  gtk_label_set_wrap (*subtitle, TRUE);
  gtk_label_set_ellipsize (*subtitle, PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (GTK_WIDGET (*subtitle), "caption");
  gtk_widget_add_css_class (GTK_WIDGET (*subtitle), "dim-label");

  gtk_box_append (labels, GTK_WIDGET (*title));
  gtk_box_append (labels, GTK_WIDGET (*subtitle));
  gtk_box_append (card, GTK_WIDGET (labels));
  return labels;
}

void
nuvashalauncher_ui_update_search_filter (GtkSearchEntry *entry, char **needle, GtkCustomFilter *filter)
{
  const char *query = entry != NULL
    ? gtk_editable_get_text (GTK_EDITABLE (entry))
    : "";

  g_clear_pointer (needle, g_free);
  if (query != NULL && *query != '\0')
    *needle = g_utf8_casefold (query, -1);

  if (filter != NULL)
    gtk_filter_changed (GTK_FILTER (filter), GTK_FILTER_CHANGE_DIFFERENT);
}

void
nuvashalauncher_ui_set_search_visible (GtkWidget *page, GtkSearchEntry *entry,
                                       AdwClamp *clamp, gboolean visible)
{
  if (entry == NULL)
    return;

  gtk_widget_set_visible (GTK_WIDGET (entry), visible);
  if (clamp != NULL)
    gtk_widget_set_visible (GTK_WIDGET (clamp), visible);
  if (visible)
    gtk_widget_grab_focus (GTK_WIDGET (entry));
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (entry), "");
      gtk_widget_grab_focus (page);
    }
}

void
nuvashalauncher_ui_attach_header_search (AdwHeaderBar *header, GtkSearchEntry *entry,
                                         AdwClamp **clamp)
{
  if (*clamp == NULL)
    {
      *clamp = ADW_CLAMP (g_object_ref_sink (adw_clamp_new ()));
      adw_clamp_set_maximum_size (*clamp, 460);
      gtk_widget_set_hexpand (GTK_WIDGET (*clamp), TRUE);
    }

  adw_clamp_set_child (*clamp, GTK_WIDGET (entry));
  gtk_widget_set_visible (GTK_WIDGET (*clamp),
                          gtk_widget_get_visible (GTK_WIDGET (entry)));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (*clamp));
}

char *
nuvashalauncher_ui_format_duration (guint64 seconds, const char *zero_text)
{
  guint64 minutes = seconds / 60;

  if (seconds == 0)
    return g_strdup (zero_text);
  if (minutes == 0)
    return g_strdup (_("Less than a minute"));
  if (minutes < 60)
    return g_strdup_printf (_("%llu min"), (unsigned long long) minutes);

  return g_strdup_printf (_("%llu h %llu min"),
                          (unsigned long long) (minutes / 60),
                          (unsigned long long) (minutes % 60));
}

char *
nuvashalauncher_ui_format_timestamp (gint64 unix_seconds, gboolean include_time, const char *never_text)
{
  if (unix_seconds <= 0)
    return g_strdup (never_text);

  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local (unix_seconds);
  if (dt == NULL)
    return g_strdup (never_text);

  if (include_time)
    {
      g_autoptr (GDateTime) now = g_date_time_new_now_local ();
      g_autofree char *time_str = g_date_time_format (dt, "%H:%M");

      if (now != NULL &&
          g_date_time_get_year (dt) == g_date_time_get_year (now) &&
          g_date_time_get_day_of_year (dt) == g_date_time_get_day_of_year (now))
        return g_strdup_printf (_("Today, %s"), time_str);

      return g_date_time_format (dt, "%Y-%m-%d %H:%M");
    }

  return g_date_time_format (dt, "%Y-%m-%d");
}
