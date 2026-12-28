/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_CLI_PRIVATE_H
#define NUVASHALAUNCHER_CLI_PRIVATE_H

#include "app/context.h"
#include "cli.h"
#include "accounts/accounts.h"
#include "instance/instance-manager.h"
#include "util/task.h"

#include <json-glib/json-glib.h>

typedef struct {
  NuvashaLauncherTaskScope **scope;
  guint source_id;
  int signal_num;
  int received_signal;
} CliSignalWatch;

typedef struct {
  CliSignalWatch interrupt;
  CliSignalWatch terminate;
} CliScopeSignals;

typedef struct {
  gboolean is_tty;
  gboolean active;
  gint64 last_draw_us;
  int last_percent;
  int last_milestone;
  char last_label[64];
} CliProgressBar;

/* cli.c */
void cli_print_json_builder (JsonBuilder *builder);
void cli_watch_scope (CliScopeSignals *signals, NuvashaLauncherTaskScope **scope);
int cli_scope_signal (const CliScopeSignals *signals);
int cli_wait_scope (GMainLoop *loop, CliScopeSignals *signals);
/* Wait for completion and release the caller's scope reference. */
int cli_run_scope_loop (GMainLoop *loop, NuvashaLauncherTaskScope **scope);
void cli_progress_init (CliProgressBar *bar);
void cli_progress_update (CliProgressBar *bar, const char *label, double fraction);
void cli_progress_finish (CliProgressBar *bar);

/* Format and route a sanitized launcher line. NULL hides XML framing. */
char *cli_format_launch_line (const char *line, gboolean color_out, gboolean color_err,
                              gboolean *to_stderr);

/* cli-queries.c */
typedef enum {
  CLI_LIST_TABLE,
  CLI_LIST_JSON,
  CLI_LIST_COMPLETION
} CliListFormat;

int cli_list_instances (CliListFormat format);
int cli_complete_catalog (const char *catalog);
int cli_list_worlds (const char *instance_key, CliListFormat format);
int cli_list_servers (const char *instance_key, CliListFormat format);
NuvashaLauncherAccount *cli_find_account (NuvashaLauncherAccounts *accounts, const char *key);
int cli_list_accounts (CliListFormat format);
int cli_list_java (gboolean json_output);

/* cli-manage.c */
void cli_print_instance (NuvashaLauncherInstance *instance, gboolean json_output);
/* Borrowed from manager. Reports load and lookup failures on stderr. */
NuvashaLauncherInstance *cli_load_instance (NuvashaLauncherContext *ctx, const char *key);
int cli_change_account (const char *key, gboolean remove);
int cli_add_offline_account (const char *name);
int cli_create_instance (const char *name, const char *mc_version,
                         const char *loader_name, const char *loader_version,
                         gboolean json_output);
int cli_duplicate_instance (const char *key, const char *new_name, gboolean json_output);
int cli_create_shortcut (const char *key,
                         const char *shortcut_name,
                         const char *world_name,
                         const char *server_address,
                         gboolean offline,
                         const char *offline_username,
                         gboolean json_output);
int cli_remove_instance (const char *key, gboolean keep_files);
int cli_export_instance (const char *key, const char *output_path, const char *format);
int cli_clear_cache (void);

/* cli-import.c */
int cli_import_modpack (const char *archive_path, const char *custom_name, gboolean json_output);

/* cli-headless.c */
int cli_sign_in_microsoft (void);
int cli_download_java_headless (const char *major_str);
int cli_launch_headless (const char *key,
                         const char *account_key,
                         gboolean offline,
                         const char *offline_username,
                         const char *world_name,
                         const char *server_address,
                         int ram_mib,
                         int min_ram_mib,
                         const char *jvm_args,
                         gboolean quiet);

#endif /* NUVASHALAUNCHER_CLI_PRIVATE_H */
