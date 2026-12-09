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

#define NUVASHALAUNCHER_TYPE_MODRINTH_ROW_ITEM \
  (nuvashalauncher_modrinth_row_item_get_type ())
G_DECLARE_FINAL_TYPE (NuvashaLauncherModrinthRowItem,
                      nuvashalauncher_modrinth_row_item,
                      NUVASHALAUNCHER, MODRINTH_ROW_ITEM, GObject)

NuvashaLauncherModrinthRowItem *nuvashalauncher_modrinth_row_item_new (
  NuvashaLauncherModrinthProject *project,
  gboolean                        selected);

NuvashaLauncherModrinthProject *nuvashalauncher_modrinth_row_item_get_project (
  NuvashaLauncherModrinthRowItem *self);

gboolean nuvashalauncher_modrinth_row_item_get_selected (
  NuvashaLauncherModrinthRowItem *self);

void nuvashalauncher_modrinth_row_item_set_selected (
  NuvashaLauncherModrinthRowItem *self,
  gboolean                        selected);

typedef void (*NuvashaLauncherModrinthRowToggleFunc) (
  NuvashaLauncherModrinthProject *project,
  gboolean                        selected,
  gpointer                        user_data);

typedef void (*NuvashaLauncherModrinthRowVersionsFunc) (
  NuvashaLauncherModrinthProject *project,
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
  NuvashaLauncherModrinthProject  *project,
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

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODRINTH_BROWSER_UI_H */
