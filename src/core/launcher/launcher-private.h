/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_LAUNCHER_PRIVATE_H
#define NUVASHALAUNCHER_LAUNCHER_PRIVATE_H

#include "launcher.h"
#include "download/downloads.h"
#include "java/java.h"
#include "util/task.h"

#define TAG_STATE "state"
#define TAG_STDOUT "stdout"
#define TAG_STDERR "stderr"

struct _NuvashaLauncher
{
  GObject parent_instance;

  NuvashaLauncherInstance *instance;
  NuvashaLauncherSettings *settings;
  char *version;
  char *game_directory;
  int instance_lock_fd;

  NuvashaLauncherLaunchState state;
  char *detail; /* optional state detail */
  GError *launch_error;
  guint64 launch_generation;

  char *pending_quick_play_world;
  char *pending_quick_play_server;
  char *active_quick_play_world;
  char *active_quick_play_server;
  gboolean disable_min_heap;
  char *pending_offline_username;
  char *active_offline_username;

  /* Per-launch values that must not appear in game output or launcher logs. */
  char *log_access_token;
  char *log_session;
  char *log_player;
  char *log_uuid;
  char *log_dashed_uuid;

  /* Log lines, newest last and bounded by settings. */
  GQueue *lines;
  GPtrArray *pending_batch;
  guint batch_flush_source;
  time_t last_log_second;
  char last_log_stamp[16];

  /* Values selected during launch preparation. */
  struct {
    GCancellable *cancellable;
    NuvashaLauncherDownload *download;
    NuvashaLauncherResolvedVersion *resolved;
    char *java_executable;
    int java_major_version;
    char *java_arch;
    char *java_description;
    gboolean use_dedicated_gpu;
    gboolean use_gamemode;
    gboolean ignore_custom_java;
  } preparation;
  struct {
    GSubprocess *process;
    pid_t pgid;
    gboolean exited;
    gboolean exited_normally;
    gboolean terminated_by_signal;
    int exit_status;
    int term_signal;
    gint64 started_at; /* unix microseconds, for crash reports */
    guint readers;
    char *xml_prefix[2]; /* pending Log4j event per output stream */
    GCancellable *reader_cancellable;
    guint reader_drain_timeout;
    guint stop_timeout;
    guint last_percent;
    char *last_stage;
    gboolean stop_requested;
  } process;

  /* Accounts used by the launch; the active account is read when building
   * the command line. */
  NuvashaLauncherAccounts *accounts;
  char *account_id_override;
  char *playing_account_id;
  NuvashaLauncherTaskScope *scope;

};

extern guint nuvashalauncher_launcher_signals[NUVASHALAUNCHER_LAUNCHER_N_SIGNALS];

typedef struct {
  NuvashaLauncher *launcher;
  guint64          generation;
  char            *account_id;
} LauncherGenCall;

static inline LauncherGenCall *
launcher_gen_call_new (NuvashaLauncher *self)
{
  LauncherGenCall *call = g_new0 (LauncherGenCall, 1);
  call->launcher = g_object_ref (self);
  call->generation = self->launch_generation;
  return call;
}

static inline void
launcher_gen_call_free (LauncherGenCall *call)
{
  if (call == NULL)
    return;
  g_clear_object (&call->launcher);
  g_free (call->account_id);
  g_free (call);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC (LauncherGenCall, launcher_gen_call_free)

void log_line (NuvashaLauncher *self, const char *tag, const char *format, ...)
  G_GNUC_PRINTF (3, 4);
void log_line_raw (NuvashaLauncher *self, const char *tag, const char *text);
char *launch_redact_lines (GPtrArray *argv);
void log_launch_header (NuvashaLauncher *self, const char *version, gboolean online);
void log_loader_fetch (NuvashaLauncher *self, const char *loader, const char *release,
                       const char *version);
void log_launch_mods (NuvashaLauncher *self, GPtrArray *mods);
void log_java_runtime (NuvashaLauncher *self, const char *description, int major,
                       const char *executable, const char *natives,
                       guint width, guint height, gboolean fullscreen);
void log_process_id (NuvashaLauncher *self, const char *identifier);
void log_section (NuvashaLauncher *self, const char *title);
void flush_log_batch (NuvashaLauncher *self);
void set_state (NuvashaLauncher *self, NuvashaLauncherLaunchState state,
                const char *detail);
void launcher_failed (NuvashaLauncher *self, const char *reason);
gboolean on_stop_timeout (gpointer user_data);
void finish_launch (NuvashaLauncher *self);
NuvashaLauncherAccount *active_account (NuvashaLauncher *self);
void on_manifest_ready (GObject *source, GAsyncResult *result,
                        gpointer user_data);
void launch_finished_with_error (NuvashaLauncher *self, GError *error);
void launcher_auth_failed_for (NuvashaLauncher *self, const char *account_id, const GError *error);
const NuvashaLauncherJava *choose_java (NuvashaLauncher *self, GPtrArray *javas, int required);
void remember_java (NuvashaLauncher *self, const NuvashaLauncherJava *java);
void on_resolved (GObject *source, GAsyncResult *result, gpointer user_data);
void on_resolve_progress (const NuvashaLauncherResolveProgress *progress,
                          gpointer user_data);
gboolean nuvashalauncher_launch_classpath_uses_lwjgl2 (const char *classpath);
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
GPtrArray *nuvashalauncher_launch_build_arguments_internal (
  const NuvashaLauncherResolvedVersion *resolved,
  const NuvashaLauncherLaunchSession   *session,
  const char                           *java_executable,
  const char                           *game_directory,
  const char                           *jvm_args,
  guint                                 memory_mib,
  guint                                 min_memory_mib,
  guint                                 permgen_mib,
  int                                   java_major_version,
  gboolean                              check_xrandr,
  gboolean                              has_xrandr,
  guint                                 width,
  guint                                 height,
  guint                                *main_class_index,
  GError                              **error);
gboolean nuvashalauncher_launcher_spawn_game (NuvashaLauncher *self,
                                               GPtrArray *argv,
                                               guint main_class_index,
                                               GError **error);
void nuvashalauncher_launcher_signal_process_group (NuvashaLauncher *self,
                                                    int signal_number);

/* The callback takes ownership of user_data. On cancellation destroy_data frees it. */
typedef void (*LauncherJavaResolvedFunc) (NuvashaLauncher *self,
                                          GPtrArray       *javas,
                                          GError          *error,
                                          gpointer         user_data);

void launcher_resolve_java_async (NuvashaLauncher          *self,
                                  LauncherJavaResolvedFunc  callback,
                                  gpointer                  user_data,
                                  GDestroyNotify            destroy_data);

#endif /* NUVASHALAUNCHER_LAUNCHER_PRIVATE_H */
