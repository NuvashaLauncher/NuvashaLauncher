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
    "/io/github/nuvashalauncher/nuvashalauncher/ui/content-page-views.ui",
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
  return g_test_run ();
}
