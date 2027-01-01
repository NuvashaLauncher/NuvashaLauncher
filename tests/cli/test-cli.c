/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cli-private.h"
#include "accounts/accounts.h"
#include "util/fs.h"
#include "instance/instance-manager.h"
#include "minecraft/nbt.h"
#include "accounts/secret-store.h"
#include "test-common.h"

#include <gio/gio.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static char *data_home;

static void
assert_exit_code (int status, int expected)
{
  g_assert_true (WIFEXITED (status));
  g_assert_cmpint (WEXITSTATUS (status), ==, expected);
}

static char *
run_cli_capture (const char * const *args, int *status, char **stderr_text)
{
  g_autoptr (GPtrArray) argv = g_ptr_array_new ();
  gchar **env = g_get_environ ();
  char *output = NULL;
  char *errors = NULL;
  g_autoptr (GError) error = NULL;

  g_ptr_array_add (argv, (gpointer) NUVASHALAUNCHER_BIN);
  for (guint i = 0; args[i] != NULL; i++)
    g_ptr_array_add (argv, (gpointer) args[i]);
  g_ptr_array_add (argv, NULL);

  env = g_environ_setenv (env, "XDG_DATA_HOME", data_home, TRUE);
  env = g_environ_setenv (env, "GSETTINGS_BACKEND", "memory", TRUE);
  env = g_environ_unsetenv (env, "DISPLAY");
  env = g_environ_unsetenv (env, "WAYLAND_DISPLAY");
  g_assert_true (g_spawn_sync (NULL, (char **) argv->pdata, env, G_SPAWN_SEARCH_PATH,
                               NULL, NULL, &output, &errors, status, &error));
  g_assert_no_error (error);
  g_strfreev (env);
  if (stderr_text)
    *stderr_text = errors;
  else
    g_free (errors);
  return output;
}

static char *
run_cli_v (const char * const *args, int *status)
{
  return run_cli_capture (args, status, NULL);
}

static char *
run_cli (const char *first, const char *second, int *status)
{
  const char *args[] = { first, second, NULL };
  return run_cli_v (args, status);
}

enum { ANY_FAILURE = -1 };

typedef struct
{
  const char * const *args;
  char *stdout_buf;
  int expected_status;
  int exit_status;
  gboolean exited;
  int *remaining;
} CliBatchItem;

static void
on_cli_batch_done (GObject *source, GAsyncResult *res, gpointer user_data)
{
  CliBatchItem *item = user_data;
  GSubprocess *proc = G_SUBPROCESS (source);
  g_autoptr (GError) error = NULL;

  g_assert_true (g_subprocess_communicate_utf8_finish (proc, res,
                                                      &item->stdout_buf,
                                                      NULL, &error));
  g_assert_no_error (error);
  item->exited = g_subprocess_get_if_exited (proc);
  item->exit_status = item->exited ? g_subprocess_get_exit_status (proc) : -1;
  (*item->remaining)--;
}

static void
run_cli_batch (CliBatchItem *items, size_t count)
{
  g_autoptr (GSubprocessLauncher) launcher =
    g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                               G_SUBPROCESS_FLAGS_STDERR_PIPE);
  int remaining = (int) count;

  g_subprocess_launcher_setenv (launcher, "XDG_DATA_HOME", data_home, TRUE);
  g_subprocess_launcher_setenv (launcher, "GSETTINGS_BACKEND", "memory", TRUE);
  g_subprocess_launcher_unsetenv (launcher, "DISPLAY");
  g_subprocess_launcher_unsetenv (launcher, "WAYLAND_DISPLAY");

  for (size_t i = 0; i < count; i++)
    {
      g_autoptr (GPtrArray) argv = g_ptr_array_new ();
      g_autoptr (GError) error = NULL;
      g_autoptr (GSubprocess) proc = NULL;

      g_ptr_array_add (argv, (gpointer) NUVASHALAUNCHER_BIN);
      for (guint j = 0; items[i].args[j] != NULL; j++)
        g_ptr_array_add (argv, (gpointer) items[i].args[j]);
      g_ptr_array_add (argv, NULL);

      items[i].remaining = &remaining;
      proc = g_subprocess_launcher_spawnv (launcher,
                                           (const char * const *) argv->pdata,
                                           &error);
      g_assert_no_error (error);
      g_assert_nonnull (proc);
      g_subprocess_communicate_utf8_async (proc, NULL, NULL,
                                           on_cli_batch_done, &items[i]);
    }

  while (remaining > 0)
    g_main_context_iteration (NULL, TRUE);

  for (size_t i = 0; i < count; i++)
    {
      g_assert_true (items[i].exited);
      if (items[i].expected_status == ANY_FAILURE)
        g_assert_cmpint (items[i].exit_status, !=, 0);
      else
        g_assert_cmpint (items[i].exit_status, ==, items[i].expected_status);
    }
}

static void
test_account_commands (void)
{
  g_autoptr (NuvashaLauncherAccounts) accounts =
    nuvashalauncher_accounts_new ();
  g_autoptr (NuvashaLauncherAccount) first = NULL;
  g_autoptr (NuvashaLauncherAccount) second = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *output = NULL;
  g_autofree char *accounts_dir = NULL;
  int status = -1;

  accounts_dir = g_build_filename (data_home, "nuvashalauncher", NULL);
  g_assert_cmpint (g_mkdir_with_parents (accounts_dir, 0700), ==, 0);

  first = nuvashalauncher_account_new_offline ("Alex", &error);
  g_assert_no_error (error);
  second = nuvashalauncher_account_new_offline ("Steve", &error);
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, first, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_accounts_add (accounts, second, &error));
  g_assert_no_error (error);
  nuvashalauncher_accounts_flush_sync (accounts, NULL);

  output = run_cli ("--list-accounts", NULL, &status);
  g_assert_cmpint (status, ==, 0);
  g_assert_nonnull (strstr (output, first->uuid));
  g_assert_nonnull (strstr (output, "Alex"));
  g_assert_nonnull (strstr (output, second->uuid));
  g_assert_nonnull (strstr (output, "Steve"));
  g_clear_pointer (&output, g_free);

  output = run_cli ("--switch-account", "Alex", &status);
  g_assert_cmpint (status, ==, 0);
  g_clear_pointer (&output, g_free);
  g_clear_object (&accounts);
  accounts = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (accounts, NULL);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (accounts), ==, first->id);

  output = run_cli ("--remove-account", second->uuid, &status);
  g_assert_cmpint (status, ==, 0);
  g_clear_pointer (&output, g_free);
  g_clear_object (&accounts);
  accounts = nuvashalauncher_accounts_new ();
  nuvashalauncher_accounts_load_sync (accounts, NULL);
  g_assert_cmpuint (nuvashalauncher_accounts_count (accounts), ==, 1);
  g_assert_nonnull (nuvashalauncher_accounts_find (accounts, first->id));

  output = run_cli ("--remove-account", "does-not-exist", &status);
  g_assert_cmpint (status, !=, 0);
  g_clear_pointer (&output, g_free);

  test_secret_store_remove_account (first->id);
  test_secret_store_remove_account (second->id);
  test_secret_store_clear_active ();
}

static void
test_remove_instance_command (void)
{
  g_autofree char *manager_path =
    g_build_filename (data_home, "nuvashalauncher", NULL);
  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (manager_path);
  g_autoptr (NuvashaLauncherInstanceManager) reloaded = NULL;
  g_autoptr (NuvashaLauncherInstance) instance = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *output = NULL;
  g_autofree char *directory = NULL;
  int status = -1;

  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  instance = nuvashalauncher_instance_manager_create (manager, "CLI Test Instance", NULL,
                                               "1.20.1", NUVASHALAUNCHER_LOADER_VANILLA,
                                               NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (instance);
  g_object_get (instance, "directory", &directory, NULL);

  output = run_cli ("--remove-instance", nuvashalauncher_instance_get_id (instance), &status);
  g_assert_cmpint (status, !=, 0);
  g_assert_true (g_file_test (directory, G_FILE_TEST_IS_DIR));
  g_clear_pointer (&output, g_free);
  const char *args[] = { "--remove-instance", nuvashalauncher_instance_get_id (instance),
                         "--confirm-delete", NULL };
  output = run_cli_v (args, &status);
  g_assert_cmpint (status, ==, 0);
  g_clear_pointer (&output, g_free);

  reloaded = nuvashalauncher_instance_manager_new (manager_path);
  g_assert_true (nuvashalauncher_instance_manager_load (reloaded, &error));
  g_assert_no_error (error);
  g_assert_null (nuvashalauncher_instance_manager_get_by_id (
    reloaded, nuvashalauncher_instance_get_id (instance)));
  g_assert_false (g_file_test (directory, G_FILE_TEST_EXISTS));

  g_print ("ok - the instance CLI command removes metadata and files\n");
}

static char *
read_cli_file (const char *root, const char *relative)
{
  g_autofree char *path = g_build_filename (root, relative, NULL);
  g_autoptr (GError) error = NULL;
  char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, &error))
    g_error ("%s", error->message);
  return text;
}

static void
check_cli_documentation (const char *help)
{
  g_autofree char *source = read_cli_file (NUVASHALAUNCHER_SRC_DIR, "cli/cli.c");
  g_autofree char *bash = read_cli_file (NUVASHALAUNCHER_SOURCE_DATA_DIR,
                                         "completions/nuvashalauncher.bash");
  g_autofree char *roff = read_cli_file (NUVASHALAUNCHER_SOURCE_DATA_DIR, "man/nuvashalauncher.1");
  /* A comment mentioning --version must not count as documentation. */
  g_auto (GStrv) lines = g_strsplit (roff, "\n", -1);
  for (guint i = 0; lines[i]; i++)
    if (g_str_has_prefix (lines[i], ".\\\""))
      lines[i][0] = '\0';
  g_autofree char *body = g_strjoinv ("\n", lines);
  g_auto (GStrv) parts = g_strsplit (body, "\\-", -1);
  g_autofree char *man = g_strjoinv ("-", parts);

  /* Check public declarations even if a flag disappears from --help. */
  const char *table = strstr (source, "cli_option_templates[]");
  g_assert_nonnull (table);
  const char *end = strstr (table, "};");
  g_assert_nonnull (end);
  g_autoptr (GRegex) entry = g_regex_new ("\\{\\s*\"([a-z0-9-]+)\"\\s*,[^,]+,\\s*([^,]+),",
                                         0, 0, NULL);
  g_autoptr (GMatchInfo) match = NULL;
  g_autoptr (GHashTable) flags = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_regex_match_full (entry, table, end - table, 0, 0, &match, NULL);
  while (g_match_info_matches (match))
    {
      g_autofree char *attributes = g_match_info_fetch (match, 2);
      if (!strstr (attributes, "G_OPTION_FLAG_HIDDEN"))
        g_hash_table_add (flags, g_match_info_fetch (match, 1));
      g_match_info_next (match, NULL);
    }
  g_assert_cmpuint (g_hash_table_size (flags), >=, 20);

  /* Include flags referenced in descriptions, excluding the --list- prefix. */
  g_clear_pointer (&match, g_match_info_free);
  g_autoptr (GRegex) option = g_regex_new ("--([a-zA-Z][a-zA-Z0-9-]*)", 0, 0, NULL);
  g_regex_match (option, help, 0, &match);
  while (g_match_info_matches (match))
    {
      g_autofree char *name = g_match_info_fetch (match, 1);
      if (!g_str_equal (name, "list-"))
        g_hash_table_add (flags, g_steal_pointer (&name));
      g_match_info_next (match, NULL);
    }

  GHashTableIter iter;
  gpointer key;
  g_hash_table_iter_init (&iter, flags);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      const char *name = key;
      g_autofree char *pattern = g_strdup_printf ("(?<![\\w-])--%s(?![\\w-])", name);
      if (!g_regex_match_simple (pattern, bash, 0, 0))
        g_error ("Missing --%s in Bash completion", name);
      if (!g_regex_match_simple (pattern, man, 0, 0))
        g_error ("Missing --%s in the manual", name);
    }
}

static void
check_cli_arguments (void)
{
  const char *help_args[] = { "--help", NULL };
  const char *srv_args[] = { "--server", "play.example.com", NULL };
  const char *both_args[] = { "--launch", "Inst", "--server", "play.example.com",
                              "--world", "MyWorld", NULL };
  const char *cache_args[] = { "--clear-cache", NULL };
  const char *missing_launch[] = { "--launch", "DoesNotExist", NULL };
  const char *missing_worlds[] = { "--list-worlds", "DoesNotExist", "--json", NULL };
  const char *missing_servers[] = { "--list-servers", "DoesNotExist", "--json", NULL };
  const char *missing_acct[] = { "--switch-account", "NoSuchPlayer", NULL };
  const char *zero_ram[] = { "--launch", "Inst", "--ram", "0", NULL };
  const char *negative_ram[] = { "--ram=-1", "--version", NULL };
  const char *vanilla_loader_ver[] = { "--create-instance", "V", "--mc-version", "1.20.4",
                                       "--loader", "vanilla", "--loader-version", "1.0", NULL };
  const char *offline_no_launch[] = { "--offline", NULL };
  const char *user_no_launch[] = { "--username", "Steve", NULL };
  const char *acct_and_offline[] = { "--launch", "Inst", "--account", "Alex", "--offline", NULL };
  const char *bad_user_spaces[] = { "--launch", "Inst", "--offline", "--username", "Bad Name", NULL };
  const char *bad_user_long[] = { "--launch", "Inst", "--offline", "--username", "ThisNameIsWayTooLong", NULL };
  const char *min_ram_no_launch[] = { "--min-ram", "512", NULL };
  const char *zero_min_ram[] = { "--launch", "Inst", "--min-ram", "0", NULL };
  const char *negative_min_ram[] = { "--launch", "Inst", "--min-ram", "-1", NULL };
  const char *custom_loader_ver[] = { "--create-instance", "C", "--mc-version", "1.20.4",
                                      "--loader", "custom", "--loader-version", "1.0", NULL };
  const char *name_alone[] = { "--name", "Foo", NULL };
  const char *min_gt_max_ram[] = { "--launch", "Inst", "--ram", "1024", "--min-ram", "2048", NULL };

  CliBatchItem batch[] = {
    { .args = help_args, .expected_status = 0 },
    { .args = srv_args, .expected_status = 2 },
    { .args = both_args, .expected_status = 2 },
    { .args = cache_args, .expected_status = 0 },
    { .args = missing_launch, .expected_status = ANY_FAILURE },
    { .args = missing_worlds, .expected_status = ANY_FAILURE },
    { .args = missing_servers, .expected_status = ANY_FAILURE },
    { .args = missing_acct, .expected_status = ANY_FAILURE },
    { .args = zero_ram, .expected_status = 2 },
    { .args = vanilla_loader_ver, .expected_status = 2 },
    { .args = negative_ram, .expected_status = 2 },
    { .args = offline_no_launch, .expected_status = 2 },
    { .args = user_no_launch, .expected_status = 2 },
    { .args = acct_and_offline, .expected_status = 2 },
    { .args = bad_user_spaces, .expected_status = 2 },
    { .args = bad_user_long, .expected_status = 2 },
    { .args = min_ram_no_launch, .expected_status = 2 },
    { .args = negative_min_ram, .expected_status = 2 },
    { .args = custom_loader_ver, .expected_status = 2 },
    { .args = name_alone, .expected_status = 2 },
    { .args = min_gt_max_ram, .expected_status = 2 },
    { .args = zero_min_ram, .expected_status = 1 },
  };
  run_cli_batch (batch, G_N_ELEMENTS (batch));

  g_autofree char *program = g_path_get_basename (NUVASHALAUNCHER_BIN);
  g_autofree char *usage = g_strdup_printf ("  %s [", program);
  g_assert_nonnull (strstr (batch[0].stdout_buf, usage));
  g_assert_nonnull (strstr (batch[0].stdout_buf, "--create-instance"));
  g_assert_nonnull (strstr (batch[0].stdout_buf, "--server"));
  g_assert_nonnull (strstr (batch[0].stdout_buf, "--world"));
  g_assert_nonnull (strstr (batch[0].stdout_buf, "--list-worlds"));
  g_assert_nonnull (strstr (batch[0].stdout_buf, "--list-servers"));

  check_cli_documentation (batch[0].stdout_buf);

  for (size_t i = 0; i < G_N_ELEMENTS (batch); i++)
    g_free (batch[i].stdout_buf);
}

static void
check_cli_accounts (void)
{
  g_autofree char *output = NULL;
  int status = -1;

  g_autoptr (NuvashaLauncherAccount) probe = NULL;
  g_autoptr (GError) probe_error = NULL;
  g_autoptr (NuvashaLauncherAccounts) accounts =
    nuvashalauncher_accounts_new ();
  g_autofree char *accounts_dir =
    g_build_filename (data_home, "nuvashalauncher", NULL);

  g_assert_cmpint (g_mkdir_with_parents (accounts_dir, 0700), ==, 0);
  probe = g_new0 (NuvashaLauncherAccount, 1);
  probe->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  probe->id = g_strdup ("069a79f444e94726a5befca90e38aaf5");
  probe->name = g_strdup ("CliMicrosoft");
  probe->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
  probe->access_token = g_strdup ("test-token");
  probe->expires_at = G_MAXINT64;
  if (nuvashalauncher_accounts_add (accounts, probe, &probe_error))
    {
      /* Without a Microsoft account, --add-offline-account is refused. */
      g_assert_true (nuvashalauncher_accounts_remove (accounts, probe->id, NULL));
      nuvashalauncher_accounts_flush_sync (accounts, NULL);
      output = run_cli ("--add-offline-account", "CliOffline", &status);
      g_assert_cmpint (status, !=, 0);
      g_clear_pointer (&output, g_free);

      /* With a Microsoft account stored, --add-offline-account succeeds. */
      g_assert_true (nuvashalauncher_accounts_add (accounts, probe, &probe_error));
      g_assert_no_error (probe_error);
      nuvashalauncher_accounts_flush_sync (accounts, NULL);

      output = run_cli ("--add-offline-account", "CliOffline", &status);
      g_assert_cmpint (status, ==, 0);
      g_assert_nonnull (strstr (output, "CliOffline"));
      g_clear_pointer (&output, g_free);

      {
        const char *args[] = { "--list-accounts", "--json", NULL };
        output = run_cli_v (args, &status);
        g_assert_cmpint (status, ==, 0);
        g_assert_nonnull (strstr (output, "\"name\" : \"CliOffline\""));
        g_assert_nonnull (strstr (output, "\"type\" : \"offline\""));
        g_clear_pointer (&output, g_free);
      }

      output = run_cli ("--remove-account", "CliOffline", &status);
      g_assert_cmpint (status, ==, 0);
      g_clear_pointer (&output, g_free);

      output = run_cli ("--remove-account", "CliMicrosoft", &status);
      g_assert_cmpint (status, ==, 0);
      g_clear_pointer (&output, g_free);
    }
}

static void
check_cli_instance_commands (void)
{
  g_autofree char *manager_path =
    g_build_filename (data_home, "nuvashalauncher", NULL);
  g_autofree char *mrpack_path =
    g_build_filename (data_home, "exported.mrpack", NULL);
  g_autofree char *output = NULL;
  int status = -1;

  /* --create-instance creates a Fabric instance, --list-instances --json shows it,
   * --export-instance writes a .mrpack, and --remove-instance by name with --keep-files
   * unregisters it while preserving its directory. */
  {
    const char *args[] = { "--create-instance", "CliPack", "--mc-version", "1.20.4",
                           "--loader", "fabric", NULL };
    output = run_cli_v (args, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_nonnull (strstr (output, "CliPack"));
    g_clear_pointer (&output, g_free);
  }

  {
    const char *args[] = { "--list-instances", "--json", NULL };
    g_autoptr (JsonParser) parser = json_parser_new ();
    g_autoptr (GError) parse_err = NULL;

    output = run_cli_v (args, &status);
    assert_exit_code (status, 0);
    g_assert_true (json_parser_load_from_data (parser, output, -1, &parse_err));
    g_assert_no_error (parse_err);
    JsonNode *root = json_parser_get_root (parser);
    g_assert_true (JSON_NODE_HOLDS_ARRAY (root));
    JsonArray *arr = json_node_get_array (root);
    g_assert_cmpuint (json_array_get_length (arr), ==, 1);
    JsonObject *obj = json_array_get_object_element (arr, 0);
    g_assert_cmpstr (json_object_get_string_member (obj, "name"), ==, "CliPack");
    g_assert_cmpstr (json_object_get_string_member (obj, "loader"), ==, "fabric");
    g_assert_true (json_object_has_member (obj, "memory_mib"));
    g_assert_true (json_object_has_member (obj, "min_memory_mib"));
    g_assert_true (json_object_has_member (obj, "permgen_mib"));
    g_assert_true (json_object_has_member (obj, "play_seconds"));
    g_clear_pointer (&output, g_free);
  }

  /* Launching an existing instance without any Microsoft account must exit
   * promptly with code 1 rather than hanging in the GLib main loop. */
  for (int quiet = 0; quiet <= 1; quiet++)
    {
      const char *args[] = { "--launch", "CliPack", quiet ? "--quiet" : NULL, NULL };
      g_autofree char *errors = NULL;
      output = run_cli_capture (args, &status, &errors);
      assert_exit_code (status, 1);
      g_assert_cmpstr (output, ==, "");
      g_assert_null (strchr (errors, '\033'));
      g_assert_null (strchr (errors, '\r'));
      const char *failure = strstr (errors, "[ERROR] ");
      g_assert_nonnull (failure);
      g_assert_true (g_strrstr (errors, "[ERROR] ") == failure);
      g_assert_cmpstr (strchr (failure, '\n'), ==, "\n");
      if (quiet)
        g_assert_true (failure == errors);
      else
        g_assert_nonnull (strstr (errors, "Preparing..."));
      g_clear_pointer (&output, g_free);
    }

  {
    const char *args[] = { "--export-instance", "CliPack", "--format", "mrpack",
                           "--output", mrpack_path, NULL };
    output = run_cli_v (args, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_true (g_file_test (mrpack_path, G_FILE_TEST_EXISTS));
    g_clear_pointer (&output, g_free);
  }

  /* --format zip exports in the CurseForge format, and headless --import
   * re-imports both .mrpack and CurseForge .zip archives. */
  {
    g_autofree char *zip_path = g_build_filename (data_home, "exported.zip", NULL);
    const char *args[] = { "--export-instance", "CliPack", "--format", "zip",
                           "--output", zip_path, NULL };
    output = run_cli_v (args, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_true (g_file_test (zip_path, G_FILE_TEST_EXISTS));
    g_clear_pointer (&output, g_free);

    const char *imp_mrpack[] = { "--import", mrpack_path, "--name", "Imported Mrpack", "--json", NULL };
    output = run_cli_v (imp_mrpack, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_nonnull (strstr (output, "\"name\" : \"Imported Mrpack\""));
    g_clear_pointer (&output, g_free);

    const char *imp_zip[] = { "--import", zip_path, "--name", "Imported Zip", "--json", NULL };
    output = run_cli_v (imp_zip, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_nonnull (strstr (output, "\"name\" : \"Imported Zip\""));
    g_clear_pointer (&output, g_free);
  }

  /* --duplicate-instance and --create-shortcut work headlessly. */
  {
    const char *dup_args[] = { "--duplicate-instance", "CliPack",
                               "--name", "CliPack Clone", "--json", NULL };
    output = run_cli_v (dup_args, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_nonnull (strstr (output, "\"name\" : \"CliPack Clone\""));
    g_clear_pointer (&output, g_free);

    const char *rm_clone[] = { "--remove-instance", "CliPack Clone", "--confirm-delete", NULL };
    output = run_cli_v (rm_clone, &status);
    g_assert_cmpint (status, ==, 0);
    g_clear_pointer (&output, g_free);

    const char *sc_args[] = { "--create-shortcut", "CliPack",
                              "--name", "Play CliPack",
                              "--world", "MyWorld",
                              "--offline", "--username", "Steve",
                              "--json", NULL };
    output = run_cli_v (sc_args, &status);
    g_assert_cmpint (status, ==, 0);
    g_assert_nonnull (strstr (output, ".desktop"));
    g_clear_pointer (&output, g_free);
  }

  g_autoptr (NuvashaLauncherInstanceManager) manager =
    nuvashalauncher_instance_manager_new (manager_path);
  g_autoptr (GError) error = NULL;
  g_assert_true (nuvashalauncher_instance_manager_load (manager, &error));
  g_assert_no_error (error);
  NuvashaLauncherInstance *created =
    nuvashalauncher_instance_manager_find (manager, "CliPack", &error);
  g_assert_no_error (error);
  g_assert_nonnull (created);
  g_autofree char *created_dir = NULL;
  g_object_get (created, "directory", &created_dir, NULL);

  {
    g_autofree char *world_dir = g_build_filename (created_dir, "saves", "MyWorld", NULL);
    g_autofree char *level_dat = g_build_filename (world_dir, "level.dat", NULL);
    g_autofree char *servers_dat = g_build_filename (created_dir, "servers.dat", NULL);
    g_autoptr (NuvashaLauncherNbtTag) level_root =
      nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
    NuvashaLauncherNbtTag *level_data =
      nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "Data");
    g_autoptr (NuvashaLauncherNbtTag) servers_root =
      nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
    NuvashaLauncherNbtTag *servers_list =
      nuvashalauncher_nbt_new_list ("servers", NUVASHALAUNCHER_NBT_COMPOUND);
    NuvashaLauncherNbtTag *srv =
      nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, NULL);

    g_assert_cmpint (g_mkdir_with_parents (world_dir, 0755), ==, 0);
    nuvashalauncher_nbt_compound_set (level_data,
                                      nuvashalauncher_nbt_new_string ("LevelName", "My World"));
    nuvashalauncher_nbt_compound_set (level_root, level_data);
    g_assert_true (nuvashalauncher_nbt_write_file (level_root, level_dat, TRUE, &error));
    g_assert_no_error (error);

    nuvashalauncher_nbt_compound_set (srv,
                                      nuvashalauncher_nbt_new_string ("name", "Test Server"));
    nuvashalauncher_nbt_compound_set (srv,
                                      nuvashalauncher_nbt_new_string ("ip", "play.example.com"));
    g_ptr_array_add (servers_list->v_list.items, srv);
    nuvashalauncher_nbt_compound_set (servers_root, servers_list);
    g_assert_true (nuvashalauncher_nbt_write_file (servers_root, servers_dat, FALSE, &error));
    g_assert_no_error (error);

    /* Run Bash completion against the real CLI and fixtures. */
    g_autofree char *completion_path =
      g_build_filename (NUVASHALAUNCHER_SOURCE_DATA_DIR, "completions", "nuvashalauncher.bash", NULL);
    char *completion_argv[] = {
      "bash", "--noprofile", "--norc", "-ec",
      "export XDG_DATA_HOME=$3; source \"$1\"; bin=$2; "
      "check() { expected=$1; shift; COMP_WORDS=(\"$bin\" \"$@\"); "
      "COMP_CWORD=$#; _nuvashalauncher; [[ ${COMPREPLY[0]-} == \"$expected\" ]]; }; "
      "check CliPack --launch Cli; "
      "check 1.20.4 --mc-version 1.20.4; "
      "check MyWorld --launch = CliPack --world My; "
      "check play.example.com -l CliPack -s play; "
      "check play.example.com --launch=\"CliPack\" --server play; "
      "check fabric --loader = fab; "
      "check --loader=fabric --loader=fab; "
      "check --loader-version --loader-v; "
      "check '' --ram ''; "
      "cd \"$3\"; touch 'My Pack.mrpack' 'My Pack.txt'; "
      "check 'My Pack.mrpack' --import 'My\\ Pa'; "
      "check 'My Pack.txt' -o 'My Pack.t'",
      "test-completion", completion_path, NUVASHALAUNCHER_BIN, data_home, NULL
    };
    gint completion_status;
    g_assert_true (g_spawn_sync (NULL, completion_argv, NULL, G_SPAWN_SEARCH_PATH,
                                 NULL, NULL, NULL, NULL, &completion_status, &error));
    g_assert_no_error (error);
    g_assert_true (g_spawn_check_wait_status (completion_status, &error));
    g_assert_no_error (error);

    const char *worlds_args[] = { "--list-worlds", "CliPack", "--json", NULL };
    const char *servers_args[] = { "--list-servers", "CliPack", "--json", NULL };
    const char *worlds_table[] = { "--list-worlds", "CliPack", NULL };
    const char *servers_table[] = { "--list-servers", "CliPack", NULL };
    CliBatchItem ro_batch[] = {
      { .args = worlds_args, .expected_status = 0 },
      { .args = servers_args, .expected_status = 0 },
      { .args = worlds_table, .expected_status = 0 },
      { .args = servers_table, .expected_status = 0 },
    };
    run_cli_batch (ro_batch, G_N_ELEMENTS (ro_batch));

    g_assert_nonnull (strstr (ro_batch[0].stdout_buf, "\"folder\" : \"MyWorld\""));
    g_assert_nonnull (strstr (ro_batch[0].stdout_buf, "\"name\" : \"My World\""));
    g_free (ro_batch[0].stdout_buf);

    g_assert_nonnull (strstr (ro_batch[1].stdout_buf, "\"name\" : \"Test Server\""));
    g_assert_nonnull (strstr (ro_batch[1].stdout_buf, "\"ip\" : \"play.example.com\""));
    g_free (ro_batch[1].stdout_buf);

    g_assert_nonnull (strstr (ro_batch[2].stdout_buf, "MyWorld                           My World"));
    g_assert_nonnull (strstr (ro_batch[3].stdout_buf, "Test Server                       play.example.com"));
    g_free (ro_batch[2].stdout_buf);
    g_free (ro_batch[3].stdout_buf);
  }

  {
    const char *args[] = { "--remove-instance", "CliPack", "--keep-files", NULL };
    output = run_cli_v (args, &status);
    g_assert_cmpint (status, ==, 0);
    g_clear_pointer (&output, g_free);
  }
  g_assert_true (g_file_test (created_dir, G_FILE_TEST_IS_DIR));
}

static void
check_cli_flags (void)
{
  const char *list_java_args[] = { "--list-java", "--json", NULL };
  const char *bad_java_args[] = { "--download-java", "notanumber", NULL };
  const char *bad_export_args[] = { "--export-instance", "DoesNotExist", "--format", "mrpack", NULL };
  const char *missing_format_args[] = { "--export-instance", "CliPack", NULL };
  const char *bad_output_args[] = { "--output", "out.mrpack", NULL };
  const char *bad_format_alone[] = { "--format", "zip", NULL };
  const char *bad_format_val[] = { "--export-instance", "CliPack", "--format", "tar", NULL };

  CliBatchItem extra[] = {
    { .args = list_java_args, .expected_status = 0 },
    { .args = bad_java_args, .expected_status = 2 },
    { .args = bad_export_args, .expected_status = 1 },
    { .args = bad_output_args, .expected_status = 2 },
    { .args = bad_format_alone, .expected_status = 2 },
    { .args = bad_format_val, .expected_status = 2 },
    { .args = missing_format_args, .expected_status = 2 },
  };
  run_cli_batch (extra, G_N_ELEMENTS (extra));

  g_assert_nonnull (strchr (extra[0].stdout_buf, '['));
  for (size_t i = 0; i < G_N_ELEMENTS (extra); i++)
    g_free (extra[i].stdout_buf);
}

static void
test_extended_cli_commands (void)
{
  check_cli_arguments ();
  check_cli_accounts ();
  check_cli_instance_commands ();
  check_cli_flags ();
  g_print ("ok - extended CLI commands work headlessly\n");
}

static void
test_log_format (void)
{
  static const struct {
    const char *raw;
    const char *plain;
    const char *style;
    gboolean stderr_log;
  } cases[] = {
    { "10:00:00 [state] Mods:", "Mods:", "1;94", FALSE },
    { "10:00:00 [state]   [✔] mod.jar", "  [✔] mod.jar", "1;32", FALSE },
    { "10:00:00 [state]   [✘] off.jar", "  [✘] off.jar", "1", FALSE },
    { "10:00:00 [state]   -Xmx1G", "  -Xmx1G", NULL, FALSE },
    { "10:00:00 [stderr] [main/INFO] ok", "[main/INFO] ok", NULL, FALSE },
    { "10:00:00 [stdout] true", "[10:00:00] [STDOUT] true", NULL, FALSE },
    { "10:00:00 [stderr] notice", "[10:00:00] [STDERR] notice", NULL, FALSE },
    { "10:00:00 [stderr] Failed to load plugin 'libdecor-gtk.so': failed to init",
      "[10:00:00] [ERROR] Failed to load plugin 'libdecor-gtk.so': failed to init", "91", TRUE },
    { "10:00:00 [stdout] \tat example.run()", "\tat example.run()", NULL, FALSE },
    { "10:00:00 [stdout] [10:00:00] [main/INFO] ready", "[10:00:00] [main/INFO] ready", NULL, FALSE },
    { "10:00:00 [stdout] [TRACE] test", "[TRACE] test", NULL, FALSE },
    { "10:00:00 [stdout] [DEBUG] test", "[DEBUG] test", "90", FALSE },
    { "10:00:00 [stdout] \033[33m[WARN] mod\033[0m", "[WARN] mod", "38;5;214", TRUE },
    { "10:00:00 [stdout] [main/WARN] test", "[main/WARN] test", "38;5;214", TRUE },
    { "10:00:00 [stdout] [ERROR] test", "[ERROR] test", "91", TRUE },
    { "10:00:00 [state] [FATAL] crash", "[FATAL] crash", "1;91", TRUE }
  };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    for (int mask = 0; mask < 4; mask++)
      {
        gboolean err = FALSE;
        g_autofree char *text = cli_format_launch_line (cases[i].raw, mask & 1, mask & 2, &err);
        g_assert_cmpint (err, ==, cases[i].stderr_log);
        if (cases[i].style && (mask & (err ? 2 : 1)))
          {
            g_autofree char *style = g_strdup_printf ("\033[%sm", cases[i].style);
            g_assert_nonnull (strstr (text, style));
            g_assert_nonnull (strstr (text, "\033[0m"));
          }
        else
          g_assert_cmpstr (text, ==, cases[i].plain);
      }
}

int
main (void)
{
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  data_home = g_dir_make_tmp ("nuvashalauncher-cli-XXXXXX", NULL);
  if (data_home == NULL)
    g_error ("could not make a temporary data directory");
  g_setenv ("XDG_DATA_HOME", data_home, TRUE);

  test_log_format ();
  test_account_commands ();
  test_remove_instance_command ();
  test_extended_cli_commands ();
  nuvashalauncher_fs_remove_tree (data_home);
  g_free (data_home);
  g_print ("ok - account CLI commands list, switch and remove accounts\n");
  return EXIT_SUCCESS;
}
