/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher-private.h"
#include "app/errors.h"
#include "accounts/accounts.h"
#include "accounts/auth-microsoft.h"
#include "instance/instance-components.h"
#include "util/i18n.h"
#include "java/java.h"
#include "content/content-files.h"
#include "loaders/loaders.h"
#include "minecraft/minecraft-resolve.h"
#include "minecraft/minecraft-versions.h"
#include "minecraft/server-address.h"
#include "util/settings.h"

#include <string.h>

/* ---------------------------------------------------------- *
 * The pipeline
 * ---------------------------------------------------------- */

static void
set_log_private_values (NuvashaLauncher *self, const NuvashaLauncherLaunchSession *session)
{
  nuvashalauncher_secure_clear_string (&self->log_access_token);
  nuvashalauncher_secure_clear_string (&self->log_session);
  g_clear_pointer (&self->log_uuid, g_free);

  g_free (self->log_dashed_uuid);
  self->log_dashed_uuid = session ? g_strdup (session->uuid) : NULL;
  if (session == NULL)
    return;

  g_autofree char *undashed_uuid = NULL;
  if (session->uuid != NULL)
    {
      gsize len = strlen (session->uuid);
      undashed_uuid = g_malloc (len + 1);
      gsize j = 0;
      for (gsize i = 0; i < len; i++)
        {
          if (session->uuid[i] != '-')
            undashed_uuid[j++] = session->uuid[i];
        }
      undashed_uuid[j] = '\0';
    }

  if (session->access_token != NULL && *session->access_token != '\0' &&
      g_strcmp0 (session->access_token, NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN) != 0)
    {
      self->log_access_token = g_strdup (session->access_token);
      self->log_session = g_strdup_printf ("token:%s:%s",
                                           session->access_token,
                                           undashed_uuid != NULL ? undashed_uuid : "");
    }

  if (undashed_uuid != NULL)
    self->log_uuid = g_steal_pointer (&undashed_uuid);
}

/* The Java a launch runs with: the one the instance asks for, or the
 * closest compatible one when it asks for none.
 *
 * @required is the Java the document of the game asks for, which the
 * merged document of a loader names as its Minecraft version does. */
const NuvashaLauncherJava *
choose_java (NuvashaLauncher *self, GPtrArray *javas, int required,
             char       **instance_java)
{
  const NuvashaLauncherJava *java = NULL;

  g_object_get (self->instance, "java-path", instance_java, NULL);
  if (self->preparation.ignore_custom_java ||
      (*instance_java != NULL && **instance_java != '\0' &&
       !(g_file_test (*instance_java, G_FILE_TEST_IS_REGULAR) &&
         g_file_test (*instance_java, G_FILE_TEST_IS_EXECUTABLE))))
    g_clear_pointer (instance_java, g_free);

  java = nuvashalauncher_java_select (javas, *instance_java, required);

  if (java == NULL)
    {
      g_autofree char *reason = required > 0
        ? g_strdup_printf (_("No compatible Java %d runtime was found."), required)
        : g_strdup (_("No compatible Java runtime was found."));
      launcher_failed (self, reason);
      return NULL;
    }

  /* A JVM without AWT's window bridge cannot open the window the game
     draws in, so this is worth refusing before the game starts. */
  if (java->headless)
    {
      launcher_failed (self,
                       _("Select a Java runtime with desktop support, not a headless installation."));
      return NULL;
    }

  return java;
}

void
remember_java (NuvashaLauncher *self, const NuvashaLauncherJava *java)
{
  g_free (self->preparation.java_executable);
  self->preparation.java_executable = g_strdup (java->executable);
  self->preparation.java_major_version = java->major_version;
  g_free (self->preparation.java_arch);
  self->preparation.java_arch = g_strdup (java->arch);
  g_autofree char *major = g_strdup_printf ("%d", java->major_version);
  g_free (self->preparation.java_description);
  self->preparation.java_description = g_strjoin (" · ", java->version ? java->version : major,
                                                  java->arch ? java->arch : "unknown architecture",
                                                  java->vendor ? java->vendor : "unknown vendor", NULL);
}

typedef struct {
  NuvashaLauncher *launcher;
  guint64 generation;
  GPtrArray *mods;
  char *jvm_args;
  guint memory_mib;
  guint min_memory_mib;
  guint permgen_mib;
  guint effective_width;
  guint effective_height;
  gboolean effective_fullscreen;
  gboolean find_mangohud;
  gboolean find_gamemode;
  gboolean find_xrandr;
  char *mangohud_bin;
  char *gamemode_bin;
  char *legacy_server;
  char *server_host;
  guint16 server_port;
  gboolean has_xrandr;
} LaunchGamePlan;

static void
launch_game_plan_free (gpointer data)
{
  LaunchGamePlan *plan = data;
  if (plan == NULL)
    return;
  g_clear_object (&plan->launcher);
  g_clear_pointer (&plan->mods, g_ptr_array_unref);
  g_free (plan->jvm_args);
  g_free (plan->mangohud_bin);
  g_free (plan->gamemode_bin);
  g_free (plan->legacy_server);
  g_free (plan->server_host);
  g_free (plan);
}

static void
finish_run_the_game (NuvashaLauncher *self,
                     const char      *effective_jvm_args,
                     guint            memory_mib,
                     guint            min_memory_mib,
                     guint            permgen_mib,
                     guint            effective_width,
                     guint            effective_height,
                     gboolean         effective_fullscreen,
                     gboolean         has_xrandr,
                     const char      *mangohud_bin,
                     const char      *gamemode_bin,
                     const char      *server_host,
                     guint16          server_port)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autofree char *offline_uuid = NULL;
  NuvashaLauncherAccount *account = NULL;
  NuvashaLauncherLaunchSession session;
  guint main_class_index;

  if (self->process.stop_requested || self->preparation.resolved == NULL)
    return;

  account = active_account (self);
  if (account == NULL && self->playing_account_id != NULL)
    {
      launcher_failed (self, _("The selected account was not found."));
      return;
    }

  if (self->active_offline_username != NULL)
    {
      offline_uuid = nuvashalauncher_account_offline_uuid (self->active_offline_username);
      session.name = self->active_offline_username;
      session.uuid = offline_uuid;
      session.user_type = NUVASHALAUNCHER_LAUNCH_OFFLINE_USER_TYPE;
      session.access_token = NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN;
    }
  else if (account != NULL)
    session = nuvashalauncher_launch_session_for (account);
  else
    {
      /* Nobody signed in: the game plays offline as Player, the name a
         fresh Minecraft falls back to, with the UUID the game derives
         from it so the same player is the same player every time. */
      offline_uuid = nuvashalauncher_account_offline_uuid (NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME);
      session.name = NUVASHALAUNCHER_LAUNCH_OFFLINE_NAME;
      session.uuid = offline_uuid;
      session.user_type = NUVASHALAUNCHER_LAUNCH_OFFLINE_USER_TYPE;
      session.access_token = NUVASHALAUNCHER_LAUNCH_OFFLINE_TOKEN;
    }

  set_log_private_values (self, &session);

  argv = nuvashalauncher_launch_build_arguments_internal (
    self->preparation.resolved, &session,
    self->preparation.java_executable,
    self->game_directory, effective_jvm_args,
    memory_mib, min_memory_mib, permgen_mib,
    self->preparation.java_major_version,
    FALSE, has_xrandr, &main_class_index, &error);

  if (argv == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      return;
    }

  if (effective_fullscreen)
    {
      gboolean has_fullscreen = FALSE;
      for (guint i = 0; i < argv->len; i++)
        if (g_strcmp0 (g_ptr_array_index (argv, i), "--fullscreen") == 0)
          {
            has_fullscreen = TRUE;
            break;
          }
      if (!has_fullscreen)
        g_ptr_array_add (argv, g_strdup ("--fullscreen"));
    }
  else if (effective_width > 0 && effective_height > 0)
    {
      gboolean has_width = FALSE;
      gboolean has_height = FALSE;
      for (guint i = 0; i < argv->len; i++)
        {
          const char *arg = g_ptr_array_index (argv, i);
          if (g_strcmp0 (arg, "--width") == 0)
            has_width = TRUE;
          else if (g_strcmp0 (arg, "--height") == 0)
            has_height = TRUE;
        }
      if (!has_width && !has_height)
        {
          g_ptr_array_add (argv, g_strdup ("--width"));
          g_ptr_array_add (argv, g_strdup_printf ("%u", effective_width));
          g_ptr_array_add (argv, g_strdup ("--height"));
          g_ptr_array_add (argv, g_strdup_printf ("%u", effective_height));
        }
    }

  {
    const char *qp_world = self->active_quick_play_world;
    const char *qp_server = self->active_quick_play_server;
    if (qp_world != NULL && *qp_world != '\0')
      {
        if (self->preparation.resolved->quick_play_singleplayer)
          {
            g_ptr_array_add (argv, g_strdup ("--quickPlaySingleplayer"));
            g_ptr_array_add (argv, g_strdup (qp_world));
          }
        else
          {
            log_line (self, TAG_STATE,
                      "[WARN] This Minecraft profile does not support singleplayer Quick Play.");
          }
      }
    else if (qp_server != NULL && *qp_server != '\0')
      {
        if (self->preparation.resolved->quick_play_multiplayer)
          {
            g_ptr_array_add (argv, g_strdup ("--quickPlayMultiplayer"));
            g_ptr_array_add (argv, g_strdup (qp_server));
          }
        else if (server_host != NULL)
          {
            g_ptr_array_add (argv, g_strdup ("--server"));
            g_ptr_array_add (argv, g_strdup (server_host));
            g_ptr_array_add (argv, g_strdup ("--port"));
            g_ptr_array_add (argv, g_strdup_printf ("%u", server_port));
          }
      }

    g_clear_pointer (&self->active_quick_play_world, g_free);
    g_clear_pointer (&self->active_quick_play_server, g_free);
  }

  /* Optional performance wrappers: gamemoderun wraps mangohud which wraps java. */
  if (mangohud_bin != NULL)
    {
      g_ptr_array_insert (argv, 0, g_strdup (mangohud_bin));
      main_class_index++;
    }

  if (gamemode_bin != NULL)
    {
      g_ptr_array_insert (argv, 0, g_strdup (gamemode_bin));
      main_class_index++;
    }

  log_section (self, "Java runtime");
  if (self->preparation.java_description)
    log_line (self, TAG_STATE, "  %s", self->preparation.java_description);
  else
    log_line (self, TAG_STATE, "  Java %d", self->preparation.java_major_version);
  log_line (self, TAG_STATE, "  Path: %s", self->preparation.java_executable);
  if (self->preparation.resolved->natives_directory)
    log_line (self, TAG_STATE, "  Natives path: %s", self->preparation.resolved->natives_directory);
  if (effective_fullscreen)
    log_line (self, TAG_STATE, "  Window: fullscreen");
  else if (effective_width && effective_height)
    log_line (self, TAG_STATE, "  Window: %u × %u", effective_width, effective_height);
  else
    log_line (self, TAG_STATE, "  Window: game default");

  /* The spawn reports its own failure as the Failed state; the error is
     only here for a caller that asked for one. */
  nuvashalauncher_launcher_spawn_game (self, argv, main_class_index, NULL);
}

static void
launch_tools_lookup_thread (GTask        *task,
                            gpointer      source_object G_GNUC_UNUSED,
                            gpointer      task_data,
                            GCancellable *cancellable)
{
  LaunchGamePlan *plan = task_data;

  /* Only filenames are needed here. Avoid opening archives or fetching metadata. */
  g_autofree char *path = g_build_filename (plan->launcher->game_directory, "mods", NULL);
  g_autoptr (GDir) dir = g_dir_open (path, 0, NULL);
  plan->mods = g_ptr_array_new_with_free_func (g_free);
  const char *name;
  while (dir && !g_cancellable_is_cancelled (cancellable) && (name = g_dir_read_name (dir)))
    {
      if (name[0] == '.')
        continue;
      if (!g_str_has_suffix (name, ".jar") && !g_str_has_suffix (name, ".zip") &&
          !g_str_has_suffix (name, ".jar" NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX) &&
          !g_str_has_suffix (name, ".zip" NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX))
        continue;
      g_autofree char *full_path = g_build_filename (path, name, NULL);
      if (g_file_test (full_path, G_FILE_TEST_IS_REGULAR))
        g_ptr_array_add (plan->mods, g_strdup (name));
    }
  g_ptr_array_sort_values (plan->mods, (GCompareFunc) g_ascii_strcasecmp);

  if (plan->find_mangohud)
    plan->mangohud_bin = g_find_program_in_path ("mangohud");
  if (plan->find_gamemode)
    plan->gamemode_bin = g_find_program_in_path ("gamemoderun");
  if (plan->find_xrandr)
    {
      g_autofree char *xrandr = g_find_program_in_path ("xrandr");
      plan->has_xrandr = (xrandr != NULL);
    }
  if (plan->legacy_server != NULL)
    {
      g_autofree char *host = NULL;
      guint16 port;
      gboolean explicit_port;

      if (!nuvashalauncher_server_parse_address (plan->legacy_server, &host, &port, &explicit_port))
        {
          g_task_return_new_error (task, NUVASHALAUNCHER_LAUNCH_ERROR,
                                   NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS,
                                   "%s", _("The server address is invalid."));
          return;
        }
      plan->server_host = nuvashalauncher_server_resolve_host (
        host, port, explicit_port, cancellable, &plan->server_port);
    }
  g_task_return_boolean (task, TRUE);
}

static void
on_launch_tools_ready (GObject      *source G_GNUC_UNUSED,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  LaunchGamePlan *plan = user_data;
  NuvashaLauncher *self = plan->launcher;

  g_autoptr (GError) error = NULL;
  gboolean ready = g_task_propagate_boolean (G_TASK (result), &error);

  if (plan->generation != self->launch_generation ||
      self->process.stop_requested ||
      (self->preparation.cancellable != NULL &&
       g_cancellable_is_cancelled (self->preparation.cancellable)))
    return;

  if (!ready)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      return;
    }

  if (plan->mods->len > 0)
    {
      g_autofree char *title = g_strdup_printf ("Mods (%u)", plan->mods->len);
      log_section (self, title);
      for (guint i = 0; i < plan->mods->len; i++)
        {
          g_autofree char *file = g_filename_display_name (g_ptr_array_index (plan->mods, i));
          gboolean disabled = g_str_has_suffix (file, NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX);
          if (disabled)
            file[strlen (file) - strlen (NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX)] = 0;
          g_strdelimit (file, "\r\n", ' ');
          log_line (self, TAG_STATE, "  [%s] %s%s", disabled ? "✘" : "✔",
                    file, disabled ? " (disabled)" : "");
        }
    }
  self->preparation.use_gamemode = plan->find_gamemode && plan->gamemode_bin == NULL;

  finish_run_the_game (self, plan->jvm_args, plan->memory_mib,
                       plan->min_memory_mib, plan->permgen_mib,
                       plan->effective_width, plan->effective_height,
                       plan->effective_fullscreen, plan->has_xrandr,
                       plan->mangohud_bin, plan->gamemode_bin,
                       plan->server_host, plan->server_port);
}

/* The last step of every launch: the arguments the game is started with,
 * and the game. Everything before this has only been deciding what they
 * will be. */
static void
run_the_game (NuvashaLauncher *self)
{
  g_autofree char *jvm_args = NULL;

  if (self->process.stop_requested || self->preparation.resolved == NULL)
    return;

  guint memory_mib = 0;
  guint min_memory_mib = 0;
  guint permgen_mib = 0;
  guint game_width = 0;
  guint game_height = 0;
  gint game_fullscreen = -1;
  gint use_dedicated_gpu = -1;
  gint use_gamemode = -1;
  gint use_mangohud = -1;
  g_autoptr (NuvashaLauncherSettings) settings =
    self->settings != NULL ? g_object_ref (self->settings) : nuvashalauncher_settings_new ();
  const char *effective_jvm_args = NULL;
  guint effective_width = 0;
  guint effective_height = 0;
  gboolean effective_fullscreen = FALSE;
  gboolean effective_gpu = FALSE;
  gboolean effective_gamemode = FALSE;
  gboolean effective_mangohud = FALSE;
  gboolean need_xrandr = FALSE;

  g_object_get (self->instance,
                "jvm-args", &jvm_args,
                "memory-mib", &memory_mib,
                "min-memory-mib", &min_memory_mib,
                "permgen-mib", &permgen_mib,
                "game-width", &game_width,
                "game-height", &game_height,
                "game-fullscreen", &game_fullscreen,
                "use-dedicated-gpu", &use_dedicated_gpu,
                "use-gamemode", &use_gamemode,
                "use-mangohud", &use_mangohud,
                NULL);

  if (memory_mib == 0)
    memory_mib = nuvashalauncher_settings_get_default_memory_mib (settings);
  if (self->disable_min_heap)
    min_memory_mib = 0;
  else if (min_memory_mib == 0)
    min_memory_mib = nuvashalauncher_settings_get_default_min_memory_mib (settings);
  if (permgen_mib == 0)
    permgen_mib = nuvashalauncher_settings_get_default_permgen_mib (settings);

  guint max_memory_mib = nuvashalauncher_settings_get_max_memory_mib ();
  if (memory_mib > max_memory_mib)
    {
      launch_finished_with_error (
        self, g_error_new (NUVASHALAUNCHER_LAUNCH_ERROR,
                           NUVASHALAUNCHER_LAUNCH_ERROR_ARGUMENTS,
                           "the configured RAM (%u MiB) exceeds the system limit (%u MiB)",
                           memory_mib, max_memory_mib));
      return;
    }

  effective_jvm_args = (jvm_args != NULL && *jvm_args != '\0')
                         ? jvm_args
                         : nuvashalauncher_settings_get_default_jvm_args (settings);

  effective_width = game_width > 0
                      ? game_width
                      : nuvashalauncher_settings_get_default_game_width (settings);
  effective_height = game_height > 0
                       ? game_height
                       : nuvashalauncher_settings_get_default_game_height (settings);
  effective_fullscreen = game_fullscreen >= 0
                           ? (game_fullscreen != 0)
                           : nuvashalauncher_settings_get_default_game_fullscreen (settings);
  effective_gpu = use_dedicated_gpu >= 0
                    ? (use_dedicated_gpu != 0)
                    : nuvashalauncher_settings_get_default_use_dedicated_gpu (settings);
  effective_gamemode = use_gamemode >= 0
                         ? (use_gamemode != 0)
                         : nuvashalauncher_settings_get_default_use_gamemode (settings);
  effective_mangohud = use_mangohud >= 0
                         ? (use_mangohud != 0)
                         : nuvashalauncher_settings_get_default_use_mangohud (settings);

  self->preparation.use_dedicated_gpu = effective_gpu;
  need_xrandr =
    nuvashalauncher_launch_classpath_uses_lwjgl2 (self->preparation.resolved->classpath);

  const char *legacy_server = self->active_quick_play_world == NULL &&
                             !self->preparation.resolved->quick_play_multiplayer
                               ? self->active_quick_play_server : NULL;

  LaunchGamePlan *plan = g_new0 (LaunchGamePlan, 1);
  g_autoptr (GTask) worker = NULL;

  plan->launcher = g_object_ref (self);
  plan->generation = self->launch_generation;
  plan->jvm_args = g_strdup (effective_jvm_args);
  plan->memory_mib = memory_mib;
  plan->min_memory_mib = min_memory_mib;
  plan->permgen_mib = permgen_mib;
  plan->effective_width = effective_width;
  plan->effective_height = effective_height;
  plan->effective_fullscreen = effective_fullscreen;
  plan->find_mangohud = effective_mangohud;
  plan->find_gamemode = effective_gamemode;
  plan->find_xrandr = need_xrandr;
  plan->legacy_server = g_strdup (legacy_server);

  worker = g_task_new (NULL, self->preparation.cancellable,
                       on_launch_tools_ready, plan);
  g_task_set_task_data (worker, plan, launch_game_plan_free);
  g_task_run_in_thread (worker, launch_tools_lookup_thread);
}

typedef struct {
  NuvashaLauncher *launcher;
  NuvashaLauncherTaskScope *operation;
  GPtrArray *javas;
  guint64 generation;
  LauncherJavaResolvedFunc callback;
  gpointer user_data;
  GDestroyNotify destroy_data;
} LauncherJavaResolve;

static void
launcher_java_resolve_free (LauncherJavaResolve *resolve)
{
  if (resolve == NULL)
    return;
  if (resolve->destroy_data != NULL && resolve->user_data != NULL)
    resolve->destroy_data (resolve->user_data);
  g_clear_object (&resolve->launcher);
  g_clear_pointer (&resolve->javas, g_ptr_array_unref);
  if (resolve->operation != NULL)
    nuvashalauncher_task_scope_unref (resolve->operation);
  g_free (resolve);
}

static void
on_resolve_java_detected_cb (GObject *source G_GNUC_UNUSED,
                             GAsyncResult *result,
                             gpointer user_data)
{
  LauncherJavaResolve *resolve = user_data;
  NuvashaLauncher *self = resolve->launcher;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) javas = nuvashalauncher_java_detect_finish (result, &error);

  if (resolve->generation != self->launch_generation ||
      self->process.stop_requested ||
      nuvashalauncher_error_is_cancelled (error))
    {
      launcher_java_resolve_free (resolve);
      return;
    }

  resolve->callback (self, javas, error, resolve->user_data);
  launcher_java_resolve_free (resolve);
}

static void
on_resolve_custom_java_probed_cb (GObject *source G_GNUC_UNUSED,
                                  GAsyncResult *result,
                                  gpointer user_data)
{
  LauncherJavaResolve *resolve = user_data;
  NuvashaLauncher *self = resolve->launcher;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherJava) custom =
    nuvashalauncher_java_probe_finish (result, &error);

  if (resolve->generation != self->launch_generation ||
      self->process.stop_requested ||
      nuvashalauncher_error_is_cancelled (error))
    {
      launcher_java_resolve_free (resolve);
      return;
    }

  if (custom == NULL)
    {
      self->preparation.ignore_custom_java = TRUE;
      g_clear_pointer (&resolve->operation, nuvashalauncher_task_scope_unref);
      resolve->operation = nuvashalauncher_java_detect_async (
        on_resolve_java_detected_cb, resolve);
      nuvashalauncher_task_scope_follow_cancellable (
        resolve->operation, self->preparation.cancellable);
      return;
    }

  g_ptr_array_add (resolve->javas, g_steal_pointer (&custom));
  resolve->callback (self, resolve->javas, NULL, resolve->user_data);
  launcher_java_resolve_free (resolve);
}

void
launcher_resolve_java_async (NuvashaLauncher          *self,
                             LauncherJavaResolvedFunc  callback,
                             gpointer                  user_data,
                             GDestroyNotify            destroy_data)
{
  g_autofree char *instance_java = NULL;
  LauncherJavaResolve *resolve = g_new0 (LauncherJavaResolve, 1);

  resolve->launcher = g_object_ref (self);
  resolve->generation = self->launch_generation;
  resolve->callback = callback;
  resolve->user_data = user_data;
  resolve->destroy_data = destroy_data;

  if (!self->preparation.ignore_custom_java)
    g_object_get (self->instance, "java-path", &instance_java, NULL);

  if (instance_java != NULL && *instance_java != '\0')
    {
      if (g_file_test (instance_java, G_FILE_TEST_IS_REGULAR) &&
          g_file_test (instance_java, G_FILE_TEST_IS_EXECUTABLE))
        {
          resolve->javas = g_ptr_array_new_with_free_func (
            (GDestroyNotify) nuvashalauncher_java_free);
          resolve->operation = nuvashalauncher_java_probe_async (
            instance_java, on_resolve_custom_java_probed_cb, resolve);
        }
      else
        {
          self->preparation.ignore_custom_java = TRUE;
          resolve->operation = nuvashalauncher_java_detect_async (
            on_resolve_java_detected_cb, resolve);
        }
    }
  else
    {
      resolve->operation = nuvashalauncher_java_detect_async (
        on_resolve_java_detected_cb, resolve);
    }

  nuvashalauncher_task_scope_follow_cancellable (
    resolve->operation, self->preparation.cancellable);
}

static void
on_launch_java_resolved (NuvashaLauncher *self,
                         GPtrArray       *javas,
                         GError          *error,
                         gpointer         user_data G_GNUC_UNUSED)
{
  g_autofree char *instance_java = NULL;
  const NuvashaLauncherJava *java = NULL;

  if (javas == NULL)
    {
      launch_finished_with_error (self, g_error_copy (error));
      return;
    }

  java = choose_java (self, javas,
                      self->preparation.resolved != NULL
                        ? self->preparation.resolved->java_major_version
                        : 0,
                      &instance_java);
  if (java == NULL)
    return;

  remember_java (self, java);
  run_the_game (self);
}

void
on_resolved (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
             gpointer user_data)
{
  LauncherGenCall *call = user_data;
  g_autoptr (NuvashaLauncher) self = g_steal_pointer (&call->launcher);
  guint64 generation = call->generation;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherResolvedVersion *resolved = nuvashalauncher_resolve_version_finish (result, &error);

  if (generation != self->launch_generation || self->process.stop_requested)
    {
      if (resolved != NULL)
        nuvashalauncher_resolved_version_free (resolved);
      launcher_gen_call_free (call);
      return;
    }

  launcher_gen_call_free (call);

  if (self->preparation.download != NULL)
    {
      nuvashalauncher_download_finish (self->preparation.download);
      g_clear_object (&self->preparation.download);
    }

  if (resolved == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      return;
    }

  /* The resolve is where every download of a launch happens, so this is
     the moment the command line starts being built. */
  g_clear_pointer (&self->preparation.resolved, nuvashalauncher_resolved_version_free);
  self->preparation.resolved = resolved;

  /* A loader that was installed on the way here already chose the Java it
     is installed and run with. */
  if (self->preparation.java_executable != NULL)
    {
      run_the_game (self);
      return;
    }

  set_state (self, NUVASHALAUNCHER_LAUNCH_LAUNCHING, "choosing Java");

  launcher_resolve_java_async (self, on_launch_java_resolved, NULL, NULL);
}

/* The resolve reports what it is fetching as it goes, which is where
   the Downloading state and its numbers come from. A version can hold
   thousands of files, so the numbers are only passed on when the
   percentage they add up to changes: a view has no use for five
   thousand state changes that all say 63%. */
void
on_resolve_progress (const NuvashaLauncherResolveProgress *progress, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);
  guint percent;
  g_autofree char *detail = NULL;

  if (!nuvashalauncher_launch_state_is_busy (self->state) || self->process.stop_requested)
    return;

  if (progress->stage != NULL &&
      g_strcmp0 (self->process.last_stage, progress->stage) != 0)
    {
      g_free (self->process.last_stage);
      self->process.last_stage = g_strdup (progress->stage);
      self->process.last_percent = G_MAXUINT;
      log_line (self, TAG_STATE, "  Downloading %s for Minecraft %s",
                progress->stage, self->version != NULL ? self->version : "");
      if (self->preparation.download != NULL)
        nuvashalauncher_download_set_detail (
          self->preparation.download,
          g_strcmp0 (progress->stage, "assets") == 0
            ? _("Downloading assets…")
            : _("Downloading dependencies…"));
    }

  if (self->preparation.download != NULL)
    nuvashalauncher_download_set_progress (self->preparation.download,
                                           progress->done, progress->total);

  if (progress->total > progress->done)
    {
      percent = (progress->done * 100) / progress->total;

      if (percent == self->process.last_percent)
        return;

      self->process.last_percent = percent;
      detail = g_strdup_printf ("%s %u%%", progress->stage, percent);
      set_state (self, NUVASHALAUNCHER_LAUNCH_DOWNLOADING, detail);
      return;
    }

  if (self->state == NUVASHALAUNCHER_LAUNCH_DOWNLOADING)
    set_state (self, NUVASHALAUNCHER_LAUNCH_PREPARING, self->version);
}
