/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_MODPACK_INSTALL_PRIVATE_H
#define NUVASHALAUNCHER_MODPACK_INSTALL_PRIVATE_H

#include "modpack-private.h"
#include "util/task-private.h"

G_BEGIN_DECLS

#define MODPACK_DOWNLOAD_CONCURRENCY 16
#define MODPACK_DOWNLOAD_MAX_TOTAL_SIZE (64 * G_GINT64_CONSTANT (1024 * 1024 * 1024))

typedef struct
{
  gatomicrefcount refs;
  NuvashaLauncherModpack *pack;     /* borrowed: alive until the last finish */
  NuvashaLauncherInstanceManager *manager;
  char *name;
  char *target;
  char *temp;
  GCancellable *cancellable;
  GCancellable *children_cancellable;
  gulong cancel_handler;
  GPtrArray *files; /* merged required + chosen optional, borrowed */
  GPtrArray *used_urls; /* char *, parallel to files: actual URL that succeeded */
  guint total;
  guint current;
  guint next_index;
  guint in_flight;
  goffset max_file_size;
  guint64 max_extracted_size;
  goffset download_bytes;
  goffset reserved_download_bytes;
  gboolean failed;
  gboolean fail_dispatched;
  GError *fail_error;
  guint pending_index_writes;
  GError *index_error;
  gboolean moved;
  NuvashaLauncherModpackProgressFunc progress;
  gpointer progress_data; /* user_data both for the result and progress */
  GTask *task;
  NuvashaLauncherTaskScope *scope;
} InstallRun;

typedef struct
{
  InstallRun *run;
  guint file_index;
  goffset max_size;
  guint attempt;       /* which URL of the current file */
  gboolean saw_disallowed;
  gboolean saw_download_error;
  gboolean saw_hash_error;
  gboolean saw_size_limit;
  char *last_download_url;
  char *last_download_error;
} InstallFileOp;

gboolean nuvashalauncher_modpack_write_inventory (NuvashaLauncherModpack *pack,
  const char *directory, GCancellable *cancellable, GError **error);

/* modpack-install.c */
InstallRun *modpack_install_run_ref (InstallRun *run);
void modpack_install_run_unref (InstallRun *run);
void modpack_install_next (InstallRun *run);
void modpack_install_fail (InstallRun *run, GError *error);
void modpack_install_maybe_finish_fail (InstallRun *run);
void modpack_install_finish_registration (InstallRun *run);

/* modpack-install-files.c */
void modpack_install_seed_manifest_indexes (InstallRun *run);
void modpack_install_dispatch_download (InstallFileOp *op);

G_END_DECLS

#endif /* NUVASHALAUNCHER_MODPACK_INSTALL_PRIVATE_H */
