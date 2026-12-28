/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_LOADERS_PRIVATE_H
#define NUVASHALAUNCHER_LOADERS_PRIVATE_H

#include "loaders.h"
#include <json-glib/json-glib.h>
#include "util/task.h"
#include "util/json.h"

/* An empty document still goes through the domain-specific root check. */
static inline gboolean
loader_parse_document (const char *json, gssize length, JsonNode **root, GError **error)
{
  g_return_val_if_fail (json != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  *root = nuvashalauncher_json_parse_root (json, length, error);
  return error == NULL || *error == NULL;
}

char *loader_meta_versions_url (NuvashaLauncherLoader loader, const char *game_version);
char *loader_versions_url (NuvashaLauncherLoader loader, const char *game_version);
const char *loader_maven (NuvashaLauncherLoader loader);
const char *loader_maven_coordinate (NuvashaLauncherLoader loader, const char *game_version);
gboolean give_libraries_their_downloads (JsonNode *root, GError **error);

char *nuvashalauncher_loader_jar_manifest_attribute (const char *path, const char *name);
gboolean nuvashalauncher_loader_write_jar_manifest_attribute (const char *path,
                                                  const char *name,
                                                  const char *value,
                                                  GError **error);
char *nuvashalauncher_loader_jar_main_class (const char *path, GError **error);
gboolean nuvashalauncher_loader_ensure_directory (const char *path, GError **error);
gboolean nuvashalauncher_loader_write_install_file (const char *path, const void *data,
                                         gsize size, GError **error);
GBytes *nuvashalauncher_loader_read_zip_entry (const char *path, const char *entry,
                                   GError **error);
GHashTable *nuvashalauncher_loader_read_zip_entries (const char *path,
                                                    GPtrArray *entry_names,
                                                    GError **error);

typedef enum {
  FILE_FETCH,
  FILE_UNPACK
} InstallFileKind;

typedef struct {
  InstallFileKind kind;
  char *url;
  char *entry;
  char *path;
  char *sha1;
  gboolean optional;
} InstallFile;

typedef enum {
  STAGE_CLIENT_JAR,
  STAGE_INSTALLER,
  STAGE_PROFILE,
  STAGE_VARIABLES,
  STAGE_RUN,
  STAGE_LEGACY_ARTIFACT
} InstallStage;

typedef struct {
  GTask *task;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherLoader loader;
  InstallStage stage;
  char *data_dir;
  char *game_version;
  char *loader_version;
  char *java;
  char *root;
  char *libraries_dir;
  char *installer;
  char *client_jar;
  char *patched_jar;
  JsonParser *profile;
  GHashTable *profile_libraries;
  NuvashaLauncherVersionDescription *description;
  NuvashaLauncherVersionDescription *game_document;
  GPtrArray *processors;
  guint index;
  char *main_class;
  GPtrArray *processor_args;
  GHashTable *variables;
  GPtrArray *pending;
  guint done;
  NuvashaLauncherLoadersProgressFunc progress;
  gpointer progress_data;
} InstallRequest;

void install_failed (InstallRequest *, GError *);
void report_progress (InstallRequest *);
void install_file_free (gpointer data);
void queue_file (InstallRequest *, InstallFileKind, const char *, const char *,
                 const char *, const char *, gboolean);
void queue_artifact (InstallRequest *, const char *, gboolean);
void queue_unpacked (InstallRequest *, const char *);
void drain_pending (InstallRequest *);
void install_step_done (InstallRequest *);
char *artifact_path (InstallRequest *, const char *);
JsonObject *install_profile (InstallRequest *);
void stage_processor (InstallRequest *);
void stage_run (InstallRequest *);

#endif /* NUVASHALAUNCHER_LOADERS_PRIVATE_H */
