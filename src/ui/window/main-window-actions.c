/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "main-window-private.h"
#include "widgets/ui-feedback.h"
#include "download/cache.h"
#include "dialogs/create-instance-dialog.h"
#include "dialogs/modpack/download-modpack-dialog.h"
#include "util/i18n.h"
#include "util/task.h"

static void
on_create_closed (NuvashaLauncherCreateInstanceDialog *dialog,
                  NuvashaLauncherMainWindow           *self)
{
  NuvashaLauncherInstance *created = nuvashalauncher_create_instance_dialog_get_created (dialog);
  guint position;

  if (created == NULL || self->model == NULL || self->ui.grid_model == NULL)
    return;

  GListStore *instances = nuvashalauncher_instance_manager_get_instances (self->model->manager);
  if (!g_list_store_find (instances, created, &position))
    return;

  /* Clear the filter synchronously before using a position from the full list. */
  GtkEditable *search = GTK_EDITABLE (self->ui.search_entry);
  gtk_editable_set_text (search, "");
  if (self->ui.search_needle != NULL)
    {
      nuvashalauncher_ui_update_search_filter (self->ui.search_entry,
                                              &self->ui.search_needle, self->ui.filter);
      sync_grid_results (self);
    }

  gtk_grid_view_scroll_to (self->ui.instances, position, GTK_LIST_SCROLL_FOCUS, NULL);
}

static void
on_create_instance (GSimpleAction *action G_GNUC_UNUSED,
                    GVariant      *parameter G_GNUC_UNUSED,
                    gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  if (self->model == NULL)
    return;
  NuvashaLauncherCreateInstanceDialog *dialog =
    nuvashalauncher_create_instance_dialog_new (self->model->manager, self->model->settings);

  g_signal_connect_object (dialog, "closed", G_CALLBACK (on_create_closed), self, 0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
on_download_modpack (GSimpleAction *action G_GNUC_UNUSED,
                     GVariant      *parameter G_GNUC_UNUSED,
                     gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  if (self->model == NULL)
    return;
  NuvashaLauncherDownloadModpackDialog *dialog =
    nuvashalauncher_download_modpack_dialog_new (self->model->manager);

  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
on_import_modpack_chosen (GObject *source, GAsyncResult *result,
                          gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file =
    gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, &error);

  if (file == NULL)
    {
      if (self->ui.toast_overlay != NULL && error != NULL &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_CANCELLED) &&
          !g_error_matches (error, GTK_DIALOG_ERROR,
                            GTK_DIALOG_ERROR_DISMISSED))
        nuvashalauncher_ui_error_toast (GTK_WIDGET (self),
                                        GTK_WIDGET (self->ui.toast_overlay),
                                        error);
      g_object_unref (self);
      return;
    }

  {
    g_autofree char *path = g_file_get_path (file);

    if (path == NULL)
      {
        if (self->ui.toast_overlay != NULL)
          nuvashalauncher_ui_show_toast (GTK_WIDGET (self),
                                         GTK_WIDGET (self->ui.toast_overlay),
                                         _("The selected modpack file is not local."));
        g_object_unref (self);
        return;
      }

    if (self->model == NULL)
      {
        g_object_unref (self);
        return;
      }

    nuvashalauncher_main_window_import_file (self, path);
  }

  g_object_unref (self);
}

static void
on_import_modpack (GSimpleAction *action G_GNUC_UNUSED,
                   GVariant *parameter G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_dialog_set_title (dialog, _("Import Modpack"));
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());
  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_filter_set_name (filter, _("Modpacks (*.mrpack, *.zip)"));
  gtk_file_filter_add_suffix (filter, "mrpack");
  gtk_file_filter_add_suffix (filter, "zip");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_modal (dialog, FALSE);
  gtk_file_dialog_open (dialog,
                        NULL,
                        NULL, on_import_modpack_chosen, g_object_ref (self));
}


static void
on_settings (GSimpleAction *action G_GNUC_UNUSED,
             GVariant      *parameter G_GNUC_UNUSED,
             gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwDialog *dialog = main_window_create_settings_dialog (self);

  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_about (GSimpleAction *action G_GNUC_UNUSED,
          GVariant      *parameter G_GNUC_UNUSED,
          gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwDialog *dialog = adw_about_dialog_new ();
  const char *authors[] = { "aKpobzwviq", NULL };
  const char *services[] = {
    "Modrinth API",
    "Mojang & Microsoft Services",
    "FabricMC",
    "QuiltMC",
    "Minecraft Forge",
    "NeoForged",
    NULL
  };

  adw_about_dialog_set_application_name (ADW_ABOUT_DIALOG (dialog),
                                         _("Nuvasha Launcher"));
  adw_about_dialog_set_application_icon (ADW_ABOUT_DIALOG (dialog),
                                         NUVASHALAUNCHER_APP_ID);
  adw_about_dialog_set_version (ADW_ABOUT_DIALOG (dialog), NUVASHALAUNCHER_VERSION);
  adw_about_dialog_set_developer_name (ADW_ABOUT_DIALOG (dialog), "aKpobzwviq");
  adw_about_dialog_set_developers (ADW_ABOUT_DIALOG (dialog), authors);
  adw_about_dialog_set_translator_credits (ADW_ABOUT_DIALOG (dialog), _("translator-credits"));
  adw_about_dialog_set_website (ADW_ABOUT_DIALOG (dialog),
                                "https://nuvashalauncher.github.io/NuvashaLauncher/");
  adw_about_dialog_set_issue_url (ADW_ABOUT_DIALOG (dialog),
                                  "https://github.com/NuvashaLauncher/NuvashaLauncher/issues");
  adw_about_dialog_set_support_url (ADW_ABOUT_DIALOG (dialog),
                                   "https://nuvashalauncher.github.io/NuvashaLauncher/help/troubleshooting.html");
  adw_about_dialog_set_copyright (ADW_ABOUT_DIALOG (dialog),
                                  "© 2026 aKpobzwviq");
  adw_about_dialog_set_license_type (ADW_ABOUT_DIALOG (dialog),
                                     GTK_LICENSE_GPL_3_0_ONLY);

  adw_about_dialog_add_credit_section (ADW_ABOUT_DIALOG (dialog),
                                       _("Services & ecosystem"), services);

  adw_about_dialog_add_legal_section (
    ADW_ABOUT_DIALOG (dialog),
    _("Minecraft disclaimer"),
    NULL,
    GTK_LICENSE_CUSTOM,
    _("NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.\n\n"
      "Minecraft is a trademark of Mojang AB."));

  adw_about_dialog_add_legal_section (
    ADW_ABOUT_DIALOG (dialog),
    _("Modrinth & mod loaders"),
    NULL,
    GTK_LICENSE_CUSTOM,
    _("Modpacks, mods, resource packs, and shaders are hosted by Modrinth and CurseForge and created by their respective authors.\n\n"
      "Mod loaders are developed independently by the Fabric, Quilt, Forge, and NeoForge projects."));

  adw_dialog_set_title (dialog, _("About Nuvasha Launcher"));

  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static void
open_web_help (GtkWindow *window)
{
  g_autoptr (GtkUriLauncher) web = gtk_uri_launcher_new (
    "https://nuvashalauncher.github.io/NuvashaLauncher/help/index.html");
  gtk_uri_launcher_launch (web, window, NULL, NULL, NULL);
}

static void
on_help_opened (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GtkWindow) window = user_data;
  if (g_app_info_launch_default_for_uri_finish (result, &error) ||
      g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  open_web_help (window);
}

static char *
resolve_local_help_dir (const char *help_dirs)
{
  if (help_dirs == NULL || *help_dirs == '\0')
    return NULL;

  g_auto (GStrv) roots = g_strsplit (help_dirs, ":", -1);
  const char *const *langs = g_get_language_names ();

  for (guint l = 0; langs != NULL && langs[l] != NULL; l++)
    {
      for (guint r = 0; roots[r] != NULL; r++)
        {
          if (!g_path_is_absolute (roots[r]))
            continue;
          g_autofree char *candidate = g_build_filename (roots[r], langs[l], NULL);
          g_autofree char *index_page = g_build_filename (candidate, "index.page", NULL);
          if (g_file_test (index_page, G_FILE_TEST_IS_REGULAR))
            return g_steal_pointer (&candidate);
        }
    }

  for (guint r = 0; roots[r] != NULL; r++)
    {
      if (!g_path_is_absolute (roots[r]))
        continue;
      g_autofree char *index_page = g_build_filename (roots[r], "index.page", NULL);
      if (g_file_test (index_page, G_FILE_TEST_IS_REGULAR))
        return g_strdup (roots[r]);
    }

  return NULL;
}

static void
on_help (GSimpleAction *action G_GNUC_UNUSED,
         GVariant      *parameter G_GNUC_UNUSED,
         gpointer       user_data)
{
  /* Yelp can open the built or source help directory before installation. */
  g_autofree char *dir = resolve_local_help_dir (g_getenv ("NUVASHALAUNCHER_HELP_DIR"));
  g_autofree char *local = dir != NULL
    ? g_uri_join (G_URI_FLAGS_NONE, "ghelp", NULL, NULL, -1, dir, NULL, NULL)
    : NULL;
  const char *uri = local ? local : "help:" NUVASHALAUNCHER_APP_ID;

  /* GtkUriLauncher routes through the host OpenURI portal inside Flatpak,
   * which cannot see /app/share/help or the mounted Locale extension.
   * GAppInfo resolves the runtime's org.gnome.Yelp.desktop handler directly,
   * matching GNOME apps such as Papers while passing the activation token. */
  GtkWindow *window = GTK_WINDOW (user_data);
  GdkDisplay *display = gtk_widget_get_display (GTK_WIDGET (window));
  g_autoptr (GdkAppLaunchContext) context =
    gdk_display_get_app_launch_context (display);
  g_app_info_launch_default_for_uri_async (uri,
                                           G_APP_LAUNCH_CONTEXT (context),
                                           NULL,
                                           on_help_opened,
                                           g_object_ref (window));
}

/* The shortcuts the window answers to, in the list the Shortcuts dialog
 * shows and as the accelerators registered at the end of init. */
static void
on_shortcuts (GSimpleAction *action G_GNUC_UNUSED,
              GVariant      *parameter G_GNUC_UNUSED,
              gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  AdwDialog *dialog = adw_shortcuts_dialog_new ();
  AdwShortcutsSection *general = adw_shortcuts_section_new (_("General"));
  AdwShortcutsSection *navigation = adw_shortcuts_section_new (_("Lists & Search"));

  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Create Instance"), "<primary>n"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Preferences"), "<primary>comma"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Keyboard Shortcuts"), "<primary>question"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Help"), "F1"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Quit"), "<primary>q"));

  adw_shortcuts_section_add (
    navigation, adw_shortcuts_item_new (_("Search"), "<primary>f"));
  adw_shortcuts_section_add (
    navigation, adw_shortcuts_item_new (_("Instance Menu"), "<Shift>F10"));

  adw_shortcuts_dialog_add (ADW_SHORTCUTS_DIALOG (dialog), general);
  adw_shortcuts_dialog_add (ADW_SHORTCUTS_DIALOG (dialog), navigation);
  adw_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_search (GSimpleAction *action G_GNUC_UNUSED,
           GVariant      *parameter G_GNUC_UNUSED,
           gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);

  if (gtk_widget_get_mapped (GTK_WIDGET (self->ui.search_entry)))
    {
      gtk_widget_grab_focus (GTK_WIDGET (self->ui.search_entry));
      gtk_editable_select_region (GTK_EDITABLE (self->ui.search_entry), 0, -1);
    }
}

const GActionEntry window_entries[] = {
  { .name = "create-instance", .activate = on_create_instance },
  { .name = "download-modpack", .activate = on_download_modpack },
  { .name = "import-modpack", .activate = on_import_modpack },
  { .name = "search", .activate = on_search },
  { .name = "settings", .activate = on_settings },
  { .name = "shortcuts", .activate = on_shortcuts },
  { .name = "help", .activate = on_help },
  { .name = "about", .activate = on_about },
};

GMenu *
create_add_menu (void)
{
  GMenu *menu = g_menu_new ();

  g_menu_append (menu, _("Create Instance"), "win.create-instance");
  g_menu_append (menu, _("Download Modpack"), "win.download-modpack");
  g_menu_append (menu, _("Import Modpack…"), "win.import-modpack");

  return menu;
}

GMenu *
create_app_menu (void)
{
  g_autoptr (GMenu) menu = g_menu_new ();
  g_autoptr (GMenu) general = g_menu_new ();
  g_autoptr (GMenu) rest = g_menu_new ();

  g_menu_append (general, _("Preferences"), "win.settings");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (general));

  g_menu_append (rest, _("Keyboard Shortcuts"), "win.shortcuts");
  g_menu_append (rest, _("Help"), "win.help");
  g_menu_append (rest, _("About Nuvasha Launcher"), "win.about");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (rest));

  return g_steal_pointer (&menu);
}

const guint window_entries_count = G_N_ELEMENTS (window_entries);
