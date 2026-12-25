/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include <glib-unix.h>

#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct {
  gboolean show_version;
  gboolean show_instances;
  gboolean show_accounts;
  gboolean list_java;
  gboolean sign_in;
  gboolean json_output;
  gboolean keep_files;
  gboolean clear_cache;
  gboolean quiet;
  gboolean offline;
  gboolean shortcut_desktop;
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

static void
cli_options_clear (CliOptions *opts)
{
  g_free (opts->import_path);
  g_free (opts->launch_key);
  g_free (opts->account_key);
  g_free (opts->server_address);
  g_free (opts->world_name);
  g_free (opts->offline_username);
  g_free (opts->ram);
  g_free (opts->min_ram);
  g_free (opts->jvm_args);
  g_free (opts->list_worlds);
  g_free (opts->list_servers);
  g_free (opts->switch_account);
  g_free (opts->remove_account);
  g_free (opts->add_offline_account);
  g_free (opts->remove_instance);
  g_free (opts->create_instance);
  g_free (opts->duplicate_instance);
  g_free (opts->create_shortcut);
  g_free (opts->custom_name);
  g_free (opts->mc_version);
  g_free (opts->loader_name);
  g_free (opts->loader_version);
  g_free (opts->export_instance);
  g_free (opts->export_format);
  g_free (opts->output_path);
  g_free (opts->download_java);
  g_free (opts->completion_catalog);
}

static const GOptionEntry cli_option_templates[] = {
  { "version", 'v', 0, G_OPTION_ARG_NONE, NULL, "Show the version", NULL },
  { "import", 'i', 0, G_OPTION_ARG_FILENAME, NULL, "Import a local modpack (.mrpack or .zip)", "FILE" },
  { "launch", 'l', 0, G_OPTION_ARG_STRING, NULL, "Launch an instance by UUID or name", "INSTANCE" },
  { "account", 'a', 0, G_OPTION_ARG_STRING, NULL, "Use this account for --launch", "ACCOUNT" },
  { "offline", 0, 0, G_OPTION_ARG_NONE, NULL, "Launch offline with a one-shot username when using --launch", NULL },
  { "username", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom offline username for --launch (implies --offline)", "NAME" },
  { "server", 's', 0, G_OPTION_ARG_STRING, NULL, "Join a server directly when using --launch", "ADDRESS" },
  { "world", 0, 0, G_OPTION_ARG_STRING, NULL, "Join a singleplayer world directly when using --launch", "WORLD" },
  { "ram", 0, 0, G_OPTION_ARG_STRING, NULL, "Maximum RAM in MiB for --launch", "MIB" },
  { "min-ram", 0, 0, G_OPTION_ARG_STRING, NULL, "Minimum RAM in MiB for --launch", "MIB" },
  { "jvm-args", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom JVM arguments for --launch", "ARGS" },
  { "quiet", 'q', 0, G_OPTION_ARG_NONE, NULL, "Suppress game log output when using --launch", NULL },
  { "list-instances", 0, 0, G_OPTION_ARG_NONE, NULL, "List instances", NULL },
  { "list-accounts", 0, 0, G_OPTION_ARG_NONE, NULL, "List accounts", NULL },
  { "list-worlds", 0, 0, G_OPTION_ARG_STRING, NULL, "List singleplayer worlds for an instance", "INSTANCE" },
  { "list-servers", 0, 0, G_OPTION_ARG_STRING, NULL, "List saved servers for an instance", "INSTANCE" },
  { "list-java", 0, 0, G_OPTION_ARG_NONE, NULL, "List detected Java runtimes", NULL },
  { "download-java", 0, 0, G_OPTION_ARG_STRING, NULL, "Download a Java runtime from the configured provider (e.g. 21, 17, 8)", "MAJOR" },
  { "json", 'j', 0, G_OPTION_ARG_NONE, NULL, "Format output as JSON", NULL },
  { "sign-in", 0, 0, G_OPTION_ARG_NONE, NULL, "Sign in with a Microsoft account (device-code flow)", NULL },
  { "switch-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Make an account active", "ACCOUNT" },
  { "remove-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an account by UUID or name", "ACCOUNT" },
  { "add-offline-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Create and activate an offline account", "NAME" },
  { "create-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Create a new instance", "NAME" },
  { "duplicate-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Duplicate an instance by UUID or name", "INSTANCE" },
  { "create-shortcut", 0, 0, G_OPTION_ARG_STRING, NULL, "Create a .desktop shortcut for an instance", "INSTANCE" },
  { "name", 0, 0, G_OPTION_ARG_STRING, NULL, "Custom name for --duplicate-instance, --create-shortcut, or --import", "NAME" },
  { "desktop", 0, 0, G_OPTION_ARG_NONE, NULL, "Also create the shortcut on the Desktop when using --create-shortcut", NULL },
  { "mc-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Minecraft version for --create-instance", "VERSION" },
  { "loader", 0, 0, G_OPTION_ARG_STRING, NULL, "Mod loader for --create-instance (vanilla, fabric, forge, neoforge, quilt, custom)", "LOADER" },
  { "loader-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Loader version for --create-instance", "VERSION" },
  { "remove-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an instance by UUID or name", "INSTANCE" },
  { "keep-files", 0, 0, G_OPTION_ARG_NONE, NULL, "Keep instance files on disk when using --remove-instance", NULL },
  { "export-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Export an instance as a modpack (.mrpack or .zip)", "INSTANCE" },
  { "format", 0, 0, G_OPTION_ARG_STRING, NULL, "Export format for --export-instance (mrpack or zip)", "FORMAT" },
  { "output", 'o', 0, G_OPTION_ARG_FILENAME, NULL, "Output path for --export-instance", "FILE" },
  { "clear-cache", 0, 0, G_OPTION_ARG_NONE, NULL, "Clear the global download cache", NULL },
  { "completion-catalog", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_STRING, NULL, NULL, NULL },
  { "completion-values", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, NULL, NULL, NULL },
  { NULL, 0, 0, 0, NULL, NULL, NULL }
};

static GOptionContext *
build_option_context (CliOptions *opts)
{
  GOptionEntry entries[G_N_ELEMENTS (cli_option_templates)];
  void *const bindings[] = {
    &opts->show_version,
    &opts->import_path,
    &opts->launch_key,
    &opts->account_key,
    &opts->offline,
    &opts->offline_username,
    &opts->server_address,
    &opts->world_name,
    &opts->ram,
    &opts->min_ram,
    &opts->jvm_args,
    &opts->quiet,
    &opts->show_instances,
    &opts->show_accounts,
    &opts->list_worlds,
    &opts->list_servers,
    &opts->list_java,
    &opts->download_java,
    &opts->json_output,
    &opts->sign_in,
    &opts->switch_account,
    &opts->remove_account,
    &opts->add_offline_account,
    &opts->create_instance,
    &opts->duplicate_instance,
    &opts->create_shortcut,
    &opts->custom_name,
    &opts->shortcut_desktop,
    &opts->mc_version,
    &opts->loader_name,
    &opts->loader_version,
    &opts->remove_instance,
    &opts->keep_files,
    &opts->export_instance,
    &opts->export_format,
    &opts->output_path,
    &opts->clear_cache,
    &opts->completion_catalog,
    &opts->completion_values,
  };
  G_STATIC_ASSERT (G_N_ELEMENTS (bindings) + 1 == G_N_ELEMENTS (cli_option_templates));

  memcpy (entries, cli_option_templates, sizeof (cli_option_templates));
  for (gsize i = 0; i < G_N_ELEMENTS (bindings); i++)
    entries[i].arg_data = bindings[i];

  GOptionContext *ctx = g_option_context_new ("[FILE]");
  g_option_context_add_main_entries (ctx, entries, NULL);
  g_option_context_set_help_enabled (ctx, FALSE);
  return ctx;
}

void
nuvashalauncher_cli_add_options (GApplication *app)
{
  g_application_add_main_option_entries (app, cli_option_templates);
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

gboolean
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

int
cli_run_scope_loop (GMainLoop *loop, NuvashaLauncherTaskScope **scope)
{
  CliSignalWatch sigint_watch = { scope, 0, SIGINT, 0 };
  CliSignalWatch sigterm_watch = { scope, 0, SIGTERM, 0 };

  sigint_watch.source_id = g_unix_signal_add (SIGINT, cli_on_scope_signal, &sigint_watch);
  sigterm_watch.source_id = g_unix_signal_add (SIGTERM, cli_on_scope_signal, &sigterm_watch);
  g_main_loop_run (loop);
  g_clear_handle_id (&sigint_watch.source_id, g_source_remove);
  g_clear_handle_id (&sigterm_watch.source_id, g_source_remove);

  return sigint_watch.received_signal != 0
           ? sigint_watch.received_signal
           : sigterm_watch.received_signal;
}

static gboolean
option_takes_value (const char *arg)
{
  if (arg == NULL || arg[0] != '-')
    return FALSE;

  for (gsize i = 0; cli_option_templates[i].long_name != NULL; i++)
    {
      if (cli_option_templates[i].arg == G_OPTION_ARG_NONE)
        continue;
      if (arg[1] == '-' && g_strcmp0 (arg + 2, cli_option_templates[i].long_name) == 0)
        return TRUE;
      if (arg[1] != '-' && arg[1] != '\0' && arg[2] == '\0' &&
          cli_option_templates[i].short_name != 0 &&
          arg[1] == cli_option_templates[i].short_name)
        return TRUE;
    }
  return FALSE;
}

static gboolean
cli_username_is_valid (const char *name)
{
  if (name == NULL || name[0] == '\0')
    return FALSE;
  gsize len = strlen (name);
  if (len > 16)
    return FALSE;
  for (gsize i = 0; i < len; i++)
    {
      char c = name[i];
      if (!g_ascii_isalnum (c) && c != '_')
        return FALSE;
    }
  return TRUE;
}

static gboolean
has_help_flag (int argc, char **argv)
{
  for (int i = 1; i < argc; i++)
    {
      if (g_strcmp0 (argv[i], "--") == 0)
        break;
      if (g_strcmp0 (argv[i], "--help") == 0 ||
          g_strcmp0 (argv[i], "-h") == 0 ||
          g_strcmp0 (argv[i], "-?") == 0)
        return TRUE;
      if (option_takes_value (argv[i]) && i + 1 < argc)
        i++;
    }
  return FALSE;
}

static gboolean
has_mrpack_suffix (const char *path)
{
  if (path == NULL)
    return FALSE;
  gsize len = strlen (path);
  return (len >= 7 && g_ascii_strcasecmp (path + len - 7, ".mrpack") == 0) ||
         (len >= 4 && g_ascii_strcasecmp (path + len - 4, ".zip") == 0);
}

gboolean
nuvashalauncher_cli_try_run (int *argc, char ***argv, int *exit_code)
{
  CliOptions opts = { 0 };
  gint64 ram_mib = -1;
  gint64 min_ram_mib = -1;
  g_autoptr (GOptionContext) ctx = build_option_context (&opts);
  g_autoptr (GError) error = NULL;

  if (has_help_flag (*argc, *argv))
    {
      g_autofree char *help = g_option_context_get_help (ctx, TRUE, NULL);
      g_print ("%s", help);
      *exit_code = 0;
      return TRUE;
    }

  for (int i = 1; i < *argc; i++)
    if (g_strcmp0 ((*argv)[i], "--gapplication-service") == 0)
      return FALSE;

  gboolean saw_double_dash = FALSE;
  for (int i = 1; i < *argc; i++)
    {
      if (g_strcmp0 ((*argv)[i], "--") == 0)
        {
          saw_double_dash = TRUE;
          break;
        }
      if (option_takes_value ((*argv)[i]) && i + 1 < *argc)
        i++;
    }

  g_auto (GStrv) argv_owned = g_strdupv (*argv);
  g_autofree char **argv_copy = g_memdup2 (argv_owned, (gsize) (*argc + 1) * sizeof (char *));
  int argc_copy = *argc;
  if (!g_option_context_parse (ctx, &argc_copy, &argv_copy, &error))
    {
      g_printerr ("%s\n", error->message);
      cli_options_clear (&opts);
      *exit_code = 2;
      return TRUE;
    }

  if (opts.completion_catalog != NULL)
    {
      *exit_code = cli_complete_catalog (opts.completion_catalog);
      cli_options_clear (&opts);
      return TRUE;
    }

  const char *positional_mrpack = NULL;
  gboolean extra_positional = FALSE;
  gboolean after_double_dash = FALSE;
  for (int i = 1; i < argc_copy; i++)
    {
      if (!after_double_dash && g_strcmp0 (argv_copy[i], "--") == 0)
        {
          after_double_dash = TRUE;
          continue;
        }
      if ((after_double_dash || saw_double_dash || argv_copy[i][0] != '-') &&
          has_mrpack_suffix (argv_copy[i]) && positional_mrpack == NULL)
        positional_mrpack = argv_copy[i];
      else
        extra_positional = TRUE;
    }

  g_return_val_if_fail (nuvashalauncher_cli_try_run != NULL, FALSE);
  guint actions = (opts.show_version ? 1u : 0u) +
                  (opts.show_instances ? 1u : 0u) +
                  (opts.show_accounts ? 1u : 0u) +
                  (opts.list_worlds != NULL ? 1u : 0u) +
                  (opts.list_servers != NULL ? 1u : 0u) +
                  (opts.list_java ? 1u : 0u) +
                  (opts.download_java != NULL ? 1u : 0u) +
                  (opts.sign_in ? 1u : 0u) +
                  (opts.switch_account != NULL ? 1u : 0u) +
                  (opts.remove_account != NULL ? 1u : 0u) +
                  (opts.add_offline_account != NULL ? 1u : 0u) +
                  (opts.remove_instance != NULL ? 1u : 0u) +
                  (opts.create_instance != NULL ? 1u : 0u) +
                  (opts.duplicate_instance != NULL ? 1u : 0u) +
                  (opts.create_shortcut != NULL ? 1u : 0u) +
                  (opts.export_instance != NULL ? 1u : 0u) +
                  (opts.clear_cache ? 1u : 0u) +
                  (opts.launch_key != NULL ? 1u : 0u) +
                  (opts.import_path != NULL ? 1u : 0u) +
                  (positional_mrpack != NULL ? 1u : 0u);

  const char *err_msg = NULL;
  if (extra_positional)
    err_msg = "unexpected positional argument";
  else if (actions > 1)
    err_msg = "multiple conflicting actions specified";
  else if (opts.account_key != NULL && opts.launch_key == NULL)
    err_msg = "--account can only be used with --launch";
  else if ((opts.offline || opts.offline_username != NULL) &&
           opts.launch_key == NULL && opts.create_shortcut == NULL)
    err_msg = "--offline and --username can only be used with --launch or --create-shortcut";
  else if (opts.account_key != NULL && (opts.offline || opts.offline_username != NULL))
    err_msg = "--account cannot be used with --offline or --username";
  else if (opts.offline_username != NULL &&
           !cli_username_is_valid (g_strstrip (opts.offline_username)))
    err_msg = "--username must be 1-16 characters (letters, numbers, and underscores only)";
  else if ((opts.server_address != NULL || opts.world_name != NULL) &&
           opts.launch_key == NULL && opts.create_shortcut == NULL)
    err_msg = "--server and --world can only be used with --launch or --create-shortcut";
  else if (opts.server_address != NULL && opts.world_name != NULL)
    err_msg = "--server and --world cannot be used together";
  else if (opts.custom_name != NULL &&
           opts.duplicate_instance == NULL && opts.create_shortcut == NULL &&
           opts.import_path == NULL)
    err_msg = "--name can only be used with --duplicate-instance, --create-shortcut, or --import";
  else if (opts.shortcut_desktop && opts.create_shortcut == NULL)
    err_msg = "--desktop can only be used with --create-shortcut";
  else if (opts.keep_files && opts.remove_instance == NULL)
    err_msg = "--keep-files can only be used with --remove-instance";
  else if ((opts.mc_version != NULL || opts.loader_name != NULL || opts.loader_version != NULL) &&
           opts.create_instance == NULL)
    err_msg = "--mc-version, --loader, and --loader-version require --create-instance";
  else if (opts.create_instance != NULL && (opts.mc_version == NULL || *opts.mc_version == '\0'))
    err_msg = "--create-instance requires --mc-version";
  else if (opts.loader_version != NULL &&
           (opts.loader_name == NULL ||
            g_ascii_strcasecmp (opts.loader_name, "vanilla") == 0 ||
            g_ascii_strcasecmp (opts.loader_name, "custom") == 0))
    err_msg = "--loader-version cannot be used with vanilla or custom loader";
  else if ((opts.ram != NULL || opts.min_ram != NULL || opts.jvm_args != NULL || opts.quiet) &&
           opts.launch_key == NULL)
    err_msg = "--ram, --min-ram, --jvm-args, and --quiet can only be used with --launch";
  else if (opts.ram != NULL &&
           !g_ascii_string_to_signed (opts.ram, 10, 1, G_MAXINT, &ram_mib, NULL))
    err_msg = "--ram must be a positive number of MiB";
  else if (opts.min_ram != NULL &&
           !g_ascii_string_to_signed (opts.min_ram, 10, 1, G_MAXINT, &min_ram_mib, NULL))
    err_msg = "--min-ram must be a positive number of MiB";
  else if (ram_mib > 0 && min_ram_mib > 0 && min_ram_mib > ram_mib)
    err_msg = "--min-ram cannot exceed --ram";
  else if (opts.output_path != NULL && opts.export_instance == NULL)
    err_msg = "--output can only be used with --export-instance";
  else if (opts.export_format != NULL && opts.export_instance == NULL)
    err_msg = "--format can only be used with --export-instance";
  else if (opts.export_instance != NULL &&
           (opts.export_format == NULL ||
            (g_ascii_strcasecmp (opts.export_format, "mrpack") != 0 &&
             g_ascii_strcasecmp (opts.export_format, "zip") != 0)))
    err_msg = "--export-instance requires --format (mrpack or zip)";
  else if (opts.json_output && !opts.show_instances && !opts.show_accounts &&
           opts.list_worlds == NULL && opts.list_servers == NULL && !opts.list_java &&
           opts.create_instance == NULL && opts.duplicate_instance == NULL &&
           opts.create_shortcut == NULL && opts.import_path == NULL)
    err_msg = "--json can only be used with --list-*, --create-instance, --duplicate-instance, --create-shortcut, or --import";
  else if (opts.completion_values && opts.json_output)
    err_msg = "--completion-values cannot be used with --json";
  else if (opts.completion_values && !opts.show_instances && !opts.show_accounts &&
           opts.list_worlds == NULL && opts.list_servers == NULL)
    err_msg = "--completion-values can only be used with --list-instances, --list-accounts, --list-worlds, or --list-servers";

  if (err_msg != NULL)
    {
      g_printerr ("%s; run with --help for usage.\n", err_msg);
      cli_options_clear (&opts);
      *exit_code = 2;
      return TRUE;
    }

  CliListFormat list_format = opts.completion_values ? CLI_LIST_COMPLETION :
    opts.json_output ? CLI_LIST_JSON : CLI_LIST_TABLE;

  if (opts.show_version)
    {
      g_print ("Nuvasha Launcher %s\n", NUVASHALAUNCHER_VERSION);
      *exit_code = 0;
    }
  else if (opts.show_instances)
    *exit_code = cli_list_instances (list_format);
  else if (opts.show_accounts)
    *exit_code = cli_list_accounts (list_format);
  else if (opts.list_worlds != NULL)
    *exit_code = cli_list_worlds (opts.list_worlds, list_format);
  else if (opts.list_servers != NULL)
    *exit_code = cli_list_servers (opts.list_servers, list_format);
  else if (opts.list_java)
    *exit_code = cli_list_java (opts.json_output);
  else if (opts.download_java != NULL)
    *exit_code = cli_download_java_headless (opts.download_java);
  else if (opts.sign_in)
    *exit_code = cli_sign_in_microsoft ();
  else if (opts.switch_account != NULL)
    *exit_code = cli_change_account (opts.switch_account, FALSE);
  else if (opts.remove_account != NULL)
    *exit_code = cli_change_account (opts.remove_account, TRUE);
  else if (opts.add_offline_account != NULL)
    *exit_code = cli_add_offline_account (opts.add_offline_account);
  else if (opts.create_instance != NULL)
    *exit_code = cli_create_instance (opts.create_instance, opts.mc_version,
                                  opts.loader_name, opts.loader_version,
                                  opts.json_output);
  else if (opts.duplicate_instance != NULL)
    *exit_code = cli_duplicate_instance (opts.duplicate_instance, opts.custom_name,
                                         opts.json_output);
  else if (opts.create_shortcut != NULL)
    *exit_code = cli_create_shortcut (opts.create_shortcut, opts.custom_name,
                                      opts.world_name, opts.server_address,
                                      opts.offline, opts.offline_username,
                                      opts.shortcut_desktop, opts.json_output);
  else if (opts.import_path != NULL)
    *exit_code = cli_import_modpack (opts.import_path, opts.custom_name, opts.json_output);
  else if (opts.remove_instance != NULL)
    *exit_code = cli_remove_instance (opts.remove_instance, opts.keep_files);
  else if (opts.export_instance != NULL)
    *exit_code = cli_export_instance (opts.export_instance, opts.output_path, opts.export_format);
  else if (opts.clear_cache)
    *exit_code = cli_clear_cache ();
  else if (opts.launch_key != NULL)
    *exit_code = cli_launch_headless (opts.launch_key, opts.account_key,
                                  opts.offline, opts.offline_username,
                                  opts.world_name, opts.server_address,
                                  (int) ram_mib, (int) min_ram_mib, opts.jvm_args, opts.quiet);
  else
    {
      cli_options_clear (&opts);
      return FALSE;
    }

  cli_options_clear (&opts);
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
  const int width = 24;
  gint64 now_us;
  int percent;
  int filled;
  char fill_buf[25];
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
            fprintf (stderr, "%s (%d%%)...\n", text, percent);
          else
            fprintf (stderr, "%s...\n", text);
          fflush (stderr);
        }
      else if (milestone > bar->last_milestone && milestone > 0)
        {
          bar->last_milestone = milestone;
          fprintf (stderr, "%s (%d%%)...\n", text, milestone);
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
      fprintf (stderr, "\r\033[K%-24.24s [........................]", text);
      fflush (stderr);
      return;
    }

  filled = (percent * width) / 100;
  if (filled > width)
    filled = width;

  for (int i = 0; i < width; i++)
    fill_buf[i] = (i < filled) ? '#' : '-';
  fill_buf[width] = '\0';

  fprintf (stderr, "\r\033[K%-24.24s [%s] %3d%%", text, fill_buf, percent);
  fflush (stderr);
}

void
cli_progress_finish (CliProgressBar *bar)
{
  if (bar == NULL || !bar->active)
    return;

  /* Erase the transient bar without leaving padding in copied output. */
  fputs ("\r\033[K", stderr);
  fflush (stderr);
  bar->active = FALSE;
  bar->last_percent = -1;
}
