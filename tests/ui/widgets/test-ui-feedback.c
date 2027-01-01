/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "dialogs/offline-account-dialog.h"
#include "widgets/ui-feedback.h"

static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_type (child, type);
      if (match != NULL)
        return match;
    }
  return NULL;
}

static gboolean
has_visible_label (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_visible (widget) &&
      g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
    return TRUE;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    if (has_visible_label (child, text))
      return TRUE;
  return FALSE;
}

static void
test_error_widgets (void)
{
  if (!gtk_init_check ())
    {
      g_test_skip ("No display");
      return;
    }

  g_autoptr (GtkWidget) label = g_object_ref_sink (gtk_label_new (NULL));
  gtk_widget_set_visible (label, FALSE);
  g_autoptr (GError) error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                                                  "<b>literal diagnostic</b>");
  nuvashalauncher_ui_error_label (GTK_LABEL (label), error);
  g_assert_true (gtk_widget_get_visible (label));
  g_assert_false (gtk_label_get_use_markup (GTK_LABEL (label)));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (label), ==, error->message);

  g_autoptr (NuvashaLauncherOfflineAccountDialog) dialog = g_object_ref_sink (
    nuvashalauncher_offline_account_dialog_new ());
  GtkWidget *content = adw_dialog_get_child (ADW_DIALOG (dialog));
  GtkWidget *entry = find_type (content, ADW_TYPE_ENTRY_ROW);
  g_assert_nonnull (entry);
  gtk_editable_set_text (GTK_EDITABLE (entry), "a!");
  g_assert_true (has_visible_label (content, "The name must be 3 to 16 characters long."));
  gtk_editable_set_text (GTK_EDITABLE (entry), "Valid_Name");
  g_assert_false (has_visible_label (content, "The name must be 3 to 16 characters long."));
}

static void
test_install_dialog (void)
{
  if (!gtk_init_check ())
    {
      g_test_skip ("No display");
      return;
    }

  g_autoptr (GString) body = g_string_new ("<file>\n\n");
  g_autoptr (AdwAlertDialog) alert = g_object_ref_sink (
    nuvashalauncher_ui_install_dialog ("<project>", body));
  g_assert_false (adw_alert_dialog_get_heading_use_markup (alert));
  g_assert_false (adw_alert_dialog_get_body_use_markup (alert));
  g_assert_cmpstr (adw_alert_dialog_get_body (alert), ==, "<file>");
  g_assert_cmpstr (adw_alert_dialog_get_default_response (alert), ==, "cancel");
  g_assert_cmpstr (adw_alert_dialog_get_close_response (alert), ==, "cancel");
  g_assert_true (adw_alert_dialog_has_response (alert, "install"));
}

static void
test_delete_dialog (void)
{
  if (!gtk_init_check ())
    {
      g_test_skip ("No display");
      return;
    }

  g_autoptr (AdwAlertDialog) dialog =
    g_object_ref_sink (nuvashalauncher_ui_delete_dialog_new ("<name>", "A & B"));
  g_assert_false (adw_alert_dialog_get_heading_use_markup (dialog));
  g_assert_false (adw_alert_dialog_get_body_use_markup (dialog));
  g_assert_cmpstr (adw_alert_dialog_get_default_response (dialog), ==, "cancel");
  g_assert_cmpstr (adw_alert_dialog_get_close_response (dialog), ==, "cancel");
  g_assert_cmpint (adw_alert_dialog_get_response_appearance (dialog, "delete"),
                   ==, ADW_RESPONSE_DESTRUCTIVE);
}

static void
test_file_choices (void)
{
  if (!gtk_init_check ())
    {
      g_test_skip ("No display");
      return;
    }
  g_autoptr (AdwAlertDialog) dialog = g_object_ref_sink (nuvashalauncher_ui_action_dialog (
    "Choose", NULL, "review", "Review", ADW_RESPONSE_DEFAULT));
  GtkBox *box = nuvashalauncher_ui_file_choices (dialog);
  GtkCheckButton *first = nuvashalauncher_ui_add_file_choice (box, "a_b & <c>.jar");
  GtkCheckButton *second = nuvashalauncher_ui_add_file_choice (box, "á.jar");
  g_assert_true (has_visible_label (GTK_WIDGET (first), "a_b & <c>.jar"));
  gtk_check_button_set_active (first, TRUE);
  gtk_check_button_set_active (second, TRUE);
  g_assert_true (gtk_check_button_get_active (first));
  gtk_check_button_set_active (second, FALSE);
  gtk_check_button_set_group (second, first);
  gtk_check_button_set_active (second, TRUE);
  g_assert_false (gtk_check_button_get_active (first));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/choices/files", test_file_choices);
  g_test_add_func ("/errors/widgets", test_error_widgets);
  g_test_add_func ("/install/dialog", test_install_dialog);
  g_test_add_func ("/delete/dialog", test_delete_dialog);
  return g_test_run ();
}
