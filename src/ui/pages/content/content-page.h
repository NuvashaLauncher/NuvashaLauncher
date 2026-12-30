/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherContentPage: the page of one kind of content of one instance.
 *
 * There is one of these for mods, for resource packs and for shader
 * packs, and the content type is what makes them different: the folder
 * of the instance, whether a loader is asked for, the extensions, the
 * title and the icon. Nothing else is written twice.
 *
 * The page has two halves. Installed is what the instance folder holds,
 * read from the folder itself: it needs no network and keeps working
 * without one, except for the names Modrinth knows a file by. Browse is
 * Modrinth, narrowed to the Minecraft version and the loader of the
 * instance, so nothing incompatible can be offered at all.
 *
 * What a user asks for is installed with the download module, which
 * verifies the bytes against the hash Modrinth published and only then
 * puts the file in place. The dependencies a version requires are
 * fetched and shown before anything is written. */

#ifndef NUVASHALAUNCHER_CONTENT_PAGE_H
#define NUVASHALAUNCHER_CONTENT_PAGE_H

#include <adwaita.h>

#include "content/content-files.h"
#include "instance/instance.h"
#include "launcher/launcher.h"
#include "modrinth/modrinth.h"
#include "util/task.h"

G_BEGIN_DECLS

#define NUVASHALAUNCHER_TYPE_CONTENT_PAGE (nuvashalauncher_content_page_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherContentPage, nuvashalauncher_content_page, NUVASHALAUNCHER, CONTENT_PAGE,
                      GtkBox)

void nuvashalauncher_content_page_reset_for_tab_switch (NuvashaLauncherContentPage *self);
void nuvashalauncher_content_page_attach_header (NuvashaLauncherContentPage *self,
                                                 AdwHeaderBar *header);
void nuvashalauncher_content_page_detach_header (NuvashaLauncherContentPage *self,
                                                 AdwHeaderBar *header);
void nuvashalauncher_content_page_set_compact_header (NuvashaLauncherContentPage *self,
                                                      gboolean                    compact);
void nuvashalauncher_content_page_set_installed_search_visible (
  NuvashaLauncherContentPage *self, gboolean visible);
gboolean nuvashalauncher_content_page_is_browsing (NuvashaLauncherContentPage *self);
gboolean nuvashalauncher_content_page_is_installed_search_visible (
  NuvashaLauncherContentPage *self);

/* The page for @type of @instance. It keeps its own reference on the
 * instance until it is destroyed. Like every widget it starts with a
 * floating reference. */
NuvashaLauncherContentPage *nuvashalauncher_content_page_new (NuvashaLauncherInstance     *instance,
                                      NuvashaLauncherContentType  type);
NuvashaLauncherContentPage *nuvashalauncher_content_page_new_with_base (NuvashaLauncherInstance *instance,
                                                NuvashaLauncherContentType type,
                                                const char *base_directory);

void nuvashalauncher_content_page_bind_world_launcher (NuvashaLauncherContentPage *self,
                                                        NuvashaLauncher *launcher);

G_END_DECLS

#endif /* NUVASHALAUNCHER_CONTENT_PAGE_H */
