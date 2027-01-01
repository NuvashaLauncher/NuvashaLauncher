/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CONTENT_PAGE_INSTALL_PRIVATE_H
#define NUVASHALAUNCHER_CONTENT_PAGE_INSTALL_PRIVATE_H

#include "content-page-private.h"
#include "modrinth/modrinth.h"

typedef struct {
  char *url;
  char *filename;
  char *sha1;
  char *sha512;
  char *project_id;
  char *project_name;
  char *version_id;
  char *version_name;
  char *version_number;
  GPtrArray *required_dependencies;
  GPtrArray *optional_dependencies;
  GPtrArray *incompatible_dependencies;
  char *release_type;
  char *changelog;
  GPtrArray *requirements;
  gboolean dependency;
  gboolean selected_target;
  char *replaces;
  gboolean is_curseforge;
} InstallFile;

/* The caller owns files until the callback. Acceptance filters them in place. */
void content_review_files (NuvashaLauncherContentPage *page, GPtrArray *files,
                           gboolean updating, gboolean batch,
                           ContentInstallFinishedFunc finished, gpointer data);

void content_install_file_free (InstallFile *file);
/* The selected version is borrowed from versions. */
NuvashaLauncherCatalogVersion *content_pick_version (GPtrArray *versions, const char *required);
InstallFile *content_install_file_of (NuvashaLauncherCatalogVersion *version,
                                      const char *replaces,
                                      gboolean disabled,
                                      const char *project_name);
void content_install_start_fetch (NuvashaLauncherContentPage *self, GPtrArray *files,
                                  gboolean updating, GCancellable *cancellable,
                                  ContentInstallFinishedFunc on_finished,
                                  gpointer user_data, GDestroyNotify destroy_data);

#endif /* NUVASHALAUNCHER_CONTENT_PAGE_INSTALL_PRIVATE_H */
