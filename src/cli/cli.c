/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"

#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
  gboolean show_version;
  gboolean show_instances;
  gboolean show_accounts;
  gboolean list_java;
  gboolean sign_in;
  gboolean json_output;
  gboolean headless;
  gboolean keep_files;
  gboolean clear_cache;
  char *import_path;
  char *launch_key;
  char *account_key;
  char *server_address;
  char *world_name;
  char *list_worlds;
  char *list_servers;
  char *switch_account;
  char *remove_account;
  char *add_offline_account;
  char *remove_instance;
  char *create_instance;
  char *mc_version;
  char *loader_name;
  char *loader_version;
  char *export_instance;
  char *output_path;
  char *download_java;
} CliOptions;

static void
cli_options_clear (CliOptions *opts)
{
  g_free (opts->import_path);
  g_free (opts->launch_key);
  g_free (opts->account_key);
  g_free (opts->server_address);
  g_free (opts->world_name);
  g_free (opts->list_worlds);
  g_free (opts->list_servers);
  g_free (opts->switch_account);
  g_free (opts->remove_account);
  g_free (opts->add_offline_account);
  g_free (opts->remove_instance);
  g_free (opts->create_instance);
  g_free (opts->mc_version);
  g_free (opts->loader_name);
  g_free (opts->loader_version);
  g_free (opts->export_instance);
  g_free (opts->output_path);
  g_free (opts->download_java);
}

static GOptionContext *
build_option_context (CliOptions *opts)
{
  const GOptionEntry entries[] = {
    { "version", 0, 0, G_OPTION_ARG_NONE, &opts->show_version,
      "Show the version", NULL },
    { "import", 'i', 0, G_OPTION_ARG_FILENAME, &opts->import_path,
      "Import a local .mrpack", "FILE" },
    { "launch", 'l', 0, G_OPTION_ARG_STRING, &opts->launch_key,
      "Launch an instance by UUID or name", "INSTANCE" },
    { "headless", 0, 0, G_OPTION_ARG_NONE, &opts->headless,
      "Run --launch or --import without opening a window", NULL },
    { "account", 0, 0, G_OPTION_ARG_STRING, &opts->account_key,
      "Use this account for --launch", "ACCOUNT" },
    { "server", 's', 0, G_OPTION_ARG_STRING, &opts->server_address,
      "Join a server directly when using --launch", "ADDRESS" },
    { "world", 0, 0, G_OPTION_ARG_STRING, &opts->world_name,
      "Join a singleplayer world directly when using --launch", "WORLD" },
    { "list-instances", 0, 0, G_OPTION_ARG_NONE, &opts->show_instances,
      "List instances", NULL },
    { "list-accounts", 0, 0, G_OPTION_ARG_NONE, &opts->show_accounts,
      "List accounts", NULL },
    { "list-worlds", 0, 0, G_OPTION_ARG_STRING, &opts->list_worlds,
      "List singleplayer worlds for an instance", "INSTANCE" },
    { "list-servers", 0, 0, G_OPTION_ARG_STRING, &opts->list_servers,
      "List saved servers for an instance", "INSTANCE" },
    { "list-java", 0, 0, G_OPTION_ARG_NONE, &opts->list_java,
      "List detected Java runtimes", NULL },
    { "download-java", 0, 0, G_OPTION_ARG_STRING, &opts->download_java,
      "Download an Eclipse Temurin Java runtime (e.g. 21, 17, 8)", "MAJOR" },
    { "json", 0, 0, G_OPTION_ARG_NONE, &opts->json_output,
      "Format --list-* output as JSON", NULL },
    { "sign-in", 0, 0, G_OPTION_ARG_NONE, &opts->sign_in,
      "Sign in with a Microsoft account (device-code flow)", NULL },
    { "switch-account", 0, 0, G_OPTION_ARG_STRING, &opts->switch_account,
      "Make an account active", "ACCOUNT" },
    { "remove-account", 0, 0, G_OPTION_ARG_STRING, &opts->remove_account,
      "Remove an account by UUID or name", "ACCOUNT" },
    { "add-offline-account", 0, 0, G_OPTION_ARG_STRING, &opts->add_offline_account,
      "Create and activate an offline account", "NAME" },
    { "create-instance", 0, 0, G_OPTION_ARG_STRING, &opts->create_instance,
      "Create a new instance", "NAME" },
    { "mc-version", 0, 0, G_OPTION_ARG_STRING, &opts->mc_version,
      "Minecraft version for --create-instance", "VERSION" },
    { "loader", 0, 0, G_OPTION_ARG_STRING, &opts->loader_name,
      "Mod loader for --create-instance (vanilla, fabric, forge, neoforge, quilt)",
      "LOADER" },
    { "loader-version", 0, 0, G_OPTION_ARG_STRING, &opts->loader_version,
      "Loader version for --create-instance", "VERSION" },
    { "remove-instance", 0, 0, G_OPTION_ARG_STRING, &opts->remove_instance,
      "Remove an instance by UUID or name", "INSTANCE" },
    { "keep-files", 0, 0, G_OPTION_ARG_NONE, &opts->keep_files,
      "Keep instance files on disk when using --remove-instance", NULL },
    { "export-instance", 0, 0, G_OPTION_ARG_STRING, &opts->export_instance,
      "Export an instance to a .mrpack archive", "INSTANCE" },
    { "output", 'o', 0, G_OPTION_ARG_FILENAME, &opts->output_path,
      "Output .mrpack path for --export-instance", "FILE" },
    { "clear-cache", 0, 0, G_OPTION_ARG_NONE, &opts->clear_cache,
      "Clear the global download cache", NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL }
  };

  GOptionContext *ctx = g_option_context_new ("[FILE.mrpack]");
  g_option_context_add_main_entries (ctx, entries, NULL);
  g_option_context_set_help_enabled (ctx, FALSE);
  return ctx;
}

void
nuvashalauncher_cli_add_options (GApplication *app)
{
  const GOptionEntry entries[] = {
    { "version", 0, 0, G_OPTION_ARG_NONE, NULL, "Show the version", NULL },
    { "import", 'i', 0, G_OPTION_ARG_FILENAME, NULL, "Import a local .mrpack", "FILE" },
    { "launch", 'l', 0, G_OPTION_ARG_STRING, NULL, "Launch an instance by UUID or name", "INSTANCE" },
    { "headless", 0, 0, G_OPTION_ARG_NONE, NULL, "Run --launch or --import without opening a window", NULL },
    { "account", 0, 0, G_OPTION_ARG_STRING, NULL, "Use this account for --launch", "ACCOUNT" },
    { "server", 's', 0, G_OPTION_ARG_STRING, NULL, "Join a server directly when using --launch", "ADDRESS" },
    { "world", 0, 0, G_OPTION_ARG_STRING, NULL, "Join a singleplayer world directly when using --launch", "WORLD" },
    { "list-instances", 0, 0, G_OPTION_ARG_NONE, NULL, "List instances", NULL },
    { "list-accounts", 0, 0, G_OPTION_ARG_NONE, NULL, "List accounts", NULL },
    { "list-worlds", 0, 0, G_OPTION_ARG_STRING, NULL, "List singleplayer worlds for an instance", "INSTANCE" },
    { "list-servers", 0, 0, G_OPTION_ARG_STRING, NULL, "List saved servers for an instance", "INSTANCE" },
    { "list-java", 0, 0, G_OPTION_ARG_NONE, NULL, "List detected Java runtimes", NULL },
    { "download-java", 0, 0, G_OPTION_ARG_STRING, NULL, "Download an Eclipse Temurin Java runtime (e.g. 21, 17, 8)", "MAJOR" },
    { "json", 0, 0, G_OPTION_ARG_NONE, NULL, "Format --list-* output as JSON", NULL },
    { "sign-in", 0, 0, G_OPTION_ARG_NONE, NULL, "Sign in with a Microsoft account (device-code flow)", NULL },
    { "switch-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Make an account active", "ACCOUNT" },
    { "remove-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an account by UUID or name", "ACCOUNT" },
    { "add-offline-account", 0, 0, G_OPTION_ARG_STRING, NULL, "Create and activate an offline account", "NAME" },
    { "create-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Create a new instance", "NAME" },
    { "mc-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Minecraft version for --create-instance", "VERSION" },
    { "loader", 0, 0, G_OPTION_ARG_STRING, NULL, "Mod loader for --create-instance (vanilla, fabric, forge, neoforge, quilt)", "LOADER" },
    { "loader-version", 0, 0, G_OPTION_ARG_STRING, NULL, "Loader version for --create-instance", "VERSION" },
    { "remove-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Remove an instance by UUID or name", "INSTANCE" },
    { "keep-files", 0, 0, G_OPTION_ARG_NONE, NULL, "Keep instance files on disk when using --remove-instance", NULL },
    { "export-instance", 0, 0, G_OPTION_ARG_STRING, NULL, "Export an instance to a .mrpack archive", "INSTANCE" },
    { "output", 'o', 0, G_OPTION_ARG_FILENAME, NULL, "Output .mrpack path for --export-instance", "FILE" },
    { "clear-cache", 0, 0, G_OPTION_ARG_NONE, NULL, "Clear the global download cache", NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL }
  };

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

gboolean
cli_on_scope_signal (gpointer user_data)
{
  NuvashaLauncherTaskScope **scope_ptr = user_data;

  if (scope_ptr != NULL && *scope_ptr != NULL)
    nuvashalauncher_task_scope_cancel (*scope_ptr);

  return G_SOURCE_REMOVE;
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
    }
  return FALSE;
}

gboolean
nuvashalauncher_cli_try_run (int *argc, char ***argv, int *exit_code)
{
  CliOptions opts = { 0 };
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

  const char *positional_mrpack = NULL;
  for (int i = 1; i < argc_copy; i++)
    if (argv_copy[i][0] != '-' && g_str_has_suffix (argv_copy[i], ".mrpack"))
      {
        positional_mrpack = argv_copy[i];
        break;
      }

  const char *import_target = opts.import_path != NULL ? opts.import_path : positional_mrpack;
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
                  (opts.export_instance != NULL ? 1u : 0u) +
                  (opts.clear_cache ? 1u : 0u) +
                  (opts.launch_key != NULL ? 1u : 0u) +
                  (import_target != NULL ? 1u : 0u);

  const char *err_msg = NULL;
  if (actions > 1)
    err_msg = "multiple conflicting actions specified";
  else if (opts.account_key != NULL && opts.launch_key == NULL)
    err_msg = "--account can only be used with --launch";
  else if ((opts.server_address != NULL || opts.world_name != NULL) && opts.launch_key == NULL)
    err_msg = "--server and --world can only be used with --launch";
  else if (opts.server_address != NULL && opts.world_name != NULL)
    err_msg = "--server and --world cannot be used together";
  else if (opts.headless && opts.launch_key == NULL && import_target == NULL)
    err_msg = "--headless requires --launch or --import";
  else if (opts.keep_files && opts.remove_instance == NULL)
    err_msg = "--keep-files can only be used with --remove-instance";
  else if ((opts.mc_version != NULL || opts.loader_name != NULL || opts.loader_version != NULL) &&
           opts.create_instance == NULL)
    err_msg = "--mc-version, --loader, and --loader-version require --create-instance";
  else if (opts.create_instance != NULL && (opts.mc_version == NULL || *opts.mc_version == '\0'))
    err_msg = "--create-instance requires --mc-version";
  else if (opts.output_path != NULL && opts.export_instance == NULL)
    err_msg = "--output can only be used with --export-instance";
  else if (opts.export_instance != NULL && (opts.output_path == NULL || *opts.output_path == '\0'))
    err_msg = "--export-instance requires --output";
  else if (opts.json_output && !opts.show_instances && !opts.show_accounts &&
           opts.list_worlds == NULL && opts.list_servers == NULL && !opts.list_java)
    err_msg = "--json can only be used with --list-* commands";

  if (err_msg != NULL)
    {
      g_printerr ("%s; run with --help for usage.\n", err_msg);
      cli_options_clear (&opts);
      *exit_code = 2;
      return TRUE;
    }

  if (opts.show_version)
    {
      g_print ("Nuvasha Launcher %s\n", NUVASHALAUNCHER_VERSION);
      *exit_code = 0;
    }
  else if (opts.show_instances)
    *exit_code = cli_list_instances (opts.json_output);
  else if (opts.show_accounts)
    *exit_code = cli_list_accounts (opts.json_output);
  else if (opts.list_worlds != NULL)
    *exit_code = cli_list_worlds (opts.list_worlds, opts.json_output);
  else if (opts.list_servers != NULL)
    *exit_code = cli_list_servers (opts.list_servers, opts.json_output);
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
                                  opts.loader_name, opts.loader_version);
  else if (opts.remove_instance != NULL)
    *exit_code = cli_remove_instance (opts.remove_instance, opts.keep_files);
  else if (opts.export_instance != NULL)
    *exit_code = cli_export_instance (opts.export_instance, opts.output_path);
  else if (opts.clear_cache)
    *exit_code = cli_clear_cache ();
  else if (import_target != NULL && opts.headless)
    *exit_code = cli_import_modpack_headless (import_target);
  else if (opts.launch_key != NULL && opts.headless)
    *exit_code = cli_launch_headless (opts.launch_key, opts.account_key,
                                  opts.world_name, opts.server_address);
  else
    {
      cli_options_clear (&opts);
      return FALSE;
    }

  cli_options_clear (&opts);
  return TRUE;
}
