/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "accounts/accounts.h"
#include "test-common.h"

#include <glib/gstdio.h>

static void
check_account (gboolean write)
{
  const char *private_bus = g_getenv ("NUVASHALAUNCHER_KEYRING_TEST_BUS");
  g_assert_nonnull (private_bus);
  g_assert_cmpstr (g_getenv ("DBUS_SESSION_BUS_ADDRESS"), ==, private_bus);
  g_autoptr (GError) error = NULL;

  g_autoptr (NuvashaLauncherAccount) account = g_new0 (NuvashaLauncherAccount, 1);
  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->id = g_strdup ("0123456789abcdef0123456789abcdef");
  account->uuid = g_strdup ("01234567-89ab-cdef-0123-456789abcdef");
  account->name = g_strdup ("KeyringTest");
  account->access_token = g_strdup ("test-access-token");
  account->refresh_token = g_strdup ("test-refresh-token");
  account->expires_at = G_MAXINT64;

  if (write)
    {
      g_autoptr (NuvashaLauncherAccounts) writer = nuvashalauncher_accounts_new ();
      g_assert_true (nuvashalauncher_accounts_add (writer, account, &error));
      g_assert_no_error (error);
      g_autoptr (NuvashaLauncherAccount) offline =
        nuvashalauncher_account_new_offline ("OfflineTest", &error);
      g_assert_no_error (error);
      g_assert_true (nuvashalauncher_accounts_add (writer, offline, &error));
      g_assert_no_error (error);
      g_assert_true (nuvashalauncher_accounts_set_active (writer, account->id, &error));
      g_assert_no_error (error);
      g_assert_true (nuvashalauncher_accounts_flush_sync (writer, &error));
      g_assert_no_error (error);

      return;
    }

  g_autoptr (NuvashaLauncherAccounts) reader = nuvashalauncher_accounts_new ();
  g_assert_true (nuvashalauncher_accounts_load_sync (reader, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (nuvashalauncher_accounts_count (reader), ==, 2);
  g_assert_cmpstr (nuvashalauncher_accounts_get_active_id (reader), ==, account->id);
  const NuvashaLauncherAccount *saved = nuvashalauncher_accounts_get_active (reader);
  g_assert_nonnull (saved);
  g_assert_cmpstr (saved->id, ==, account->id);
  g_assert_cmpstr (saved->name, ==, account->name);
  g_assert_cmpstr (saved->access_token, ==, account->access_token);
  g_assert_cmpstr (saved->refresh_token, ==, account->refresh_token);
}

static void
test_secret_service (void)
{
  g_autofree char *dbus = g_find_program_in_path ("dbus-daemon");
  g_autofree char *keyring = g_find_program_in_path ("gnome-keyring-daemon");
  if (dbus == NULL || keyring == NULL)
    {
      if (g_strcmp0 (g_getenv ("NUVASHALAUNCHER_REQUIRE_INTEGRATION_TOOLS"), "1") == 0)
        g_error ("The Secret Service integration test requires dbus-daemon and gnome-keyring-daemon");
      g_test_skip ("dbus-daemon or gnome-keyring-daemon is unavailable");
      return;
    }

  g_autoptr (GError) error = NULL;
  g_autofree char *root = g_dir_make_tmp ("kr-XXXXXX", &error);
  g_assert_no_error (error);
  g_autofree char *data = g_build_filename (root, "d", NULL);
  g_autofree char *config = g_build_filename (root, "c", NULL);
  g_autofree char *runtime = g_build_filename (root, "r", NULL);
  g_assert_cmpint (g_mkdir (runtime, 0700), ==, 0);

  g_autofree char *keyrings = g_build_filename (data, "keyrings", NULL);
  g_assert_cmpint (g_mkdir_with_parents (keyrings, 0700), ==, 0);
  g_autofree char *default_file = g_build_filename (keyrings, "default", NULL);
  g_assert_true (g_file_set_contents (default_file, "login", -1, &error));
  g_assert_no_error (error);
  g_autofree char *login_keyring = g_build_filename (keyrings, "login.keyring", NULL);
  g_assert_true (g_file_set_contents (login_keyring,
                                      "[keyring]\n"
                                      "display-name=Login\n"
                                      "ctime=0\n"
                                      "mtime=0\n"
                                      "lock-on-idle=false\n"
                                      "lock-after=false\n",
                                      -1, &error));
  g_assert_no_error (error);

  /* Select the production libsecret path on a new bus with no desktop services. */
  g_autoptr (GTestDBus) bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (bus);

  g_autoptr (GSubprocessLauncher) launch = g_subprocess_launcher_new (
    G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
  g_subprocess_launcher_setenv (launch, "HOME", root, TRUE);
  g_subprocess_launcher_setenv (launch, "XDG_DATA_HOME", data, TRUE);
  g_subprocess_launcher_setenv (launch, "XDG_CONFIG_HOME", config, TRUE);
  g_subprocess_launcher_setenv (launch, "XDG_RUNTIME_DIR", runtime, TRUE);
  g_subprocess_launcher_unsetenv (launch, "NUVASHALAUNCHER_TEST_SECRET_STORE");
  g_subprocess_launcher_unsetenv (launch, "NUVASHALAUNCHER_TEST_SECRET_STORE_FILE");
  g_subprocess_launcher_unsetenv (launch, "GNOME_KEYRING_CONTROL");
  g_subprocess_launcher_unsetenv (launch, "DISPLAY");
  g_subprocess_launcher_unsetenv (launch, "WAYLAND_DISPLAY");

  g_autoptr (GSubprocess) start = g_subprocess_launcher_spawn (
    launch, &error, keyring, "--start", "--components=secrets", NULL);
  g_assert_no_error (error);
  g_assert_nonnull (start);
  g_assert_true (g_subprocess_wait_check (start, NULL, &error));
  g_assert_no_error (error);

  g_autofree char *self = g_file_read_link ("/proc/self/exe", &error);
  g_assert_no_error (error);
  g_assert_nonnull (self);
  g_subprocess_launcher_set_flags (launch, G_SUBPROCESS_FLAGS_NONE);
  g_subprocess_launcher_setenv (launch, "NUVASHALAUNCHER_KEYRING_TEST_BUS",
                                g_test_dbus_get_bus_address (bus), TRUE);
  const char *modes[] = { "--write-account", "--read-account" };
  for (guint i = 0; i < G_N_ELEMENTS (modes); i++)
    {
      g_autoptr (GSubprocess) child = g_subprocess_launcher_spawn (launch, &error, self, modes[i], NULL);
      g_assert_no_error (error);
      g_assert_nonnull (child);
      g_assert_true (g_subprocess_wait_check (child, NULL, &error));
      g_assert_no_error (error);
    }

  g_test_dbus_down (bus);
  test_remove_tree (root);
}

int
main (int argc, char **argv)
{
  if (argc == 2 &&
      (g_str_equal (argv[1], "--write-account") || g_str_equal (argv[1], "--read-account")))
    {
      check_account (g_str_equal (argv[1], "--write-account"));
      return 0;
    }

  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/secret-service/account-round-trip", test_secret_service);
  return g_test_run ();
}
