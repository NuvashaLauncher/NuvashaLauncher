#include <gio/gio.h>
#include <glib.h>
#include <gtk/gtk.h>
#include "dialogs/create-instance-dialog.h"
#include "instance/instance-manager.h"
#include "dialogs/java-downloader-dialog.h"
#include "dialogs/offline-account-dialog.h"
#include "util/settings.h"
#include "dialogs/sign-in-dialog.h"
#include "widgets/filter-entry.h"
#include "widgets/modrinth-browser-ui.h"

static void
test_templates_are_bundled (void)
{
  const char *directory = "/io/github/nuvashalauncher/nuvashalauncher/ui";
  g_autoptr (GError) error = NULL;
  g_auto (GStrv) names = g_resources_enumerate_children (
    directory, G_RESOURCE_LOOKUP_FLAGS_NONE, &error);

  g_assert_no_error (error);
  g_assert_nonnull (names);

  for (guint i = 0; names[i] != NULL; i++)
    {
      g_autofree char *path = g_build_filename (directory, names[i], NULL);
      g_autoptr (GBytes) bytes = NULL;

      g_assert_true (g_str_has_suffix (names[i], ".ui"));
      bytes = g_resources_lookup_data (path, G_RESOURCE_LOOKUP_FLAGS_NONE,
                                       &error);
      g_assert_no_error (error);
      g_assert_nonnull (bytes);
      g_assert_cmpuint (g_bytes_get_size (bytes), >, 0);
    }

  /* The resource directory must contain the complete current UI inventory,
   * not just an empty directory that happens to enumerate successfully. */
  g_assert_cmpuint (g_strv_length (names), >, 0);
}

static void
test_builder_templates_parse (void)
{
  g_type_ensure (NUVASHALAUNCHER_TYPE_FILTER_ENTRY);
  static const char *paths[] = {
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-import.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-browser-toolbar.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-browser-states.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-optional.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-error.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/instance-settings-page.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/instance-stats-page.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/installed-file-details-dialog.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-picker-footer.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/content-page-views.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/instance-row.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/installed-content-row.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/catalog-row.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/world-row.ui",
    "/io/github/nuvashalauncher/nuvashalauncher/ui/server-row.ui",
  };

  for (guint i = 0; i < G_N_ELEMENTS (paths); i++)
    {
      g_autoptr (GError) error = NULL;
      g_autoptr (GtkBuilder) builder = gtk_builder_new ();

      g_assert_true (gtk_builder_add_from_resource (builder, paths[i], &error));
      g_assert_no_error (error);
      g_assert_nonnull (builder);
    }
}

static void
on_css_parsing_error (GtkCssProvider *provider G_GNUC_UNUSED,
                      GtkCssSection  *section G_GNUC_UNUSED,
                      GError         *error,
                      gpointer        user_data)
{
  GError **out_error = user_data;

  if (*out_error == NULL && error != NULL)
    *out_error = g_error_copy (error);
}

static void
test_stylesheet_parses (void)
{
  GtkCssProvider *provider = gtk_css_provider_new ();
  g_autoptr (GError) css_error = NULL;

  g_signal_connect (provider, "parsing-error",
                    G_CALLBACK (on_css_parsing_error), &css_error);
  gtk_css_provider_load_from_resource (
    provider, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  g_assert_no_error (css_error);
  g_assert_true (GTK_IS_CSS_PROVIDER (provider));

  g_object_unref (provider);
}

static void
test_custom_templates_instantiate (void)
{
  g_autoptr (NuvashaLauncherOfflineAccountDialog) offline =
    g_object_ref_sink (nuvashalauncher_offline_account_dialog_new ());
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (NULL);
  g_autoptr (NuvashaLauncherSettings) settings = nuvashalauncher_settings_new ();
  g_autoptr (NuvashaLauncherCreateInstanceDialog) create =
    g_object_ref_sink (nuvashalauncher_create_instance_dialog_new (manager, settings));
  g_autoptr (NuvashaLauncherSignInDialog) sign_in =
    g_object_ref_sink (nuvashalauncher_sign_in_dialog_new ());
  g_autoptr (NuvashaLauncherJavaDownloaderDialog) java_dl =
    g_object_ref_sink (nuvashalauncher_java_downloader_dialog_new (NULL, 0));

  g_assert_true (NUVASHALAUNCHER_IS_OFFLINE_ACCOUNT_DIALOG (offline));
  g_assert_true (NUVASHALAUNCHER_IS_CREATE_INSTANCE_DIALOG (create));
  g_assert_true (NUVASHALAUNCHER_IS_SIGN_IN_DIALOG (sign_in));
  g_assert_true (NUVASHALAUNCHER_IS_JAVA_DOWNLOADER_DIALOG (java_dl));
  g_assert_cmpint (adw_dialog_get_content_width (ADW_DIALOG (java_dl)), ==, 420);
  g_assert_cmpint (adw_dialog_get_content_height (ADW_DIALOG (java_dl)), ==, 440);
  g_assert_true (GTK_IS_WIDGET (offline));
}

static void
test_sign_in_code_fits_narrow_dialog (void)
{
  g_autoptr (NuvashaLauncherSignInDialog) dialog = g_object_ref_sink (
    g_object_new (NUVASHALAUNCHER_TYPE_SIGN_IN_DIALOG, NULL));
  GtkWidget *body = GTK_WIDGET (gtk_widget_get_template_child (
    GTK_WIDGET (dialog), NUVASHALAUNCHER_TYPE_SIGN_IN_DIALOG, "body"));
  const struct {
    const char *id;
    const char *text;
  } labels[] = {
    { "instruction_label", NULL },
    { "code_label", "ABCD-EFGH" },
    { "uri_label", "https://www.microsoft.com/link?verification=abcdefghijklmnopqrstuvwxyz0123456789" },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (labels); i++)
    {
      GtkLabel *label = GTK_LABEL (gtk_widget_get_template_child (
        GTK_WIDGET (dialog), NUVASHALAUNCHER_TYPE_SIGN_IN_DIALOG, labels[i].id));
      if (labels[i].text != NULL)
        gtk_label_set_text (label, labels[i].text);
      gtk_widget_set_visible (GTK_WIDGET (label), TRUE);
      g_assert_cmpint (gtk_label_get_justify (label), ==, GTK_JUSTIFY_CENTER);
    }

  int minimum_width = 0;
  gtk_widget_measure (body, GTK_ORIENTATION_HORIZONTAL, -1, &minimum_width, NULL, NULL, NULL);
  g_assert_cmpint (minimum_width, <=, 320);
}

static GtkWidget *
find_picker_widget (GtkWidget *root, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (root, type))
    return root;

  for (GtkWidget *child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_picker_widget (child, type);
      if (match != NULL)
        return match;
    }
  return NULL;
}

static GtkWidget *
find_labeled_button (GtkWidget *root, const char *label)
{
  if (GTK_IS_BUTTON (root) && g_strcmp0 (gtk_button_get_label (GTK_BUTTON (root)), label) == 0)
    return root;
  for (GtkWidget *child = gtk_widget_get_first_child (root); child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *match = find_labeled_button (child, label);
      if (match != NULL)
        return match;
    }
  return NULL;
}

static GtkWidget *
build_test_version_row (NuvashaLauncherCatalogVersion *version)
{
  GtkWidget *row = adw_action_row_new ();
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), version->version_id);
  adw_action_row_set_subtitle (ADW_ACTION_ROW (row), version->version_id);
  return row;
}

static void
record_selected_version (GtkButton *button G_GNUC_UNUSED,
                         NuvashaLauncherCatalogVersion *version, gpointer data)
{
  const char **selected = data;
  *selected = version->version_id;
}

static void
test_picker_installs_only_selected_version (void)
{
  g_autoptr (AdwDialog) dialog = g_object_ref_sink (adw_dialog_new ());
  g_autoptr (GPtrArray) versions = g_ptr_array_new ();
  NuvashaLauncherCatalogVersion installed = { .version_id = "installed" };
  g_autofree char *long_name = g_strnfill (500, 'W');
  NuvashaLauncherCatalogVersion available = { .version_id = long_name };
  adw_dialog_set_title (dialog, long_name);
  const char *selected = NULL;
  g_ptr_array_add (versions, &installed);
  g_ptr_array_add (versions, &available);

  nuvashalauncher_modrinth_version_picker_populate (dialog, versions, installed.version_id, TRUE,
    build_test_version_row, record_selected_version, &selected, NULL);
  GtkWidget *root = adw_dialog_get_child (dialog);
  GtkListBox *list = GTK_LIST_BOX (find_picker_widget (root, GTK_TYPE_LIST_BOX));
  GtkListBoxRow *first = gtk_list_box_get_row_at_index (list, 0);
  GtkListBoxRow *second = gtk_list_box_get_row_at_index (list, 1);
  GtkWidget *button = find_labeled_button (root, "Update");
  g_assert_nonnull (button);

  int minimum_width;
  gtk_widget_measure (root, GTK_ORIENTATION_HORIZONTAL, -1, &minimum_width, NULL, NULL, NULL);
  g_assert_cmpint (minimum_width, <=, 420);
  g_assert_cmpint (g_utf8_strlen (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (second)), -1), ==, 36);
  g_assert_cmpint (g_utf8_strlen (adw_action_row_get_subtitle (ADW_ACTION_ROW (second)), -1), ==, 36);
  g_assert_true (g_str_has_suffix (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (second)), "…"));
  g_assert_true (g_str_has_suffix (adw_action_row_get_subtitle (ADW_ACTION_ROW (second)), "…"));
  g_assert_true (g_str_has_prefix (gtk_widget_get_tooltip_text (GTK_WIDGET (second)), long_name));
  g_assert_cmpint (adw_action_row_get_title_lines (ADW_ACTION_ROW (second)), ==, 1);
  g_assert_cmpint (adw_action_row_get_subtitle_lines (ADW_ACTION_ROW (second)), ==, 1);
  GtkWidget *header = find_picker_widget (root, ADW_TYPE_HEADER_BAR);
  GtkWidget *title = adw_header_bar_get_title_widget (ADW_HEADER_BAR (header));
  g_assert_cmpint (g_utf8_strlen (gtk_label_get_text (GTK_LABEL (title)), -1), ==, 36);
  g_assert_true (g_str_has_suffix (gtk_label_get_text (GTK_LABEL (title)), "…"));
  g_assert_cmpstr (gtk_widget_get_tooltip_text (title), ==, long_name);
  g_assert_cmpint (gtk_label_get_ellipsize (GTK_LABEL (title)), ==, PANGO_ELLIPSIZE_END);

  g_assert_null (find_picker_widget (GTK_WIDGET (second), GTK_TYPE_BUTTON));
  g_assert_false (gtk_widget_get_sensitive (button));
  gtk_list_box_select_row (list, first);
  g_assert_false (gtk_widget_get_sensitive (button));
  gtk_list_box_select_row (list, second);
  g_assert_true (gtk_widget_get_sensitive (button));
  g_signal_emit_by_name (button, "clicked");
  g_assert_cmpstr (selected, ==, available.version_id);
  nuvashalauncher_modrinth_version_picker_set_working (dialog, TRUE);
  g_assert_false (gtk_widget_get_sensitive (GTK_WIDGET (list)));
  nuvashalauncher_modrinth_version_picker_mark_installed (dialog, available.version_id, TRUE);
  nuvashalauncher_modrinth_version_picker_set_working (dialog, FALSE);
  g_assert_false (gtk_widget_get_sensitive (button));

  g_autoptr (AdwDialog) fresh = g_object_ref_sink (adw_dialog_new ());
  nuvashalauncher_modrinth_version_picker_populate (fresh, versions, NULL, FALSE,
    build_test_version_row, record_selected_version, &selected, NULL);
  g_assert_nonnull (find_labeled_button (adw_dialog_get_child (fresh), "Install"));
}

static void
test_mobile_narrow_layouts_fit (void)
{
  const int mobile_width = 360;
  static const struct {
    const char *resource;
    const char *root_id;
  } layouts[] = {
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/instance-row.ui", "root" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/installed-content-row.ui", "root" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/catalog-row.ui", "card" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/world-row.ui", "root" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/server-row.ui", "root" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/instance-stats-page.ui", "page" },
    { "/io/github/nuvashalauncher/nuvashalauncher/ui/modpack-picker-footer.ui", "footer" },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (layouts); i++)
    {
      g_autoptr (GtkBuilder) builder = gtk_builder_new_from_resource (layouts[i].resource);
      GtkWidget *root = GTK_WIDGET (gtk_builder_get_object (builder, layouts[i].root_id));
      int min_width = 0;

      g_assert_nonnull (root);
      gtk_widget_measure (root, GTK_ORIENTATION_HORIZONTAL, -1, &min_width, NULL, NULL, NULL);
      g_assert_cmpint (min_width, <=, mobile_width);
    }

  g_autoptr (NuvashaLauncherOfflineAccountDialog) offline =
    g_object_ref_sink (nuvashalauncher_offline_account_dialog_new ());
  g_autoptr (NuvashaLauncherSignInDialog) sign_in =
    g_object_ref_sink (nuvashalauncher_sign_in_dialog_new ());
  GtkWidget *dialogs[] = {
    adw_dialog_get_child (ADW_DIALOG (offline)),
    adw_dialog_get_child (ADW_DIALOG (sign_in)),
  };
  for (gsize i = 0; i < G_N_ELEMENTS (dialogs); i++)
    {
      int min_width = 0;
      g_assert_nonnull (dialogs[i]);
      gtk_widget_measure (dialogs[i], GTK_ORIENTATION_HORIZONTAL, -1, &min_width, NULL, NULL, NULL);
      g_assert_cmpint (min_width, <=, mobile_width);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ())
    return 77;
  g_test_add_func ("/ui/templates-are-bundled", test_templates_are_bundled);
  g_test_add_func ("/ui/templates-parse", test_builder_templates_parse);
  g_test_add_func ("/ui/stylesheet-parses", test_stylesheet_parses);
  g_test_add_func ("/ui/custom-templates-instantiate",
                   test_custom_templates_instantiate);
  g_test_add_func ("/ui/sign-in-code-fits-narrow-dialog",
                   test_sign_in_code_fits_narrow_dialog);
  g_test_add_func ("/ui/picker-installs-only-selected-version", test_picker_installs_only_selected_version);
  g_test_add_func ("/ui/mobile-narrow-layouts-fit", test_mobile_narrow_layouts_fit);
  return g_test_run ();
}
