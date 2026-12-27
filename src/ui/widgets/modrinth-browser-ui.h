/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Shared virtualized Modrinth project card list view, row item GObject,
 * selection helpers, and subtitle formatting used by both the content browser
 * and the modpack browser. */

#ifndef NUVASHALAUNCHER_MODRINTH_BROWSER_UI_H
#define NUVASHALAUNCHER_MODRINTH_BROWSER_UI_H

#include "modrinth/modrinth.h"

#include <adwaita.h>
#include <gtk/gtk.h>

G_BEGIN_DECLS

void nuvashalauncher_browser_append_heading (GtkBox *box, const char *text);
void nuvashalauncher_browser_append_categories (GtkBox *box, GPtrArray *categories,
                                               gboolean curseforge, GCallback toggled, gpointer owner);
gboolean nuvashalauncher_browser_toggle_category (GtkCheckButton *button, GPtrArray *values);
void nuvashalauncher_browser_set_filter (GPtrArray *values, const char *value, gboolean active);

void nuvashalauncher_modrinth_add_version_badge (AdwActionRow *row, const char *type);

#define NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM \
  (nuvashalauncher_modrinth_row_item_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherModrinthRowItem,
                      nuvashalauncher_modrinth_row_item,
                      NUVASHALAUNCHER, MODRINTH_ROW_ITEM, GObject)

NuvashaLauncherModrinthRowItem *nuvashalauncher_modrinth_row_item_new (
  NuvashaLauncherCatalogProject *project,
  gboolean                        selected);

void nuvashalauncher_modrinth_row_item_set_selected (
  NuvashaLauncherModrinthRowItem *self,
  gboolean                        selected);

typedef void (*NuvashaLauncherModrinthRowToggleFunc) (
  NuvashaLauncherCatalogProject *project,
  gboolean                        selected,
  gpointer                        user_data);

typedef void (*NuvashaLauncherModrinthRowVersionsFunc) (
  NuvashaLauncherCatalogProject *project,
  gpointer                        user_data);

/* Creates a virtualized GtkListView backed by @store (which must hold
 * NuvashaLauncherModrinthRowItem instances). When @clamp_max_width > 0 each
 * row card is wrapped in an AdwClamp of that maximum width. */
GtkListView *nuvashalauncher_modrinth_list_view_new (
  GListStore                             *store,
  int                                     clamp_max_width,
  NuvashaLauncherModrinthRowToggleFunc    on_toggle,
  NuvashaLauncherModrinthRowVersionsFunc  on_versions,
  GObject                                *owner);

/* Inserts or removes @project in @selected_projects (creating the table on
 * demand). */
void nuvashalauncher_modrinth_selection_set (
  GHashTable                     **selected_projects,
  NuvashaLauncherCatalogProject  *project,
  gboolean                         selected);

/* Clears @selected_projects and unchecks every item currently in @store. */
void nuvashalauncher_modrinth_selection_clear (
  GHashTable *selected_projects,
  GListStore *store);

/* Returns a newly allocated GPtrArray of deep-copied selected projects, or
 * NULL when nothing is selected. */
GPtrArray *nuvashalauncher_modrinth_selection_collect (
  GHashTable *selected_projects);

/* Folds runs of whitespace/newlines in @text into single spaces for 2-line
 * card subtitles. */
char *nuvashalauncher_modrinth_format_one_line (const char *text);

typedef GtkWidget *(*NuvashaLauncherModrinthVersionRowFunc) (
  NuvashaLauncherCatalogVersion *version);
typedef void (*NuvashaLauncherModrinthVersionInstallFunc) (
  GtkButton *button, NuvashaLauncherCatalogVersion *version, gpointer user_data);

/* Opens a modal AdwDialog with a loading spinner for picking a Modrinth
 * version. Returns NULL if @active_slot already points to an open picker.
 * Closing the dialog cancels @cancellable and clears *@active_slot. */
char *nuvashalauncher_modrinth_modpack_version_title (const NuvashaLauncherCatalogVersion *version);

AdwDialog *nuvashalauncher_modrinth_version_picker_open (
  GtkWidget    *parent,
  const char   *title,
  GCancellable *cancellable,
  AdwDialog   **active_slot);

/* Replaces the picker dialog's content with an empty-state AdwStatusPage. */
void nuvashalauncher_modrinth_version_picker_show_empty (
  AdwDialog  *dialog,
  const char *icon_name,
  const char *title);

GtkScrolledWindow *nuvashalauncher_modrinth_version_picker_set_list (
  AdwDialog *dialog, GtkListBox *list);

/* Populates a single-selection list in batches, with one Install action. */
void nuvashalauncher_modrinth_version_picker_populate (
  AdwDialog *dialog, GPtrArray *versions, const char *installed_id, gboolean updates_existing,
  NuvashaLauncherModrinthVersionRowFunc build_row,
  NuvashaLauncherModrinthVersionInstallFunc install,
  gpointer user_data, GDestroyNotify destroy_data);

void nuvashalauncher_modrinth_version_picker_set_working (AdwDialog *dialog, gboolean working);
void nuvashalauncher_modrinth_version_picker_mark_installed (
  AdwDialog *dialog, const char *version_id, gboolean replace);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODRINTH_BROWSER_UI_H */
