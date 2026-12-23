/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "launcher-private.h"
#include "accounts/auth-microsoft.h"
#include "instance/instance-components.h"
#include "java/java.h"
#include "loaders/loaders.h"
#include "loaders/loader-patches.h"
#include "minecraft/minecraft-resolve.h"
#include "minecraft/minecraft-versions.h"
#include "util/i18n.h"

/* Internal loader-install/profile pipeline. */

typedef struct {
  NuvashaLauncher *launcher; /* the reference this work holds */
  NuvashaLauncherVersionManifest *manifest;
  NuvashaLauncherLoader loader;
  NuvashaLauncherVersionDescription *profile; /* the document the loader adds */
  char *game_version;
  char *loader_version;

  /* The operation this request is waiting on, released with it. */
  NuvashaLauncherTaskScope *operation;
  guint64 generation;
} LoaderRequest;

static void
loader_request_free (LoaderRequest *request)
{
  g_clear_object (&request->manifest);
  g_clear_object (&request->profile);
  g_clear_object (&request->launcher);

  if (request->operation != NULL)
    nuvashalauncher_task_scope_unref (request->operation);

  g_free (request->game_version);
  g_free (request->loader_version);
  g_free (request);
}

typedef struct {
  NuvashaLauncher *launcher;
  NuvashaLauncherVersionDescription *merged;
  char *client_jar;
  NuvashaLauncherTaskScope *operation;
  GPtrArray *javas;
  guint64 generation;
} ResolveJavaCheck;

static void
resolve_java_check_free (ResolveJavaCheck *check)
{
  if (check == NULL)
    return;

  g_clear_object (&check->launcher);
  g_clear_object (&check->merged);
  g_free (check->client_jar);
  g_clear_pointer (&check->javas, g_ptr_array_unref);
  if (check->operation != NULL)
    nuvashalauncher_task_scope_unref (check->operation);
  g_free (check);
}

static void
on_download_cancelled (GCancellable *cancellable G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);

  nuvashalauncher_launcher_stop (self);
}

static void
begin_description_resolve (NuvashaLauncher                   *self,
                           NuvashaLauncherVersionDescription *merged,
                           const char                        *client_jar)
{
  g_autofree char *natives_dir =
    g_build_filename (self->game_directory, "natives", NULL);
  g_autofree char *title = g_strdup_printf (
    _("Minecraft %s"), self->version != NULL ? self->version : "");

  if (self->preparation.download != NULL)
    {
      nuvashalauncher_download_finish (self->preparation.download);
      g_clear_object (&self->preparation.download);
    }
  self->preparation.download = g_object_ref (
    nuvashalauncher_downloads_add (NUVASHALAUNCHER_DOWNLOAD_GAME, title));
  nuvashalauncher_download_set_detail (self->preparation.download,
                                       _("Preparing files…"));
  nuvashalauncher_download_set_progress (self->preparation.download, 0, 0);
  g_signal_connect_object (
    nuvashalauncher_download_get_cancellable (self->preparation.download),
    "cancelled", G_CALLBACK (on_download_cancelled), self, 0);

  NuvashaLauncherTaskScope *resolving = nuvashalauncher_resolve_description_async (
    merged, merged->id, client_jar, NULL, natives_dir, NULL, self->preparation.java_arch,
    on_resolve_progress, self, on_resolved, launcher_gen_call_new (self));

  nuvashalauncher_task_scope_follow_cancellable (resolving,
                                     self->preparation.cancellable);
  nuvashalauncher_task_scope_unref_when_done (resolving);
}

static void
finish_resolve_java_check (ResolveJavaCheck *check, GPtrArray *javas)
{
  NuvashaLauncher *self = check->launcher;
  g_autofree char *instance_java = NULL;
  int required = (check->merged != NULL && check->merged->java_version != NULL)
                   ? check->merged->java_version->major_version
                   : 0;
  const NuvashaLauncherJava *java = choose_java (self, javas, required, &instance_java);

  if (java == NULL)
    return;

  remember_java (self, java);
  begin_description_resolve (self, check->merged, check->client_jar);
}

static void
on_resolve_java_resolved (NuvashaLauncher *self,
                          GPtrArray       *javas,
                          GError          *error,
                          gpointer         user_data)
{
  ResolveJavaCheck *check = user_data;

  if (javas == NULL)
    {
      launch_finished_with_error (self, g_error_copy (error));
      return;
    }

  finish_resolve_java_check (check, javas);
}

static void
start_description_resolve (NuvashaLauncher                   *self,
                           NuvashaLauncherVersionDescription *merged,
                           const char                        *client_jar)
{
  /* If Java was already selected (e.g. before a Forge/NeoForge installer),
   * go straight to resolving and downloading game files. */
  if (self->preparation.java_executable != NULL)
    {
      begin_description_resolve (self, merged, client_jar);
      return;
    }

  /* Verify a compatible Java runtime is available before downloading any
   * game files, libraries, or assets so missing-Java launches fail fast. */
  ResolveJavaCheck *check = g_new0 (ResolveJavaCheck, 1);

  check->launcher = g_object_ref (self);
  check->merged = g_object_ref (merged);
  check->client_jar = g_strdup (client_jar);
  check->generation = self->launch_generation;

  launcher_resolve_java_async (self, on_resolve_java_resolved, check,
                               (GDestroyNotify) resolve_java_check_free);
}

/* What an install is fetching, which is a handful of files out of the
   loader's own maven: the same numbers as the resolve reports, so the
   state a screen shows is the same shape whichever is running. */
static void
on_install_progress (const char *stage, guint done, guint total,
                     gpointer user_data)
{
  NuvashaLauncher *self = NUVASHALAUNCHER_LAUNCHER (user_data);
  guint percent;
  g_autofree char *detail = NULL;

  if (!nuvashalauncher_launch_state_is_busy (self->state) ||
      self->process.stop_requested || total == 0)
    return;

  percent = (guint) (((guint64) done * 100) / total);

  if (g_strcmp0 (self->process.last_stage, stage) != 0)
    {
      g_free (self->process.last_stage);
      self->process.last_stage = g_strdup (stage);
      self->process.last_percent = G_MAXUINT;
    }

  if (percent == self->process.last_percent)
    return;

  self->process.last_percent = percent;
  detail = g_strdup_printf ("%s %u%%", stage, percent);
  set_state (self, NUVASHALAUNCHER_LAUNCH_DOWNLOADING, detail);
}

static void
on_install_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  LoaderRequest *request = user_data;
  NuvashaLauncher *self = request->launcher;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherLoaderInstall) install = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) merged = NULL;

  install = nuvashalauncher_loaders_install_finish (result, &error);

  if (request->generation != self->launch_generation || self->process.stop_requested)
    {
      loader_request_free (request);
      return;
    }

  if (install == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      loader_request_free (request);
      return;
    }

  /* What the loader added to the game: its own document over the one of
     the Minecraft version, and the client jar its processors patched. */
  merged = nuvashalauncher_version_description_merge (request->profile, install->description);

  {
    g_autoptr (NuvashaLauncherVersionDescription) patched =
      nuvashalauncher_loader_patches_apply (merged, self->game_directory, &error);
    if (patched == NULL)
      {
        launch_finished_with_error (self, g_steal_pointer (&error));
        loader_request_free (request);
        return;
      }
    g_clear_object (&merged);
    merged = g_steal_pointer (&patched);
  }

  /* The resolve is the launch now, and it keeps itself: the request is
     about the install, which is over. */
  start_description_resolve (self, merged, install->client_jar);

  loader_request_free (request);
}

/* The Java that runs the processors of an install is the Java the game
   runs, so it is chosen once and kept for the launch itself. */
static void
finish_java_for_the_install (LoaderRequest *request, GPtrArray *javas)
{
  NuvashaLauncher *self = request->launcher;
  g_autofree char *instance_java = NULL;
  const NuvashaLauncherJava *java = NULL;
  int required = 0;

  /* The Java version the game asks for is the one the Minecraft document
     names: a loader document of its own does not say. */
  if (request->profile != NULL && request->profile->java_version != NULL)
    required = request->profile->java_version->major_version;

  java = choose_java (self, javas, required, &instance_java);

  if (java == NULL)
    {
      loader_request_free (request);
      return;
    }

  remember_java (self, java);
  log_line (self, TAG_STATE, "  Installing %s %s with Java %d at %s",
            nuvashalauncher_loader_display_name (request->loader), request->loader_version,
            java->major_version, java->executable);

  /* The Java answer is in: its handle is released and the install takes
   the request's one. */
  g_clear_pointer (&request->operation, nuvashalauncher_task_scope_unref);
  request->operation = nuvashalauncher_loaders_install_async (
    request->loader, request->game_version, request->loader_version,
    request->profile, java->executable, NULL, on_install_progress, self,
    on_install_done, request);
  nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                     self->preparation.cancellable);
}

static void
on_install_java_resolved (NuvashaLauncher *self,
                          GPtrArray       *javas,
                          GError          *error,
                          gpointer         user_data)
{
  LoaderRequest *request = user_data;

  if (javas == NULL)
    {
      launch_finished_with_error (self, g_error_copy (error));
      loader_request_free (request);
      return;
    }

  finish_java_for_the_install (request, javas);
}

/* ---------------------------------------------------------- *
 * What the loader of an instance adds to its game
 * ---------------------------------------------------------- */

/* The document of a loader version is a version document of its own that
 * inherits from a Minecraft version, so a loader instance runs that
 * document merged over the one it inherits from: the same merge a
 * profile inherits from its parent. */
/* The document of the Minecraft version, for a loader that has to be
 * installed: the install patches its client jar, so it is the document of
 * the game that is wanted first. */
static void
on_game_document (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                  gpointer user_data)
{
  LoaderRequest *request = user_data;
  NuvashaLauncher *self = request->launcher;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherVersionDescription *document = nuvashalauncher_version_load_finish (result, &error);

  if (request->generation != self->launch_generation || self->process.stop_requested)
    {
      if (document != NULL)
        g_object_unref (document);
      loader_request_free (request);
      return;
    }

  if (document == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      loader_request_free (request);
      return;
    }

  request->profile = document;

  set_state (self, NUVASHALAUNCHER_LAUNCH_LAUNCHING, "choosing Java");

  g_clear_pointer (&request->operation, nuvashalauncher_task_scope_unref);
  launcher_resolve_java_async (self, on_install_java_resolved, request, NULL);
}

static void
on_vanilla_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                   gpointer user_data)
{
  LoaderRequest *request = user_data;
  NuvashaLauncher *self = request->launcher;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) vanilla =
    nuvashalauncher_version_load_finish (result, &error);
  g_autoptr (NuvashaLauncherVersionDescription) merged = NULL;

  if (request->generation != self->launch_generation || self->process.stop_requested)
    {
      loader_request_free (request);
      return;
    }

  if (vanilla == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      loader_request_free (request);
      return;
    }

  merged = nuvashalauncher_version_description_merge (vanilla, request->profile);

  {
    g_autoptr (NuvashaLauncherVersionDescription) patched =
      nuvashalauncher_loader_patches_apply (merged, self->game_directory, &error);
    if (patched == NULL)
      {
        launch_finished_with_error (self, g_steal_pointer (&error));
        loader_request_free (request);
        return;
      }
    g_clear_object (&merged);
    merged = g_steal_pointer (&patched);
  }

  /* The resolve is the launch now, and it keeps itself: the request is
     about the loader profile, which is over. */
  start_description_resolve (self, merged, NULL);

  loader_request_free (request);
}

static void
on_profile_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                   gpointer user_data)
{
  LoaderRequest *request = user_data;
  NuvashaLauncher *self = request->launcher;
  g_autoptr (GError) error = NULL;
  NuvashaLauncherVersionDescription *profile =
    nuvashalauncher_loaders_profile_finish (result, &error);

  if (request->generation != self->launch_generation || self->process.stop_requested)
    {
      if (profile != NULL)
        g_object_unref (profile);
      loader_request_free (request);
      return;
    }

  if (profile == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      loader_request_free (request);
      return;
    }

  request->profile = profile;

  /* The vanilla document is the next step; it takes the request's handle. */
  nuvashalauncher_task_scope_unref (request->operation);
  request->operation = nuvashalauncher_version_load_async (request->manifest,
                                              request->game_version,
                                              on_vanilla_loaded, request);
  nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                     self->preparation.cancellable);
}

static void
resolve_with_a_loader (NuvashaLauncher *self,
                       NuvashaLauncherVersionManifest *manifest,
                       NuvashaLauncherLoader           loader,
                       const char         *loader_version)
{
  LoaderRequest *request = g_new0 (LoaderRequest, 1);

  request->launcher = g_object_ref (self);
  request->manifest = g_object_ref (manifest);
  request->loader = loader;
  request->game_version = g_strdup (self->version);
  request->loader_version = g_strdup (loader_version);
  request->generation = self->launch_generation;

  /* A loader that publishes an installer is installed before the game it
     runs is resolved: its processors patch the client jar the game then
     starts from, so the document of the Minecraft version comes first. */
  if (nuvashalauncher_loader_publishes_an_installer (loader))
    {
      log_line (self, TAG_STATE, "  Installing %s %s for %s",
                nuvashalauncher_loader_display_name (loader), loader_version,
                self->version != NULL ? self->version : "");

      request->operation = nuvashalauncher_version_load_async (manifest, request->game_version,
                                             on_game_document, request);
      nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                         self->preparation.cancellable);
      return;
    }

  log_line (self, TAG_STATE, "  Fetching %s %s for Minecraft %s",
            nuvashalauncher_loader_display_name (loader), loader_version,
            self->version != NULL ? self->version : "");

  request->operation = nuvashalauncher_loaders_profile_async (loader, request->game_version,
                                                 loader_version,
                                                 on_profile_loaded, request);
  nuvashalauncher_task_scope_follow_cancellable (request->operation,
                                     self->preparation.cancellable);
}

static void
on_vanilla_only_loaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                        gpointer user_data)
{
  LauncherGenCall *call = user_data;
  g_autoptr (NuvashaLauncher) self = g_steal_pointer (&call->launcher);
  guint64 generation = call->generation;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) document =
    nuvashalauncher_version_load_finish (result, &error);

  if (generation != self->launch_generation || self->process.stop_requested)
    {
      launcher_gen_call_free (call);
      return;
    }

  launcher_gen_call_free (call);

  if (document == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      return;
    }

  {
    g_autoptr (NuvashaLauncherVersionDescription) patched =
      nuvashalauncher_loader_patches_apply (document, self->game_directory, &error);
    if (patched == NULL)
      {
        launch_finished_with_error (self, g_steal_pointer (&error));
        return;
      }
    start_description_resolve (self, patched, NULL);
    return;
  }
}

void
on_manifest_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                   gpointer user_data)
{
  LauncherGenCall *call = user_data;
  g_autoptr (NuvashaLauncher) self = g_steal_pointer (&call->launcher);
  guint64 generation = call->generation;
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionManifest) manifest =
    nuvashalauncher_version_manifest_fetch_finish (result, &error);

  if (generation != self->launch_generation || self->process.stop_requested)
    {
      launcher_gen_call_free (call);
      return;
    }

  launcher_gen_call_free (call);

  if (manifest == NULL)
    {
      launch_finished_with_error (self, g_steal_pointer (&error));
      return;
    }

  {
    g_autofree char *loader_version = NULL;
    NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;

    g_object_get (self->instance, "loader", &loader, "loader-version",
                  &loader_version, NULL);

    if (loader != NUVASHALAUNCHER_LOADER_VANILLA &&
        loader != NUVASHALAUNCHER_LOADER_CUSTOM)
      {
        /* An instance that names a loader this build does not install, or
           that has no loader version, is a broken instance rather than a
           game to run: saying so is better than running the wrong thing. */
        if (!nuvashalauncher_loader_is_supported (loader))
          launcher_failed (self, _("Could not install this mod loader. Choose another version or check the logs."));
        else if (loader_version == NULL || *loader_version == '\0')
          launcher_failed (self, _("Your instance settings are invalid. Check the selected version and JVM arguments."));
        else
          resolve_with_a_loader (self, manifest, loader, loader_version);

        return;
      }
  }

  {
    NuvashaLauncherTaskScope *loading = nuvashalauncher_version_load_async (
      manifest, self->version, on_vanilla_only_loaded,
      launcher_gen_call_new (self));

    nuvashalauncher_task_scope_follow_cancellable (loading,
                                                   self->preparation.cancellable);
    nuvashalauncher_task_scope_unref_when_done (loading);
  }
}
