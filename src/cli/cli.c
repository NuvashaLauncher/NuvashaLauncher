/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "config.h"
#include "launcher/launcher.h"
#include "cli-private.h"
#include "modpack/modpack.h"
#include <glib-unix.h>

#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef enum {
  CLI_MODIFIER,
  CLI_COMMAND,
  CLI_JSON_COMMAND,
  CLI_LIST_COMMAND  /* Supports both JSON and shell completion. */
} CliOptionKind;

typedef struct {
  gboolean show_version;
  gboolean show_instances;
  gboolean show_accounts;
  gboolean list_java;
  gboolean sign_in;
  gboolean json_output;
  gboolean keep_files;
  gboolean confirm_delete;
  gboolean clear_cache;
  gboolean quiet;
  gboolean offline;
  char *offline_username;
  char *ram;
  char *min_ram;
  char *import_path;
  char *launch_key;
  char *account_key;
  char *server_address;
  char *world_name;
  char *jvm_args;
  char *list_worlds;
  char *list_servers;
  char *switch_account;
  char *remove_account;
  char *add_offline_account;
  char *remove_instance;
  char *create_instance;
  char *duplicate_instance;
  char *create_shortcut;
  char *custom_name;
  char *mc_version;
  char *loader_name;
  char *loader_version;
  char *export_instance;
  char *export_format;
  char *output_path;
  char *download_java;
  gboolean completion_values;
  char *completion_catalog;
} CliOptions;

/* Keep each option beside its destination and whether it selects a command. */
static const struct {
  GOptionEntry entry;
  gsize offset;
  CliOptionKind kind;
} cli_option_templates[] = {
  { { "version", 'v', 0, G_OPTION_ARG_NONE, NULL, "Show the version", NULL }, G_STRUCT_OFFSET (CliOptions, show_version), CLI_COMMAND },
  { { "import", 'i', 0, G_OPTION_ARG_FILENAME, NULL, "Import a local modpack (.mrpack or .zip)", "FILE" }, G_STRUCT_OFFSET (CliOptions, import_path), CLI_JSON_COMMAND },
  { { "launch", 'l', 0, G_OPTION_ARG_STRING, NULL, "Launch an instance by UUID or name", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, launch_key), CLI_COMMAND },
  { { "account", 'a', 0, G_OPTION_ARG_STRING, NULL, "Use this account for --launch", "ACCOUNT" }, G_STRUCT_OFFSET (CliOptions, account_key), CLI_MODIFIER },
  { { "offline", 0, 0, G_OPTION_ARG_NONE, NULL, "Launch offline with a one-shot username when using --launch", NULL }, G_STRUCT_OFFSET (CliOptions, offline), CLI_MODIFIER },
  { { "username", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom offline username for --launch (implies --offline)", "NAME" }, G_STRUCT_OFFSET (CliOptions, offline_username), CLI_MODIFIER },
  { { "server", 's', 0, G_OPTION_ARG_STRING, NULL, "Join a server directly when using --launch", "ADDRESS" }, G_STRUCT_OFFSET (CliOptions, server_address), CLI_MODIFIER },
  { { "world", 0, 0, G_OPTION_ARG_STRING, NULL, "Join a singleplayer world directly when using --launch", "WORLD" }, G_STRUCT_OFFSET (CliOptions, world_name), CLI_MODIFIER },
  { { "ram", 0, 0, G_OPTION_ARG_STRING, NULL, "Maximum RAM in MiB for --launch", "MIB" }, G_STRUCT_OFFSET (CliOptions, ram), CLI_MODIFIER },
  { { "min-ram", 0, 0, G_OPTION_ARG_STRING, NULL, "Minimum RAM in MiB for --launch", "MIB" }, G_STRUCT_OFFSET (CliOptions, min_ram), CLI_MODIFIER },
  { { "jvm-args", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom JVM arguments for --launch", "ARGS" }, G_STRUCT_OFFSET (CliOptions, jvm_args), CLI_MODIFIER },
  { { "quiet", 'q', 0, G_OPTION_ARG_NONE, NULL, "Suppress game log output when using --launch", NULL }, G_STRUCT_OFFSET (CliOptions, quiet), CLI_MODIFIER },
  { { "list-instances", 0, 0, G_OPTION_ARG_NONE, NULL, "List instances", NULL }, G_STRUCT_OFFSET (CliOptions, show_instances), CLI_LIST_COMMAND },
  { { "list-accounts", 0, 0, G_OPTION_ARG_NONE, NULL, "List accounts", NULL }, G_STRUCT_OFFSET (CliOptions, show_accounts), CLI_LIST_COMMAND },
  { { "list-worlds", 0, 0, G_OPTION_ARG_STRING, NULL, "List singleplayer worlds for an instance", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, list_worlds), CLI_LIST_COMMAND },
  { { "list-servers", 0, 0, G_OPTION_ARG_STRING, NULL, "List saved servers for an instance", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, list_servers), CLI_LIST_COMMAND },
  { { "list-java", 0, 0, G_OPTION_ARG_NONE, NULL, "List detected Java runtimes", NULL }, G_STRUCT_OFFSET (CliOptions, list_java), CLI_JSON_COMMAND },
  { { "download-java", 0, 0, G_OPTION_ARG_STRING, NULL, "Download a Java runtime from the configured provider (e.g. 21, 17, 8)", "MAJOR" }, G_STRUCT_OFFSET (CliOptions, download_java), CLI_COMMAND },
  { { "json", 'j', 0, G_OPTION_ARG_NONE, NULL, "Format output as JSON", NULL }, G_STRUCT_OFFSET (CliOptions, json_output), CLI_MODIFIER },
  { { "sign-in", 0, 0, G_OPTION_ARG_NONE, NULL, "Sign in with a Microsoft account (device-code flow)", NULL }, G_STRUCT_OFFSET (CliOptions, sign_in), CLI_COMMAND },
  { { "switch-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Make an account active", "ACCOUNT" }, G_STRUCT_OFFSET (CliOptions, switch_account), CLI_COMMAND },
  { { "remove-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an account by UUID or name", "ACCOUNT" }, G_STRUCT_OFFSET (CliOptions, remove_account), CLI_COMMAND },
  { { "add-offline-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Create and activate an offline account", "NAME" }, G_STRUCT_OFFSET (CliOptions, add_offline_account), CLI_COMMAND },
  { { "create-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Create a new instance", "NAME" }, G_STRUCT_OFFSET (CliOptions, create_instance), CLI_JSON_COMMAND },
  { { "duplicate-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Duplicate an instance by UUID or name", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, duplicate_instance), CLI_JSON_COMMAND },
  { { "create-shortcut", 0, 0, G_OPTION_ARG_STRING, NULL, "Create a .desktop shortcut for an instance", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, create_shortcut), CLI_JSON_COMMAND },
  { { "name", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom name for --duplicate-instance, --create-shortcut, or --import", "NAME" }, G_STRUCT_OFFSET (CliOptions, custom_name), CLI_MODIFIER },
  { { "mc-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Minecraft version for --create-instance", "VERSION" }, G_STRUCT_OFFSET (CliOptions, mc_version), CLI_MODIFIER },
  { { "loader", 0, 0, G_OPTION_ARG_STRING, NULL, "Mod loader for --create-instance (vanilla, fabric, forge, neoforge, quilt, custom)", "LOADER" }, G_STRUCT_OFFSET (CliOptions, loader_name), CLI_MODIFIER },
  { { "loader-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Loader version for --create-instance", "VERSION" }, G_STRUCT_OFFSET (CliOptions, loader_version), CLI_MODIFIER },
  { { "remove-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an instance by UUID or name", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, remove_instance), CLI_COMMAND },
  { { "confirm-delete", 0, 0, G_OPTION_ARG_NONE, NULL, "Permanently delete the instance folder, including worlds and personal files", NULL }, G_STRUCT_OFFSET (CliOptions, confirm_delete), CLI_MODIFIER },
  { { "keep-files", 0, 0, G_OPTION_ARG_NONE, NULL, "Keep instance files on disk when using --remove-instance", NULL }, G_STRUCT_OFFSET (CliOptions, keep_files), CLI_MODIFIER },
  { { "export-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Export an instance as a modpack (.mrpack or .zip)", "INSTANCE" }, G_STRUCT_OFFSET (CliOptions, export_instance), CLI_COMMAND },
  { { "format", 0, 0, G_OPTION_ARG_STRING, NULL, "Export format for --export-instance (mrpack or zip)", "FORMAT" }, G_STRUCT_OFFSET (CliOptions, export_format), CLI_MODIFIER },
  { { "output", 'o', 0, G_OPTION_ARG_FILENAME, NULL, "Output path for --export-instance", "FILE" }, G_STRUCT_OFFSET (CliOptions, output_path), CLI_MODIFIER },
  { { "clear-cache", 0, 0, G_OPTION_ARG_NONE, NULL, "Clear the launcher cache, including downloads and metadata", NULL }, G_STRUCT_OFFSET (CliOptions, clear_cache), CLI_COMMAND },
  { { "completion-catalog", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, NULL, NULL }, G_STRUCT_OFFSET (CliOptions, completion_catalog), CLI_MODIFIER },
  { { "completion-values", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL }, G_STRUCT_OFFSET (CliOptions, completion_values), CLI_MODIFIER },
};

static void
cli_options_clear (CliOptions *opts)
{
  for (gsize i = 0; i < G_N_ELEMENTS (cli_option_templates); i++)
    {
      GOptionArg arg = cli_option_templates[i].entry.arg;
      if (arg == G_OPTION_ARG_STRING || arg == G_OPTION_ARG_FILENAME)
        g_free (G_STRUCT_MEMBER (char *, opts, cli_option_templates[i].offset));
    }
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (CliOptions, cli_options_clear)

static void
fill_option_entries (GOptionEntry *entries, CliOptions *opts)
{
  for (gsize i = 0; i < G_N_ELEMENTS (cli_option_templates); i++)
    {
      entries[i] = cli_option_templates[i].entry;
      if (opts != NULL)
        entries[i].arg_data = G_STRUCT_MEMBER_P (opts, cli_option_templates[i].offset);
    }
}

static GOptionContext *
build_option_context (CliOptions *opts)
{
  GOptionEntry entries[G_N_ELEMENTS (cli_option_templates) + 1] = { 0 };
  fill_option_entries (entries, opts);
  GOptionContext *ctx = g_option_context_new ("[FILE]");
  g_option_context_add_main_entries (ctx, entries, NULL);
  g_option_context_set_help_enabled (ctx, FALSE);
  return ctx;
}

void
nuvashalauncher_cli_add_options (GApplication *app)
{
  GOptionEntry entries[G_N_ELEMENTS (cli_option_templates) + 1] = { 0 };
  fill_option_entries (entries, NULL);
  g_application_add_main_option_entries (app, entries);
}

void
cli_print_json_builder (JsonBuilder *builder)
{
  g_autoptr (JsonNode) root = json_builder_get_root (builder);
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  json_generator_set_pretty (gen, TRUE);
  json_generator_set_root (gen, root);
  g_autofree char *data = json_generator_to_data (gen, NULL);
  g_print ("%s\n", data);
}

static gboolean
cli_on_scope_signal (gpointer user_data)
{
  CliSignalWatch *watch = user_data;

  if (watch != NULL)
    {
      watch->source_id = 0;
      watch->received_signal = watch->signal_num;
      if (watch->scope != NULL && *watch->scope != NULL)
        nuvashalauncher_task_scope_cancel (*watch->scope);
    }

  return G_SOURCE_REMOVE;
}

void
cli_watch_scope (CliScopeSignals *signals, NuvashaLauncherTaskScope **scope)
{
  signals->interrupt = (CliSignalWatch) { scope, 0, SIGINT, 0 };
  signals->terminate = (CliSignalWatch) { scope, 0, SIGTERM, 0 };
  signals->interrupt.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &signals->interrupt);
  signals->terminate.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &signals->terminate);
}

int
cli_scope_signal (const CliScopeSignals *signals)
{
  return signals->interrupt.received_signal != 0
           ? signals->interrupt.received_signal
           : signals->terminate.received_signal;
}

int
cli_wait_scope (GMainLoop *loop, CliScopeSignals *signals)
{
  g_main_loop_run (loop);
  g_clear_handle_id (&signals->interrupt.source_id, g_source_remove);
  g_clear_handle_id (&signals->terminate.source_id, g_source_remove);
  g_clear_pointer (signals->interrupt.scope, nuvashalauncher_task_scope_unref);
  return cli_scope_signal (signals);
}

int
cli_run_scope_loop (GMainLoop *loop, NuvashaLauncherTaskScope **scope)
{
  if (*scope == NULL)
    return 0;

  CliScopeSignals signals;
  cli_watch_scope (&signals, scope);
  return cli_wait_scope (loop, &signals);
}

static gboolean
option_takes_value (const char *arg)
{
  if (arg == NULL || arg[0] != '-')
    return FALSE;

  for (gsize i = 0; i < G_N_ELEMENTS (cli_option_templates); i++)
    {
      const GOptionEntry *entry = &cli_option_templates[i].entry;
      if (entry->arg == G_OPTION_ARG_NONE)
        continue;
      if (arg[1] == '-' && g_strcmp0 (arg + 2, entry->long_name) == 0)
        return TRUE;
      if (entry->short_name != 0 && arg[1] == entry->short_name && arg[2] == '\0')
        return TRUE;
    }
  return FALSE;
}

static gboolean
has_help_flag (int argc, char **argv, gboolean *saw_double_dash)
{
  for (int i = 1; i < argc; i++)
    {
      if (g_strcmp0 (argv[i], "--") == 0)
        {
          *saw_double_dash = TRUE;
          break;
        }
      if (g_strcmp0 (argv[i], "--help") == 0 ||
          g_strcmp0 (argv[i], "-h") == 0 ||
          g_strcmp0 (argv[i], "-?") == 0)
        return TRUE;
      if (option_takes_value (argv[i]))
        i++;
    }
  return FALSE;
}

static const char *
validate_launch_target (CliOptions *opts)
{
  gboolean offline = opts->offline || opts->offline_username != NULL;
  gboolean accepts_target = opts->launch_key != NULL || opts->create_shortcut != NULL;

  if (opts->account_key != NULL && opts->launch_key == NULL)
    return "--account can only be used with --launch";
  if (offline && !accepts_target)
    return "--offline and --username can only be used with --launch or --create-shortcut";
  if (opts->account_key != NULL && offline)
    return "--account cannot be used with --offline or --username";
  if (opts->offline_username != NULL &&
      !nuvashalauncher_offline_username_is_valid (g_strstrip (opts->offline_username)))
    return "--username must be 1-16 characters (letters, numbers, and underscores only)";
  if ((opts->server_address != NULL || opts->world_name != NULL) &&
      !accepts_target)
    return "--server and --world can only be used with --launch or --create-shortcut";
  if (opts->server_address != NULL && opts->world_name != NULL)
    return "--server and --world cannot be used together";
  return NULL;
}

static const char *
validate_delete_options (const CliOptions *opts)
{
  if (opts->confirm_delete && (opts->remove_instance == NULL || opts->keep_files))
    return "--confirm-delete requires --remove-instance without --keep-files";
  if (opts->keep_files && opts->remove_instance == NULL)
    return "--keep-files can only be used with --remove-instance";
  return NULL;
}

static const char *
validate_instance_options (const CliOptions *opts)
{
  if (opts->custom_name != NULL &&
      opts->duplicate_instance == NULL && opts->create_shortcut == NULL &&
      opts->import_path == NULL)
    return "--name can only be used with --duplicate-instance, --create-shortcut, or --import";
  if ((opts->mc_version != NULL || opts->loader_name != NULL || opts->loader_version != NULL) &&
      opts->create_instance == NULL)
    return "--mc-version, --loader, and --loader-version require --create-instance";
  if (opts->create_instance != NULL && (opts->mc_version == NULL || *opts->mc_version == '\0'))
    return "--create-instance requires --mc-version";
  if (opts->loader_version != NULL &&
      (opts->loader_name == NULL ||
       g_ascii_strcasecmp (opts->loader_name, "vanilla") == 0 ||
       g_ascii_strcasecmp (opts->loader_name, "custom") == 0))
    return "--loader-version cannot be used with vanilla or custom loader";
  return NULL;
}

static const char *
validate_launch_options (const CliOptions *opts, gint64 *ram_mib, gint64 *min_ram_mib)
{
  if ((opts->ram != NULL || opts->min_ram != NULL || opts->jvm_args != NULL || opts->quiet) &&
      opts->launch_key == NULL)
    return "--ram, --min-ram, --jvm-args, and --quiet can only be used with --launch";
  if (opts->ram != NULL &&
      !g_ascii_string_to_signed (opts->ram, 10, 1, G_MAXINT, ram_mib, NULL))
    return "--ram must be a positive number of MiB";
  if (opts->min_ram != NULL &&
      !g_ascii_string_to_signed (opts->min_ram, 10, 0, G_MAXINT, min_ram_mib, NULL))
    return "--min-ram must be a non-negative number of MiB";
  if (*ram_mib > 0 && *min_ram_mib > *ram_mib)
    return "--min-ram cannot exceed --ram";
  return NULL;
}

static const char *
validate_output_options (const CliOptions *opts, CliOptionKind command)
{
  if (opts->output_path != NULL && opts->export_instance == NULL)
    return "--output can only be used with --export-instance";
  if (opts->export_format != NULL && opts->export_instance == NULL)
    return "--format can only be used with --export-instance";
  if (opts->export_instance != NULL &&
      (opts->export_format == NULL ||
       (g_ascii_strcasecmp (opts->export_format, "mrpack") != 0 &&
        g_ascii_strcasecmp (opts->export_format, "zip") != 0)))
    return "--export-instance requires --format (mrpack or zip)";
  if (opts->json_output && command != CLI_JSON_COMMAND && command != CLI_LIST_COMMAND)
    return "--json can only be used with --list-*, --create-instance, --duplicate-instance, --create-shortcut, or --import";
  if (opts->completion_values && opts->json_output)
    return "--completion-values cannot be used with --json";
  if (opts->completion_values && command != CLI_LIST_COMMAND)
    return "--completion-values can only be used with --list-instances, --list-accounts, --list-worlds, or --list-servers";
  return NULL;
}

/* GLib can leave the option terminator in the remaining arguments. */
static const char *
validate_action (const CliOptions *opts, char **args, gboolean saw_double_dash, CliOptionKind *command)
{
  gboolean archive = FALSE;
  gboolean after_separator = FALSE;
  for (guint i = 1; args[i] != NULL; i++)
    {
      if (!after_separator && g_str_equal (args[i], "--"))
        {
          after_separator = TRUE;
          continue;
        }
      if (archive || (!after_separator && !saw_double_dash && args[i][0] == '-') ||
          !nuvashalauncher_modpack_has_archive_suffix (args[i]))
        return "unexpected positional argument";
      archive = TRUE;
    }

  gboolean have_action = archive;
  for (gsize i = 0; i < G_N_ELEMENTS (cli_option_templates); i++)
    {
      if (cli_option_templates[i].kind == CLI_MODIFIER)
        continue;
      gsize offset = cli_option_templates[i].offset;
      gboolean selected = cli_option_templates[i].entry.arg == G_OPTION_ARG_NONE
        ? G_STRUCT_MEMBER (gboolean, opts, offset)
        : G_STRUCT_MEMBER (char *, opts, offset) != NULL;
      if (!selected)
        continue;
      if (have_action)
        return "multiple conflicting actions specified";
      have_action = TRUE;
      *command = cli_option_templates[i].kind;
    }
  return NULL;
}

static int
run_command (const CliOptions *opts, int ram_mib, int min_ram_mib)
{
  const char *username = opts->offline_username;
  if (opts->offline && username == NULL)
    username = NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME;

  if (opts->show_version)
    {
      g_print ("Nuvasha Launcher %s\n", NUVASHALAUNCHER_VERSION);
      return 0;
    }
  if (opts->list_java)
    return cli_list_java (opts->json_output);
  if (opts->download_java)
    return cli_download_java_headless (opts->download_java);
  if (opts->sign_in)
    return cli_sign_in_microsoft ();
  if (opts->switch_account)
    return cli_change_account (opts->switch_account, FALSE);
  if (opts->remove_account)
    return cli_change_account (opts->remove_account, TRUE);
  if (opts->add_offline_account)
    return cli_add_offline_account (opts->add_offline_account);
  if (opts->create_instance)
    return cli_create_instance (opts->create_instance, opts->mc_version, opts->loader_name,
                                opts->loader_version, opts->json_output);
  if (opts->duplicate_instance)
    return cli_duplicate_instance (opts->duplicate_instance, opts->custom_name, opts->json_output);
  if (opts->create_shortcut)
    return cli_create_shortcut (opts->create_shortcut, opts->custom_name, opts->world_name,
                                opts->server_address, username,
                                opts->json_output);
  if (opts->import_path)
    return cli_import_modpack (opts->import_path, opts->custom_name, opts->json_output);
  if (opts->remove_instance)
    return cli_remove_instance (opts->remove_instance, opts->keep_files, opts->confirm_delete);
  if (opts->export_instance)
    return cli_export_instance (opts->export_instance, opts->output_path, opts->export_format);
  if (opts->clear_cache)
    return cli_clear_cache ();
  if (opts->launch_key)
    return cli_launch_headless (opts->launch_key, opts->account_key, username,
                                opts->world_name, opts->server_address,
                                ram_mib, min_ram_mib, opts->jvm_args, opts->quiet);
  g_assert_not_reached ();
}

gboolean
nuvashalauncher_cli_try_run (int *argc, char ***argv, int *exit_code)
{
  g_auto (CliOptions) opts = { 0 };
  gint64 ram_mib = -1;
  gint64 min_ram_mib = -1;
  g_autoptr (GOptionContext) ctx = build_option_context (&opts);
  g_autoptr (GError) error = NULL;

  gboolean saw_double_dash = FALSE;
  if (has_help_flag (*argc, *argv, &saw_double_dash))
    {
      g_autofree char *help = g_option_context_get_help (ctx, TRUE, NULL);
      g_print ("%s", help);
      *exit_code = 0;
      return TRUE;
    }

  if (*argc > 1 && g_strv_contains ((const char *const *) *argv + 1, "--gapplication-service"))
    return FALSE;

  g_auto (GStrv) remaining = g_strdupv (*argv);
  if (!g_option_context_parse_strv (ctx, &remaining, &error))
    {
      g_printerr ("%s\n", error->message);
      *exit_code = 2;
      return TRUE;
    }

  if (opts.completion_catalog != NULL)
    {
      *exit_code = cli_complete_catalog (opts.completion_catalog);
      return TRUE;
    }

  CliOptionKind command = CLI_MODIFIER;
  const char *err_msg = validate_action (&opts, remaining, saw_double_dash, &command);
  if (err_msg == NULL)
    err_msg = validate_launch_target (&opts);
  if (err_msg == NULL)
    err_msg = validate_delete_options (&opts);
  if (err_msg == NULL)
    err_msg = validate_instance_options (&opts);
  if (err_msg == NULL)
    err_msg = validate_launch_options (&opts, &ram_mib, &min_ram_mib);
  if (err_msg == NULL)
    err_msg = validate_output_options (&opts, command);

  if (err_msg != NULL)
    {
      g_printerr ("%s; run with --help for usage.\n", err_msg);
      *exit_code = 2;
      return TRUE;
    }

  /* Leave plain startup and positional archives to GApplication. */
  if (command == CLI_MODIFIER)
    return FALSE;
  if (command == CLI_LIST_COMMAND)
    {
      CliListFormat format = opts.completion_values ? CLI_LIST_COMPLETION :
                             opts.json_output ? CLI_LIST_JSON : CLI_LIST_TABLE;
      if (opts.show_instances)
        *exit_code = cli_list_instances (format);
      else if (opts.show_accounts)
        *exit_code = cli_list_accounts (format);
      else if (opts.list_worlds)
        *exit_code = cli_list_worlds (opts.list_worlds, format);
      else
        *exit_code = cli_list_servers (opts.list_servers, format);
    }
  else
    *exit_code = run_command (&opts, (int) ram_mib, (int) min_ram_mib);
  return TRUE;
}

void
cli_progress_init (CliProgressBar *bar)
{
  if (bar == NULL)
    return;

  bar->is_tty = isatty (STDERR_FILENO) && g_strcmp0 (g_getenv ("TERM"), "dumb") != 0;
  bar->active = FALSE;
  bar->last_draw_us = 0;
  bar->last_percent = -1;
  bar->last_milestone = -1;
  bar->last_label[0] = '\0';
}

void
cli_progress_update (CliProgressBar *bar, const char *label, double fraction)
{
  enum { width = 24 };
  gint64 now_us;
  int percent;
  int filled;
  char fill_buf[width + 1];
  const char *text;

  if (bar == NULL)
    return;

  text = (label != NULL && label[0] != '\0') ? label : "Working";

  if (fraction < 0.0)
    percent = -1;
  else
    {
      if (fraction > 1.0)
        fraction = 1.0;
      percent = (int) (fraction * 100.0 + 0.5);
    }

  if (!bar->is_tty)
    {
      gboolean label_changed = g_strcmp0 (bar->last_label, text) != 0;
      int milestone = (percent >= 0) ? (percent / 25) * 25 : -1;

      if (label_changed)
        {
          g_strlcpy (bar->last_label, text, sizeof (bar->last_label));
          bar->last_milestone = milestone;
          if (percent >= 0)
            g_printerr ("%s (%d%%)...\n", text, percent);
          else
            g_printerr ("%s...\n", text);
          fflush (stderr);
        }
      else if (milestone > bar->last_milestone && milestone > 0)
        {
          bar->last_milestone = milestone;
          g_printerr ("%s (%d%%)...\n", text, milestone);
          fflush (stderr);
        }
      return;
    }

  now_us = g_get_monotonic_time ();

  if (bar->active && g_str_equal (text, bar->last_label) &&
      (percent == bar->last_percent || (percent != 100 && now_us - bar->last_draw_us < 50000)))
    return;

  g_strlcpy (bar->last_label, text, sizeof bar->last_label);
  bar->active = TRUE;
  bar->last_draw_us = now_us;
  bar->last_percent = percent;

  if (percent < 0)
    {
      g_printerr ("\r\033[K%-24.24s [........................]", text);
      fflush (stderr);
      return;
    }

  filled = (percent * width) / 100;
  memset (fill_buf, '#', filled);
  memset (fill_buf + filled, '-', width - filled);
  fill_buf[width] = '\0';

  g_printerr ("\r\033[K%-24.24s [%s] %3d%%", text, fill_buf, percent);
  fflush (stderr);
}

void
cli_progress_finish (CliProgressBar *bar)
{
  if (bar == NULL || !bar->active)
    return;

  /* Erase the transient bar without leaving padding in copied output. */
  g_printerr ("\r\033[K");
  fflush (stderr);
  bar->active = FALSE;
  bar->last_percent = -1;
}
