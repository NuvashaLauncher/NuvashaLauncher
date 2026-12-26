/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* nuvashalauncher: putting one instance on the air and following it.
 *
 * Three parts that can be looked at one by one:
 *
 *  - the pure ones, which are functions over data that is already in
 *    memory: the placeholder substitution of a version document, the
 *    offline UUID, the whole command line of a launch and the printable
 *    form of that command line with the token taken out of it. The
 *    tests use them without a JVM and without a network.
 *
 *  - the pipeline, which is asynchronous from end to end: the version
 *    manifest, the resolve module putting every jar, asset and native on
 *    disk, the Java detection and finally GSubprocess. Nothing here
 *    waits for a socket, a disk or a process in the GTK main loop.
 *
 *  - the object, which owns the subprocess and its state. Process output is
 *    read by the small line-reader helper and handed back here for logging.
 *    The state only changes on something that really happened: progress
 *    from the resolve, a process that spawned, or a process that exited.
 *
 * The object belongs to the instance it was made for and refuses a
 * second launch while one is in flight, so the same game never runs
 * twice.
 *
 * A launch runs as the active account of nuvashalauncher-accounts.h: its name, its
 * UUID, its access token and the user type that goes with the kind of
 * account it is. An account whose token has run out is refreshed before
 * the launch starts, and one that cannot be refreshed leaves the launch
 * in the Needs sign-in state, which is a state a user can act on rather
 * than a game that will not start. */

#ifndef NUVASHALAUNCHER_LAUNCHER_H
#define NUVASHALAUNCHER_LAUNCHER_H

#include <gio/gio.h>

#include "accounts/accounts.h"
#include "instance/instance.h"
#include "minecraft/minecraft-resolve.h"
#include "util/settings.h"

G_BEGIN_DECLS

/* The name the game is told about through ${launcher_name}. */
#define NUVASHALAUNCHER_LAUNCHER_NAME "nuvashalauncher"

/* ${launcher_version}. Keep the value aligned with the application release. */
#define NUVASHALAUNCHER_LAUNCHER_VERSION NUVASHALAUNCHER_VERSION

/* Values passed to the game for offline and Microsoft sessions. */
#define NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN "0"
#define NUVASHALAUNCHER_LAUNCH_OFFLINE_USER_TYPE "legacy"
#define NUVASHALAUNCHER_LAUNCH_MICROSOFT_USER_TYPE "msa"

/* Default name used for offline sessions and UUID generation. */
#define NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME "Player"

/* Default values for ${resolution_width} and ${resolution_height}. */
#define NUVASHALAUNCHER_LAUNCH_WIDTH 854
#define NUVASHALAUNCHER_LAUNCH_HEIGHT 480

/* Seconds a game gets to end by itself after a SIGTERM before it is
 * stopped for good. */
#define NUVASHALAUNCHER_LAUNCH_STOP_TIMEOUT 5

#define NUVASHALAUNCHER_LAUNCH_ERROR (nuvashalauncher_launch_error_quark ())

typedef enum {
  NUVASHALAUNCHER_LAUNCH_ERROR_NO_JAVA,       /* nothing usable for this version */
  NUVASHALAUNCHER_LAUNCH_ERROR_NO_MAIN_CLASS, /* the document says no main class */
  NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS,     /* the command line cannot be built */
  NUVASHALAUNCHER_LAUNCH_ERROR_ALREADY_RUNNING /* the game is already up */
} NuvashaLauncherLaunchError;

GQuark nuvashalauncher_launch_error_quark (void);

/* Current or final state of a launch. */
typedef enum {
  NUVASHALAUNCHER_LAUNCH_PREPARING,        /* the manifest, the resolve and the Java */
  NUVASHALAUNCHER_LAUNCH_DOWNLOADING,      /* the resolve is fetching files */
  NUVASHALAUNCHER_LAUNCH_LAUNCHING,        /* the command line is being built and run */
  NUVASHALAUNCHER_LAUNCH_RUNNING,          /* the game is up */
  NUVASHALAUNCHER_LAUNCH_STOPPING,         /* a stop was asked for and not finished */
  NUVASHALAUNCHER_LAUNCH_STOPPED,          /* the game ended by itself, or was stopped */
  NUVASHALAUNCHER_LAUNCH_CRASHED,          /* it ended with a failure */
  NUVASHALAUNCHER_LAUNCH_FAILED,            /* launch preparation failed */
  NUVASHALAUNCHER_LAUNCH_NEEDS_SIGN_IN     /* the account has to sign in again */
} NuvashaLauncherLaunchState;

/* The type of the state, which the "state" signal carries. */
#define NUVASHALAUNCHER_TYPE_LAUNCH_STATE (nuvashalauncher_launch_state_get_type ())
GType nuvashalauncher_launch_state_get_type (void);

/* Returns the stable display name of @state. */
const char *nuvashalauncher_launch_state_to_string (NuvashaLauncherLaunchState state);

/* TRUE for the states a launch passes through and lives in: everything
 * from Preparing to Stopping. A game in any of them is a game that must
 * not be started a second time. A launch that needs a sign-in is not
 * busy: nothing is running and the user can start it again. */
gboolean nuvashalauncher_launch_state_is_busy (NuvashaLauncherLaunchState state);

/* Account values passed to the game. */
typedef struct {
  const char *name;
  const char *uuid;         /* dashed, as the account carries it */
  const char *access_token; /* an offline session gets the token it
                             * cannot use, so the argument is never
                             * missing */
  const char *user_type;    /* "msa" or "legacy" */
} NuvashaLauncherLaunchSession;

/* The session of an account: its own name and UUID, its token, and the
 * user type that says which kind of account it is. Every member points
 * into @account, which the caller keeps. */
NuvashaLauncherLaunchSession nuvashalauncher_launch_session_for (const NuvashaLauncherAccount *account);

/* Replace each ${name} placeholder in @value with its corresponding value.
 * A name the table does not hold is left exactly as the
 * document wrote it, because a launcher that does not know a
 * unknown placeholders are preserved. (transfer full) */
char *nuvashalauncher_launch_substitute (const char  *value,
                             GHashTable  *placeholders);

/* The whole command line of one launch, as an argv array java takes:
 *
 *   <java_executable>
 *   the jvm arguments of the version document
 *   the jvm arguments of the instance, split like a shell line
 *   -Djava.library.path=<natives>
 *   -cp <classpath>
 *   the logging argument, when the document has one
 *   <main class>
 *   the game arguments of the document
 *
 * The placeholders the document wrote are replaced by the values of this
 * machine: the paths the resolve module handed over, the instance
  * directory, and @session, which contains the player name, UUID, and token.
  * Both the modern
 * "arguments" object and the legacy "minecraftArguments" line arrive in
 * @resolved, so both end up the same way here.
 *
  * @resolved is returned by nuvashalauncher_resolve_version_finish() and is not
  * modified, @session is returned by nuvashalauncher_launch_session_for(), @java_executable
 * the java this launch runs with, @game_directory the directory the game
 * runs in, which is also the ${game_directory} of the arguments, and
 * @jvm_args the line the instance stores.
 *
 * Fails with NUVASHALAUNCHER_LAUNCH_ERROR_NO_MAIN_CLASS when the document names no
 * main class and with NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS when the JVM arguments
 * of the instance do not parse as a command line. (transfer full) */
GPtrArray *nuvashalauncher_launch_build_arguments (const NuvashaLauncherResolvedVersion *resolved,
                                      const NuvashaLauncherLaunchSession   *session,
                                      const char             *java_executable,
                                      const char             *game_directory,
                                      const char             *jvm_args,
                                      GError                **error);

GPtrArray *nuvashalauncher_launch_build_arguments_with_memory (
                                      const NuvashaLauncherResolvedVersion *resolved,
                                      const NuvashaLauncherLaunchSession   *session,
                                      const char             *java_executable,
                                      const char             *game_directory,
                                      const char             *jvm_args,
                                      guint                   memory_mib,
                                      GError                **error);

GPtrArray *nuvashalauncher_launch_build_arguments_with_memory_opts (
                                      const NuvashaLauncherResolvedVersion *resolved,
                                      const NuvashaLauncherLaunchSession   *session,
                                      const char             *java_executable,
                                      const char             *game_directory,
                                      const char             *jvm_args,
                                      guint                   memory_mib,
                                      guint                   min_memory_mib,
                                      guint                   permgen_mib,
                                      int                     java_major_version,
                                      GError                **error);

/* Shell-quoted arguments with credentials and player identifiers masked.
 * The returned display string is owned by the caller. */
char *nuvashalauncher_launch_redact (GPtrArray *argv);

/* ---------------------------------------------------------- *
 * The launch itself
 * ---------------------------------------------------------- */

#define NUVASHALAUNCHER_TYPE_LAUNCHER (nuvashalauncher_launcher_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncher, nuvashalauncher_launcher, NUVASHALAUNCHER, LAUNCHER, GObject)

/* "state" carries the new state and the detail that goes with it, which
 * is what a view shows next to it: "assets 12/340" while downloading,
 * the reason a launch failed, and NULL when there is nothing to add.
 *
 * "line" is one line of the log as it is shown, already timestamped and
 * tagged. @tag is "stdout", "stderr" or "state": the first two come
 * from the game, the last one from nuvashalauncher itself. */
enum {
  NUVASHALAUNCHER_LAUNCHER_SIGNAL_STATE,
  NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT,
  NUVASHALAUNCHER_LAUNCHER_SIGNAL_OUTPUT_BATCH,
  NUVASHALAUNCHER_LAUNCHER_N_SIGNALS
};

/* An instance to launch, the settings that decide how much of its log is
 * kept and whether a crash opens the log folder, and the accounts a
 * launch runs as. @settings may be NULL in a test that does not care
 * about them, and so may @accounts, in which case there is no account to
 * play as and a launch says so. */
NuvashaLauncher *nuvashalauncher_launcher_new (NuvashaLauncherInstance  *instance,
                               NuvashaLauncherSettings  *settings,
                               NuvashaLauncherAccounts  *accounts);

/* The accounts a launch runs as, or NULL when the launcher was made
 * without any. Borrowed. */
NuvashaLauncherAccounts *nuvashalauncher_launcher_get_accounts (NuvashaLauncher *self);

/* Select an account only for this launch; does not change the saved active
 * account.  @account_id may be an account id, UUID, or name. */
gboolean nuvashalauncher_launcher_set_account (NuvashaLauncher *self,
                                       const char *account_id,
                                       GError **error);

/* A one-shot name may contain 1 to 16 ASCII letters, digits or underscores.
 * Callers trim surrounding whitespace before validation. */
void nuvashalauncher_launcher_disable_min_heap (NuvashaLauncher *self);

gboolean nuvashalauncher_offline_username_is_valid (const char *name);

/* Launch the next run in offline mode with a custom one-shot username. */
void nuvashalauncher_launcher_set_offline_username (NuvashaLauncher *self,
                                                    const char *username);

/* The instance this launcher belongs to. Borrowed. */
NuvashaLauncherInstance *nuvashalauncher_launcher_get_instance (NuvashaLauncher *self);

NuvashaLauncherLaunchState nuvashalauncher_launcher_get_state (NuvashaLauncher *self);

/* Optional state detail: progress while downloading or a failure reason.
 * Borrowed. */
const char *nuvashalauncher_launcher_get_state_detail (NuvashaLauncher *self);

/* Borrowed stage name and fraction, or -1 when progress is unknown. */
double nuvashalauncher_launcher_get_download_progress (NuvashaLauncher *self, const char **stage);

/* Structured error from the most recent failed launch, if any. Borrowed. */
const GError *nuvashalauncher_launcher_get_error (NuvashaLauncher *self);

/* The directory the game runs in and writes its own files to. Borrowed
 * from the instance. */
const char *nuvashalauncher_launcher_get_game_directory (NuvashaLauncher *self);

/* Return the game's log and crash-report directories. (transfer full) */
char *nuvashalauncher_launcher_get_log_directory (NuvashaLauncher *self);
char *nuvashalauncher_launcher_get_crash_report_directory (NuvashaLauncher *self);

/* Starts a launch: the manifest, the resolve, the Java and the process.
 *
 * Does nothing but a line in the log when the instance is already busy,
 * which is what keeps a second launch of the same instance from ever
 * happening. A launch that cannot finish ends in the Failed state with
 * the reason in the log, never with an error, so a caller has nothing
 * to do but watch the state. */
void nuvashalauncher_launcher_start (NuvashaLauncher *self);

/* Sets a one-shot QuickPlay target (world folder name or server address)
 * for the next launch of @self. */
void nuvashalauncher_launcher_set_quick_play (NuvashaLauncher *self,
                                              const char *world,
                                              const char *server);
const char *nuvashalauncher_launcher_get_quick_play_world (NuvashaLauncher *self);
const char *nuvashalauncher_launcher_get_quick_play_server (NuvashaLauncher *self);

/* Asks a running game to end: SIGTERM first, and when it is still up
 * after NUVASHALAUNCHER_LAUNCH_STOP_TIMEOUT seconds it is stopped for good. A
 * launch that did not reach the process yet is cancelled where it is.
 * A launcher that is not busy does nothing. */
void nuvashalauncher_launcher_stop (NuvashaLauncher *self);

/* The last step of a launch: runs @argv, java included as its first
 * element, with the instance directory as the working directory and
 * without a GDK_BACKEND selection from nuvashalauncher.
 *
 * This is public because it is the one step a headless test can drive on
 * its own with a fake java: the state machine, the two output readers
 * and the stop are then exactly the ones a real launch goes through.
 * Fails with NUVASHALAUNCHER_LAUNCH_ERROR_ALREADY_RUNNING while a process of this
 * instance is up, and ends in the Failed state with the reason in the
 * log when the process cannot be started at all. */
gboolean nuvashalauncher_launcher_spawn (NuvashaLauncher *self,
                             GPtrArray    *argv,
                             GError      **error);

/* Maximum number of retained log lines. */
guint nuvashalauncher_launcher_get_line_limit (NuvashaLauncher *self);

/* The number of lines the log holds right now. */
guint nuvashalauncher_launcher_get_line_count (NuvashaLauncher *self);

typedef enum {
  NUVASHA_LOG_PLAIN,
  NUVASHA_LOG_LAUNCHER,
  NUVASHA_LOG_TRACE,
  NUVASHA_LOG_DEBUG,
  NUVASHA_LOG_INFO,
  NUVASHA_LOG_MESSAGE,
  NUVASHA_LOG_WARNING,
  NUVASHA_LOG_ERROR,
  NUVASHA_LOG_FATAL,
  NUVASHA_LOG_LEVEL_COUNT
} NuvashaLauncherLogLevel;

char *nuvashalauncher_launcher_format_log_entry (const char *line,
                                                 NuvashaLauncherLogLevel *level);

/* Format a raw launcher log line for display (CLI or UI), stripping internal
 * stream tags and single-line or multiline Log4j XML wrappers. Returns NULL
 * for pure wrapper lines that should be hidden. */
char *nuvashalauncher_launcher_format_log_line (const char *line,
                                                gboolean   *out_is_error);

/* Last sanitized log line, borrowed until the log changes. */
const char *nuvashalauncher_launcher_get_last_log_line (NuvashaLauncher *self);
char *nuvashalauncher_launcher_get_log_text (NuvashaLauncher *self);

void nuvashalauncher_launcher_foreach_log_line (NuvashaLauncher *self,
                                                GFunc            func,
                                                gpointer         user_data);

/* Drops every line logged so far. */
void nuvashalauncher_launcher_clear_log (NuvashaLauncher *self);

G_END_DECLS

#endif /* NUVASHALAUNCHER_LAUNCHER_H */
