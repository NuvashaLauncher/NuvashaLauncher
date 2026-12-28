/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Tests for the parts of nuvashalauncher-launcher that are only functions: the
 * offline UUID, the substitution of the placeholders a version
 * document writes, the command line a launch builds from a modern and
 * from a legacy document, and the printable form of a command line with
 * the token taken out of it.
 *
 * No JVM, no network and no display are involved: the resolved version
 * the argument builder takes is written here by hand, which is the same
 * shape nuvashalauncher_resolve_version_finish() hands back. */

#include "launcher/launcher-private.h"

#include "minecraft/minecraft-resolve.h"

#include <glib.h>
#include <stdlib.h>

/* ---------------------------------------------------------- *
 * Helpers
 * ---------------------------------------------------------- */

static GPtrArray *
strings (const char *first, ...)
{
  GPtrArray *array = g_ptr_array_new_with_free_func (g_free);
  va_list args;
  const char *one;

  va_start (args, first);

  for (one = first; one != NULL; one = va_arg (args, const char *))
    g_ptr_array_add (array, g_strdup (one));

  va_end (args);

  return array;
}

/* A placeholder table out of name and value pairs, ended by NULL. */
static GHashTable *
table (const char *first, ...)
{
  GHashTable *placeholders = g_hash_table_new_full (g_str_hash, g_str_equal,
                                                    g_free, g_free);
  va_list args;
  const char *name;

  va_start (args, first);

  for (name = first; name != NULL; name = va_arg (args, const char *))
    g_hash_table_insert (placeholders, g_strdup (name),
                         g_strdup (va_arg (args, const char *)));

  va_end (args);

  return placeholders;
}

static char *
at (GPtrArray *argv, guint index)
{
  g_assert_cmpuint (index, <, argv->len);

  return g_ptr_array_index (argv, index);
}

/* A resolved version with everything filled in, the way the resolve
 * module hands it over after substituting what it knows. */
static NuvashaLauncherResolvedVersion *
resolved_new (const char *version_id)
{
  NuvashaLauncherResolvedVersion *resolved = g_new0 (NuvashaLauncherResolvedVersion, 1);

  resolved->version_id = g_strdup (version_id);
  resolved->version_type = g_strdup ("release");
  resolved->client_jar = g_strdup ("/home/u/.local/share/nuvashalauncher/versions/1.20.1/"
                                   "1.20.1.jar");
  resolved->classpath = g_strdup ("/home/u/.local/share/nuvashalauncher/libraries/lwjgl.jar:"
                                  "/home/u/.local/share/nuvashalauncher/versions/1.20.1/"
                                  "1.20.1.jar");
  resolved->natives_directory =
    g_strdup ("/home/u/.local/share/nuvashalauncher/natives");
  resolved->assets_directory = g_strdup ("/home/u/.local/share/nuvashalauncher/assets");
  resolved->assets_index_name = g_strdup ("12");
  resolved->main_class = g_strdup ("net.minecraft.client.main.Main");
  resolved->library_directory =
    g_strdup ("/home/u/.local/share/nuvashalauncher/libraries");
  resolved->java_major_version = 17;

  return resolved;
}

/* ---------------------------------------------------------- *
 * Who a launch runs as
 * ---------------------------------------------------------- */

/* The session of an account is what the game is told: the name and the
 * UUID of the account itself, its token, and the user type that says
 * which kind of account it is. An offline account has no token of its
 * own and is given the one the game cannot authenticate with, which is
 * also what says the session is not a real one. */
static void
test_session_of_an_account (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherAccount) offline = nuvashalauncher_account_new_offline ("TestUser", &error);
  NuvashaLauncherLaunchSession session;

  g_assert_no_error (error);

  session = nuvashalauncher_launch_session_for (offline);
  g_assert_cmpstr (session.name, ==, "TestUser");
  g_assert_cmpstr (session.uuid, ==, "097d3392-865a-3f3c-8b4a-da1c3473466c");
  g_assert_cmpstr (session.access_token, ==, NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN);
  g_assert_cmpstr (session.user_type, ==, NUVASHALAUNCHER_LAUNCH_OFFLINE_USER_TYPE);

  /* A Microsoft account is its own name, its own UUID and its own token,
     and the user type that says it is a real one. */
  {
    g_autoptr (NuvashaLauncherAccount) microsoft = g_new0 (NuvashaLauncherAccount, 1);
    g_autoptr (NuvashaLauncherAccount) without_token = NULL;

    microsoft->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
    microsoft->id = g_strdup ("069a79f444e94726a5befca90e38aaf5");
    microsoft->name = g_strdup ("Notch");
    microsoft->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
    microsoft->access_token = g_strdup ("the-token-of-the-session");

    session = nuvashalauncher_launch_session_for (microsoft);
    g_assert_cmpstr (session.name, ==, "Notch");
    g_assert_cmpstr (session.uuid, ==, "069a79f4-44e9-4726-a5be-fca90e38aaf5");
    g_assert_cmpstr (session.access_token, ==, "the-token-of-the-session");
    g_assert_cmpstr (session.user_type, ==, NUVASHALAUNCHER_LAUNCH_MICROSOFT_USER_TYPE);

    /* An account whose token is gone cannot be given one that is not
       there: the offline token is what the game is told rather than a
       null it would not survive. */
    without_token = nuvashalauncher_account_copy (microsoft);
    g_clear_pointer (&without_token->access_token, g_free);

    session = nuvashalauncher_launch_session_for (without_token);
    g_assert_cmpstr (session.access_token, ==, NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN);
    g_assert_cmpstr (session.user_type, ==, NUVASHALAUNCHER_LAUNCH_MICROSOFT_USER_TYPE);
  }
}

/* The command line of a launch carries the account, token and all: what
   the game is told is what the launcher does not make up. */
static void
test_arguments_carry_the_account (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = g_new0 (NuvashaLauncherAccount, 1);
  NuvashaLauncherLaunchSession session;

  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->id = g_strdup ("069a79f444e94726a5befca90e38aaf5");
  account->name = g_strdup ("Notch");
  account->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
  account->access_token = g_strdup ("the-token-of-the-session");

  session = nuvashalauncher_launch_session_for (account);

  resolved->jvm_arguments = strings (NULL);
  resolved->game_arguments =
    strings ("--username", "${auth_player_name}", "--uuid", "${auth_uuid}",
             "--accessToken", "${auth_access_token}", "--userType",
             "${user_type}", NULL);
  resolved->logging_argument = NULL;

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", NULL, 0, &error);

  g_assert_no_error (error);
  g_assert_nonnull (argv);

  /* This document says nothing about the natives or the classpath, so
     Nuvasha Launcher adds both before the main class: java, the library path, "-cp",
     the classpath, the main class and then the six words of the game
     arguments. */
  g_assert_cmpstr (at (argv, 5), ==, "net.minecraft.client.main.Main");
  g_assert_cmpstr (at (argv, 6), ==, "--username");
  g_assert_cmpstr (at (argv, 7), ==, "Notch");
  g_assert_cmpstr (at (argv, 8), ==, "--uuid");
  g_assert_cmpstr (at (argv, 9), ==, "069a79f444e94726a5befca90e38aaf5");
  g_assert_cmpstr (at (argv, 10), ==, "--accessToken");
  g_assert_cmpstr (at (argv, 11), ==, "the-token-of-the-session");
  g_assert_cmpstr (at (argv, 12), ==, "--userType");
  g_assert_cmpstr (at (argv, 13), ==, "msa");

  /* The token is in the command line and never in what is shown of it: the
     only form of a command line Nuvasha Launcher prints is the redacted one. */
  {
    g_autofree char *shown = nuvashalauncher_launch_redact (argv);

    g_assert_null (strstr (shown, "the-token-of-the-session"));
    g_assert_nonnull (strstr (shown, "--accessToken '***'"));
  }
}

/* ---------------------------------------------------------- *
 * Placeholders
 * ---------------------------------------------------------- */

static void
test_substitute_known_and_unknown (void)
{
  g_autoptr (GHashTable) placeholders =
    table ("auth_player_name", "Player", "game_directory", "/games/x", NULL);
  g_autofree char *whole = nuvashalauncher_launch_substitute (
    "--username ${auth_player_name} --gameDir ${game_directory}",
    placeholders);
  g_autofree char *partial =
    nuvashalauncher_launch_substitute ("-Dx=${auth_player_name}/extra", placeholders);
  g_autofree char *unknown =
    nuvashalauncher_launch_substitute ("--x ${not_a_placeholder} y", placeholders);
  g_autofree char *empty = nuvashalauncher_launch_substitute ("nothing here",
                                                  placeholders);
  g_autofree char *unclosed = nuvashalauncher_launch_substitute ("${unclosed",
                                                      placeholders);

  g_assert_cmpstr (whole, ==,
                   "--username Player --gameDir /games/x");
  g_assert_cmpstr (partial, ==, "-Dx=Player/extra");

  /* A name the table does not hold stays as the document wrote it: a
     launcher that does not know a placeholder must not drop it. */
  g_assert_cmpstr (unknown, ==, "--x ${not_a_placeholder} y");
  g_assert_cmpstr (empty, ==, "nothing here");
  g_assert_cmpstr (unclosed, ==, "${unclosed");
  g_assert_null (nuvashalauncher_launch_substitute (NULL, placeholders));
}

/* ---------------------------------------------------------- *
 * A modern document
 * ---------------------------------------------------------- */

static void
set_modern_arguments (NuvashaLauncherResolvedVersion *resolved)
{
  resolved->jvm_arguments =
    strings ("-Djava.library.path=${natives_directory}", "-cp",
             "${classpath}", NULL);
  resolved->game_arguments =
    strings ("--username", "${auth_player_name}", "--version",
             "${version_name}", "--gameDir", "${game_directory}",
             "--assetsDir", "${assets_root}", "--assetIndex",
             "${assets_index_name}", "--uuid", "${auth_uuid}", "--userType",
             "${user_type}", "--versionType", "${version_type}", NULL);
  resolved->logging_argument =
    g_strdup ("-Dlog4j.configurationFile=/home/u/.local/share/nuvashalauncher/logging/"
              "client-1.20.1.xml");
}

static void
test_build_arguments_modern (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_account_new_offline ("TestUser", NULL);
  NuvashaLauncherLaunchSession session;
  guint classpaths = 0;
  guint library_paths = 0;

  /* What a 1.20.1 document carries: the library path and the classpath
     already, and the game arguments with their placeholders. */
  set_modern_arguments (resolved);

  session = nuvashalauncher_launch_session_for (account);

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", "-Xmx2G -Xss1M",
                                     0, &error);

  g_assert_no_error (error);
  g_assert_nonnull (argv);

  g_assert_cmpstr (at (argv, 0), ==, "/usr/bin/java");

  /* The document first, in the order it wrote them. */
  g_assert_cmpstr (at (argv, 1), ==,
                   "-Djava.library.path=/home/u/.local/share/nuvashalauncher/natives");
  g_assert_cmpstr (at (argv, 2), ==, "-cp");
  g_assert_cmpstr (at (argv, 3), ==, resolved->classpath);

  /* Then the instance, split like a shell line. */
  g_assert_cmpstr (at (argv, 4), ==, "-Xmx2G");
  g_assert_cmpstr (at (argv, 5), ==, "-Xss1M");

  /* A document that already carries the library path and the classpath
     does not get a second copy of either. */
  classpaths = 0;
  library_paths = 0;

  for (guint i = 0; i < argv->len; i++)
    {
      if (g_strcmp0 (at (argv, i), "-cp") == 0)
        classpaths++;

      if (g_str_has_prefix (at (argv, i), "-Djava.library.path="))
        library_paths++;
    }

  g_assert_cmpuint (classpaths, ==, 1);
  g_assert_cmpuint (library_paths, ==, 1);

  /* The command line is java, the three document arguments, the two
     instance arguments, the logging argument, the main class and the
     sixteen words of the document. */
  g_assert_cmpuint (argv->len, ==, 9 + 16);

  /* The Log4Shell flag, logging argument, the main class and then the game arguments. */
  g_assert_cmpstr (at (argv, 6), ==, "-Dlog4j2.formatMsgNoLookups=true");
  g_assert_cmpstr (at (argv, 7), ==, resolved->logging_argument);
  g_assert_cmpstr (at (argv, 8), ==, "net.minecraft.client.main.Main");
  g_assert_cmpstr (at (argv, 9), ==, "--username");
  g_assert_cmpstr (at (argv, 10), ==, "TestUser");
  g_assert_cmpstr (at (argv, 12), ==, "1.20.1");
  g_assert_cmpstr (at (argv, 14), ==, "/home/u/games/one");
  g_assert_cmpstr (at (argv, 16), ==, "/home/u/.local/share/nuvashalauncher/assets");
  g_assert_cmpstr (at (argv, 18), ==, "12");
  g_assert_cmpstr (at (argv, 20), ==, "097d3392865a3f3c8b4ada1c3473466c");
  g_assert_cmpstr (at (argv, 22), ==, NUVASHALAUNCHER_LAUNCH_OFFLINE_USER_TYPE);
  g_assert_cmpstr (at (argv, 24), ==, "release");
}

/* ---------------------------------------------------------- *
 * A document and no instance arguments
 * ---------------------------------------------------------- */

/* An instance nobody wrote arguments for stores an empty string, which
 * is the default of a new instance. Nothing of it reaches the command
 * line: the line a modern document builds is the same one it builds with
 * no instance arguments at all. */
static void
test_build_arguments_without_jvm_args (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) with_empty = NULL;
  g_autoptr (GPtrArray) with_none = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_account_new_offline ("TestUser", NULL);
  NuvashaLauncherLaunchSession session;

  set_modern_arguments (resolved);

  session = nuvashalauncher_launch_session_for (account);

  with_empty = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                           "/home/u/games/one", "", 0, &error);
  g_assert_no_error (error);
  g_assert_nonnull (with_empty);

  /* A missing value must behave the same, in case an instance written by
     hand left the field out entirely. */
  with_none = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                         "/home/u/games/one", NULL, 0, &error);
  g_assert_no_error (error);
  g_assert_nonnull (with_none);

  g_assert_cmpuint (with_empty->len, ==, with_none->len);
  g_assert_cmpuint (with_empty->len, ==, 7 + 16);

  for (guint i = 0; i < with_empty->len; i++)
    g_assert_cmpstr (at (with_empty, i), ==, at (with_none, i));

  for (guint i = 0; i < with_empty->len; i++)
    g_assert_null (strstr (at (with_empty, i), "-Xmx"));
}

static void
test_version_type_fallback (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_account_new_offline ("TestUser", NULL);
  NuvashaLauncherLaunchSession session = nuvashalauncher_launch_session_for (account);

  g_clear_pointer (&resolved->version_type, g_free);
  resolved->jvm_arguments = strings (NULL);
  resolved->game_arguments = strings ("${version_type}", NULL);

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", NULL, 0, &error);

  g_assert_no_error (error);
  g_assert_nonnull (argv);
  g_assert_cmpstr (at (argv, argv->len - 1), ==, "1.20.1");
}

/* ---------------------------------------------------------- *
 * A legacy document
 * ---------------------------------------------------------- */

static void
test_build_arguments_legacy (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.8.9");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_account_new_offline ("TestUser", NULL);
  NuvashaLauncherLaunchSession session;
  guint classpath = 0;
  guint main_class = 0;

  session = nuvashalauncher_launch_session_for (account);

  /* What a 1.8.9 document carries: no "arguments" object at all, only
     the one line of game arguments, and nothing for the JVM. */
  resolved->jvm_arguments = strings (NULL);
  resolved->game_arguments =
    strings ("--username", "${auth_player_name}", "--version",
             "${version_name}", "--gameDir", "${game_directory}", "--assetsDir",
             "${assets_root}", "--assetIndex", "${assets_index_name}",
             "--uuid", "${auth_uuid}", "--userType", "${user_type}",
             "--versionType", "${version_type}", NULL);
  resolved->logging_argument = NULL;

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", NULL, 0, &error);

  g_assert_no_error (error);
  g_assert_nonnull (argv);

  /* An old document says nothing about where the natives are and which
     jars are on the classpath, so Nuvasha Launcher adds both. */
  g_assert_cmpstr (at (argv, 0), ==, "/usr/bin/java");
  g_assert_cmpstr (at (argv, 1), ==,
                   "-Djava.library.path=/home/u/.local/share/nuvashalauncher/natives");
  g_assert_cmpstr (at (argv, 2), ==, "-cp");
  g_assert_cmpstr (at (argv, 3), ==, resolved->classpath);

  /* The main class comes after the JVM, with the game arguments behind
     it. */
  g_assert_cmpstr (at (argv, 4), ==, "-Dlog4j2.formatMsgNoLookups=true");
  g_assert_cmpstr (at (argv, 5), ==, "net.minecraft.client.main.Main");

  for (guint i = 0; i < argv->len; i++)
    {
      if (g_strcmp0 (at (argv, i), "-cp") == 0)
        classpath = i;

      if (g_strcmp0 (at (argv, i), "net.minecraft.client.main.Main") == 0)
        main_class = i;
    }

  g_assert_cmpuint (main_class, >, classpath);
  g_assert_cmpstr (at (argv, main_class + 1), ==, "--username");
  g_assert_cmpstr (at (argv, main_class + 2), ==, "TestUser");
  g_assert_cmpstr (at (argv, main_class + 4), ==, "1.8.9");
  g_assert_cmpstr (at (argv, main_class + 6), ==, "/home/u/games/one");
  g_assert_cmpstr (at (argv, main_class + 14), ==, "legacy");
}

static void
test_build_arguments_legacy_session (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.6.4");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = g_new0 (NuvashaLauncherAccount, 1);
  NuvashaLauncherLaunchSession session;
  guint main_class = 0;

  account->type = NUVASHALAUNCHER_ACCOUNT_MICROSOFT;
  account->name = g_strdup ("Notch");
  account->uuid = g_strdup ("069a79f4-44e9-4726-a5be-fca90e38aaf5");
  account->access_token = g_strdup ("the-access-token");
  session = nuvashalauncher_launch_session_for (account);

  resolved->jvm_arguments = strings (NULL);
  resolved->game_arguments = strings ("--username", "${auth_player_name}",
                                      "--session", "${auth_session}", NULL);

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", NULL, 0, &error);

  g_assert_no_error (error);
  g_assert_nonnull (argv);

  for (guint i = 0; i < argv->len; i++)
    if (g_strcmp0 (at (argv, i), "net.minecraft.client.main.Main") == 0)
      main_class = i;

  g_assert_cmpstr (at (argv, main_class + 4), ==,
                   "token:the-access-token:069a79f444e94726a5befca90e38aaf5");

  {
    g_autofree char *shown = nuvashalauncher_launch_redact (argv);
    g_assert_null (strstr (shown, "the-access-token"));
    g_assert_nonnull (strstr (shown, "--session '***'"));
  }
}

static void
test_build_arguments_failures (void)
{
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (NuvashaLauncherAccount) account = nuvashalauncher_account_new_offline ("TestUser", NULL);
  NuvashaLauncherLaunchSession session;

  session = nuvashalauncher_launch_session_for (account);
  resolved->jvm_arguments = strings (NULL);
  resolved->game_arguments = strings ("--demo", NULL);
  g_clear_pointer (&resolved->main_class, g_free);

  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", NULL, 0, &error);

  g_assert_null (argv);
  g_assert_error (error, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_NO_MAIN_CLASS);
  g_assert_nonnull (strstr (error->message, "1.20.1"));
  g_clear_error (&error);

  /* JVM arguments that are not a command line fail the launch instead of
     being split by guesswork. */
  resolved->main_class = g_strdup ("net.minecraft.client.main.Main");
  argv = nuvashalauncher_launch_build_arguments_with_memory (resolved, &session, "/usr/bin/java",
                                     "/home/u/games/one", "-Xmx2G \"unclosed",
                                     0, &error);

  g_assert_null (argv);
  g_assert_error (error, NUVASHALAUNCHER_LAUNCH_ERROR, NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS);
}

static gboolean
argv_contains (GPtrArray *argv, const char *needle)
{
  for (guint i = 0; i < argv->len; i++)
    if (g_strcmp0 (at (argv, i), needle) == 0)
      return TRUE;
  return FALSE;
}

static void
test_memory_override (void)
{
  g_autoptr (NuvashaLauncherAccount) account =
    nuvashalauncher_account_new_offline ("TestUser", NULL);
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.20.1");
  g_autoptr (GPtrArray) with_ram = NULL;
  g_autoptr (GPtrArray) with_xmx = NULL;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherLaunchSession session;

  g_assert_nonnull (account);
  session = nuvashalauncher_launch_session_for (account);
  resolved->jvm_arguments = strings ("-Djava.library.path=${natives_directory}",
                                     "-cp", "${classpath}", NULL);
  resolved->game_arguments = strings ("--demo", NULL);

  /* Memory setting adds -Xmx<MiB>M when user JVM args have no -Xmx. */
  with_ram = nuvashalauncher_launch_build_arguments_with_memory (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    "-XX:+UseG1GC", 2048, &error);
  g_assert_no_error (error);
  g_assert_nonnull (with_ram);
  g_assert_true (argv_contains (with_ram, "-Xmx2048M"));
  g_assert_true (argv_contains (with_ram, "-XX:+UseG1GC"));

  /* Explicit -Xmx in JVM args takes precedence over the RAM setting. */
  with_xmx = nuvashalauncher_launch_build_arguments_with_memory (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    "-Xmx5G -XX:+UseG1GC", 2048, &error);
  g_assert_no_error (error);
  g_assert_nonnull (with_xmx);
  g_assert_true (argv_contains (with_xmx, "-Xmx5G"));
  g_assert_false (argv_contains (with_xmx, "-Xmx2048M"));
}

static void
test_memory_opts_min_and_permgen (void)
{
  g_autoptr (NuvashaLauncherAccount) account =
    nuvashalauncher_account_new_offline ("TestUser", NULL);
  g_autoptr (NuvashaLauncherResolvedVersion) resolved = resolved_new ("1.7.10");
  g_autoptr (GError) error = NULL;
  NuvashaLauncherLaunchSession session = nuvashalauncher_launch_session_for (account);

  resolved->jvm_arguments = strings ("-Djava.library.path=${natives_directory}",
                                     "-cp", "${classpath}", NULL);
  resolved->game_arguments = strings ("--demo", NULL);

  /* Java 7: emits -Xms, -Xmx, and -XX:MaxPermSize. */
  g_autoptr (GPtrArray) java7 = nuvashalauncher_launch_build_arguments_internal (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    NULL, 2048, 512, 256, 7, TRUE, FALSE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (argv_contains (java7, "-Xms512M"));
  g_assert_true (argv_contains (java7, "-Xmx2048M"));
  g_assert_true (argv_contains (java7, "-XX:MaxPermSize=256m"));

  g_autoptr (GPtrArray) custom_min = nuvashalauncher_launch_build_arguments_internal (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    "-Xms128M", 2048, 512, 0, 17, TRUE, FALSE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (argv_contains (custom_min, "-Xms128M"));
  g_assert_true (argv_contains (custom_min, "-Xmx2048M"));
  g_assert_false (argv_contains (custom_min, "-Xms512M"));

  /* Min RAM > Max RAM is clamped to Max RAM. */
  g_autoptr (GPtrArray) clamped = nuvashalauncher_launch_build_arguments_internal (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    NULL, 1024, 4096, 0, 17, TRUE, FALSE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (argv_contains (clamped, "-Xms1024M"));
  g_assert_true (argv_contains (clamped, "-Xmx1024M"));

  /* Java 8, Java 17, and unknown (0): never emit -XX:MaxPermSize. */
  int modern_javas[] = { 0, 8, 17, 21 };
  for (guint i = 0; i < G_N_ELEMENTS (modern_javas); i++)
    {
      g_autoptr (GPtrArray) args = nuvashalauncher_launch_build_arguments_internal (
        resolved, &session, "/usr/bin/java", "/home/u/games/one",
        NULL, 2048, 512, 256, modern_javas[i], TRUE, FALSE, NULL, &error);
      g_assert_no_error (error);
      g_assert_false (argv_contains (args, "-XX:MaxPermSize=256m"));
    }

  /* User JVM args containing -Xms, -Xmx, or -XX:MaxPermSize= suppress automatic flags. */
  g_autoptr (GPtrArray) overridden = nuvashalauncher_launch_build_arguments_internal (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    "-Xms256M -Xmx4G -XX:MaxPermSize=128M", 2048, 512, 256, 7, TRUE, FALSE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (argv_contains (overridden, "-Xms256M"));
  g_assert_true (argv_contains (overridden, "-Xmx4G"));
  g_assert_true (argv_contains (overridden, "-XX:MaxPermSize=128M"));
  g_assert_false (argv_contains (overridden, "-Xms512M"));
  g_assert_false (argv_contains (overridden, "-Xmx2048M"));
  g_assert_false (argv_contains (overridden, "-XX:MaxPermSize=256m"));

  /* When user passes -Xmx without -Xms, auto -Xms is also skipped to avoid -Xms > user -Xmx. */
  g_autoptr (GPtrArray) user_xmx_only = nuvashalauncher_launch_build_arguments_internal (
    resolved, &session, "/usr/bin/java", "/home/u/games/one",
    "-Xmx512M", 4096, 1024, 0, 17, TRUE, FALSE, NULL, &error);
  g_assert_no_error (error);
  g_assert_true (argv_contains (user_xmx_only, "-Xmx512M"));
  g_assert_false (argv_contains (user_xmx_only, "-Xms1024M"));
}

/* ---------------------------------------------------------- *
 * Redaction
 * ---------------------------------------------------------- */

static void
test_redact (void)
{
  g_autoptr (GPtrArray) argv = strings (
    "/usr/bin/java", "-Xmx2G", "--accessToken", "s3cr3t-token", "--username",
    "Player", "--password=hunter2", "--session=legacy-secret",
    "--token", "token-secret", "--uuid=uuid-secret", "--xuid", "xuid-secret",
    "--tokenizer=visible", NULL);
  g_autofree char *shown = nuvashalauncher_launch_redact (argv);
  g_autoptr (GPtrArray) plain = strings ("/usr/bin/java", "-cp",
                                         "/games/one", "--demo", NULL);
  g_autoptr (GPtrArray) nothing = strings (NULL);
  g_autoptr (GPtrArray) blank = strings ("java", "--clientId", "", NULL);
  g_autofree char *shown_plain = nuvashalauncher_launch_redact (plain);
  g_autofree char *empty = nuvashalauncher_launch_redact (nothing);
  g_autofree char *shown_blank = nuvashalauncher_launch_redact (blank);

  /* The token is gone, both as the value of the flag and as one
     argument. The stars are quoted, because a shell would read them as
     a glob. */
  g_assert_null (strstr (shown, "uuid-secret"));
  g_assert_null (strstr (shown, "xuid-secret"));
  g_assert_nonnull (strstr (shown, "--tokenizer=visible"));
  g_assert_null (strstr (shown, "s3cr3t-token"));
  g_assert_null (strstr (shown, "Player"));
  g_assert_null (strstr (shown, "hunter2"));
  g_assert_null (strstr (shown, "legacy-secret"));
  g_assert_null (strstr (shown, "token-secret"));
  g_assert_nonnull (strstr (shown, "--accessToken '***'"));
  g_assert_nonnull (strstr (shown, "--password='***'"));
  g_assert_nonnull (strstr (shown, "--session='***'"));
  g_assert_nonnull (strstr (shown, "--token '***'"));

  /* Nothing else is touched, so the log still says what ran, and an
     argument with a space in it is quoted the way a shell needs. */
  g_assert_cmpstr (shown_plain, ==, "/usr/bin/java -cp /games/one --demo");
  g_assert_cmpstr (empty, ==, "");

  /* An empty argument is quoted rather than dropped: a command line
     without it would name a different command. */
  g_assert_cmpstr (shown_blank, ==, "java --clientId ''");
}

int
main (void)
{
  g_print ("# Launch argument tests\n");

  test_session_of_an_account ();
  g_print ("ok - a launch runs as the account it is given\n");

  test_substitute_known_and_unknown ();
  g_print ("ok - known placeholders are replaced, unknown ones are kept\n");

  test_build_arguments_modern ();
  g_print ("ok - a modern document builds the command line it documents\n");

  test_build_arguments_without_jvm_args ();
  g_print ("ok - no jvm arguments adds nothing to the command line\n");

  test_version_type_fallback ();
  g_print ("ok - a missing version type falls back to the version id\n");

  test_build_arguments_legacy ();
  g_print ("ok - a legacy document gets the library path and classpath\n");

  test_build_arguments_legacy_session ();
  g_print ("ok - legacy sessions carry the token and stay redacted\n");

  test_build_arguments_failures ();
  g_print ("ok - a document without a main class or bad jvm args fails\n");

  test_arguments_carry_the_account ();
  g_print ("ok - the command line carries the account and no token in print\n");

  test_redact ();
  g_print ("ok - the token is redacted everywhere the command line shows\n");

  test_memory_override ();
  g_print ("ok - memory setting adds -Xmx unless overridden in jvm args\n");

  test_memory_opts_min_and_permgen ();
  g_print ("ok - min memory and java < 8 permgen options behave safely\n");

  return EXIT_SUCCESS;
}
