/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "main-window-private.h"
#include "ui-feedback.h"
#include "cache.h"
#include "create-instance-dialog.h"
#include "download-modpack-dialog.h"
#include "i18n.h"
#include "task.h"

static void
on_create_instance (GSimpleAction *action G_GNUC_UNUSED,
                    GVariant      *parameter G_GNUC_UNUSED,
                    gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
  NuvashaLauncherCreateInstanceDialog *dialog =
    nuvashalauncher_create_instance_dialog_new (self->model->manager, self->model->settings);

  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (self));
}

static void
on_download_modpack (GSimpleAction *action G_GNUC_UNUSED,
                     GVariant      *parameter G_GNUC_UNUSED,
                     gpointer       user_data)
{
  NuvashaLauncherMainWindow *self = NUVASHALAUNCHER_MAIN_WINDOW (user_data);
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
      if (error != NULL &&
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
        nuvashalauncher_ui_show_toast (GTK_WIDGET (self),
                                       GTK_WIDGET (self->ui.toast_overlay),
                                       _("The selected modpack file is not local."));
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
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_dialog_set_title (dialog, _("Import modpack"));
  g_autoptr (GFile) home = g_file_new_for_path (g_get_home_dir ());
  gtk_file_dialog_set_initial_folder (dialog, home);
  gtk_file_filter_set_name (filter, _("Modrinth modpacks (*.mrpack)"));
  gtk_file_filter_add_suffix (filter, "mrpack");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_open (dialog,
                        GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL,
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
                                         "com.github.NuvashaLauncher.NuvashaLauncher");
  adw_about_dialog_set_version (ADW_ABOUT_DIALOG (dialog), NUVASHALAUNCHER_VERSION);
  adw_about_dialog_set_developer_name (ADW_ABOUT_DIALOG (dialog), "aKpobzwviq");
  adw_about_dialog_set_developers (ADW_ABOUT_DIALOG (dialog), authors);
  adw_about_dialog_set_designers (ADW_ABOUT_DIALOG (dialog), authors);
  adw_about_dialog_set_artists (ADW_ABOUT_DIALOG (dialog), authors);
  adw_about_dialog_set_translator_credits (ADW_ABOUT_DIALOG (dialog), _("translator-credits"));
  adw_about_dialog_set_comments (ADW_ABOUT_DIALOG (dialog),
                                 _("Minecraft launcher for Linux"));
  adw_about_dialog_set_website (ADW_ABOUT_DIALOG (dialog),
                                "https://github.com/NuvashaLauncher/NuvashaLauncher");
  adw_about_dialog_set_issue_url (ADW_ABOUT_DIALOG (dialog),
                                  "https://github.com/NuvashaLauncher/NuvashaLauncher/issues");
  adw_about_dialog_set_support_url (ADW_ABOUT_DIALOG (dialog),
                                   "https://github.com/NuvashaLauncher/NuvashaLauncher#readme");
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
      "Minecraft is a trademark of Mojang AB. The launcher is developed independently and is not affiliated with Mojang Studios or Microsoft."));

  adw_about_dialog_add_legal_section (
    ADW_ABOUT_DIALOG (dialog),
    _("Modrinth & mod loaders"),
    NULL,
    GTK_LICENSE_CUSTOM,
    _("Modpacks, mods, resource packs, and shaders are hosted by Modrinth and created by their respective authors.\n\n"
      "Mod loaders are developed independently by the Fabric, Quilt, Forge, and NeoForge projects."));

  adw_about_dialog_add_legal_section (
    ADW_ABOUT_DIALOG (dialog),
    _("AppStream metadata"),
    "© 2026 aKpobzwviq",
    GTK_LICENSE_CUSTOM,
    _("The AppStream metadata (descriptions, summaries, and release notes) is released under the Creative Commons CC0 1.0 Universal Public Domain Dedication."));

  adw_dialog_set_title (dialog, _("About Nuvasha Launcher"));

  adw_dialog_present (dialog, GTK_WIDGET (self));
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

  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Keyboard shortcuts"), "<primary>question"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Create instance"), "<primary>n"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Preferences"), "<primary>comma"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Quit"), "<primary>q"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Delete selected"), "Delete"));
  adw_shortcuts_section_add (
    general, adw_shortcuts_item_new (_("Search"), "<primary>f"));

  adw_shortcuts_dialog_add (ADW_SHORTCUTS_DIALOG (dialog), general);
  adw_dialog_present (dialog, GTK_WIDGET (self));
}

const GActionEntry window_entries[] = {
  { .name = "create-instance", .activate = on_create_instance },
  { .name = "download-modpack", .activate = on_download_modpack },
  { .name = "import-modpack", .activate = on_import_modpack },
  { .name = "settings", .activate = on_settings },
  { .name = "shortcuts", .activate = on_shortcuts },
  { .name = "about", .activate = on_about },
};

GMenu *
create_add_menu (void)
{
  GMenu *menu = g_menu_new ();

  g_menu_append (menu, _("Create instance"), "win.create-instance");
  g_menu_append (menu, _("Download modpack"), "win.download-modpack");
  g_menu_append (menu, _("Import modpack…"), "win.import-modpack");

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

  g_menu_append (rest, _("Keyboard shortcuts"), "win.shortcuts");
  g_menu_append (rest, _("About Nuvasha Launcher"), "win.about");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (rest));

  return g_steal_pointer (&menu);
}

/* GtkPopoverMenu builds its item widgets itself and ignores any
 * "tooltip-text" item attribute, so the tooltip of an entry is attached
 * to the item widget after the popover was built. */
void
set_menu_item_tooltip (GtkWidget  *root,
                       const char *label_text,
                       const char *tooltip)
{
  for (GtkWidget *child = gtk_widget_get_first_child (root);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      if (GTK_IS_LABEL (child) &&
          g_strcmp0 (gtk_label_get_text (GTK_LABEL (child)), label_text) == 0)
        {
          /* The label sits directly inside the menu item. */
          GtkWidget *item = gtk_widget_get_parent (child);

          if (item != NULL)
            gtk_widget_set_tooltip_text (item, tooltip);

          return;
        }

      set_menu_item_tooltip (child, label_text, tooltip);
    }
}

const guint window_entries_count = G_N_ELEMENTS (window_entries);
