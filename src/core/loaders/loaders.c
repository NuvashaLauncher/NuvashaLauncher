#define _GNU_SOURCE

/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "loaders.h"
#include "app/errors.h"
#include "loaders-private.h"
#include "util/task.h"
#include "util/fs.h"
#include "util/json.h"

#include "download/download.h"
#include "download/downloads.h"
#include "minecraft/minecraft-resolve.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

GQuark
nuvashalauncher_loaders_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-loaders-error");
}

void
install_file_free (gpointer data)
{
  InstallFile *file = data;

  g_free (file->url);
  g_free (file->entry);
  g_free (file->path);
  g_free (file->sha1);
  g_free (file);
}


static void
install_request_free (gpointer data)
{
  InstallRequest *request = data;

  g_clear_object (&request->task);
  g_clear_pointer (&request->scope, nuvashalauncher_task_scope_unref);
  g_clear_pointer (&request->profile_libraries, g_hash_table_unref);
  g_clear_object (&request->profile);
  g_clear_object (&request->description);
  g_clear_object (&request->game_document);
  g_clear_pointer (&request->processors, g_ptr_array_unref);
  g_clear_pointer (&request->pending, g_ptr_array_unref);
  g_clear_pointer (&request->processor_args, g_ptr_array_unref);
  g_clear_pointer (&request->variables, g_hash_table_unref);
  g_free (request->data_dir);
  g_free (request->game_version);
  g_free (request->loader_version);
  g_free (request->java);
  g_free (request->root);
  g_free (request->libraries_dir);
  g_free (request->installer);
  g_free (request->client_jar);
  g_free (request->patched_jar);
  g_free (request->main_class);
  g_free (request);
}

/* Ends the install. Consumes @error, which may be NULL.
 *
 * The answer is deferred: the constructor itself can find out that a
 * loader publishes no installer, and the callback must not run before the
 * caller has been handed the handle it is meant to release. */
static void
install_finished (InstallRequest *request, GError *error)
{
  if (error != NULL)
    {
      nuvashalauncher_task_scope_return_error_deferred (request->scope, error);
    }
  else
    {
      NuvashaLauncherLoaderInstall *install = g_new0 (NuvashaLauncherLoaderInstall, 1);

      install->description = g_object_ref (request->description);
      install->client_jar = g_strdup (request->stage == STAGE_LEGACY_ARTIFACT
                                        ? request->client_jar : request->patched_jar);

      nuvashalauncher_task_scope_return_pointer_deferred (
        request->scope, install, (GDestroyNotify) nuvashalauncher_loader_install_free);
    }

  install_request_free (request);
}

void
report_progress (InstallRequest *request)
{
  if (request->progress == NULL)
    return;

  request->progress ("installing the loader", request->done,
                     request->done + request->pending->len,
                     request->progress_data);
}

void
install_failed (InstallRequest *request, GError *error)
{
  install_finished (request, error);
}

/* ---------------------------------------------------------- *
 * The steps of an install
 * ---------------------------------------------------------- */

static void stage_profile (InstallRequest *request);

static void
stage_installer (InstallRequest *request)
{
  const char *maven = NULL;
  const char *coordinate = NULL;
  g_autofree char *url = NULL;
  g_autofree char *file = NULL;

  request->stage = STAGE_INSTALLER;

  {
    GStatBuf info;

    if (g_lstat (request->installer, &info) == 0 && S_ISREG (info.st_mode))
      {
        int fd = open (request->installer, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0)
          {
            close (fd);
            stage_profile (request);
            return;
          }
      }
  }

  maven = loader_maven (request->loader, &coordinate);
  if (nuvashalauncher_loader_is_neoforge_1201 (request->loader, request->game_version))
    coordinate = "net/neoforged/forge";

  if (maven == NULL || coordinate == NULL)
    {
      install_failed (request,
                      g_error_new (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_UNSUPPORTED,
                                   "nuvashalauncher does not install %s",
                                   nuvashalauncher_loader_display_name (request->loader)));
      return;
    }

  /* Every loader publishes its installer under the name of its own
     artifact: neoforge-<version>-installer.jar, forge-… . */
  {
    g_autofree char *artifact_base = g_path_get_basename (coordinate);

    file = g_strdup_printf ("%s-%s-installer.jar", artifact_base,
                            request->loader_version);
  }
  url = g_strdup_printf ("%s/%s/%s/%s", maven, coordinate,
                         request->loader_version, file);

  queue_file (request, FILE_FETCH, url, NULL, request->installer, NULL, FALSE);
  drain_pending (request);
}

/* TRUE when the coordinate @name is a tool one of the processors runs
 * with. Those are what installs the loader, not what runs the game with
 * it, so they are kept off the class path of the game. */
static gboolean
is_a_processor_tool (GPtrArray *processors, const char *name)
{
  for (guint i = 0; i < processors->len; i++)
    {
      JsonObject *processor =
        json_node_get_object (g_ptr_array_index (processors, i));
      JsonNode *node = json_object_get_member (processor, "jar");

      if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
          json_node_get_value_type (node) == G_TYPE_STRING &&
          g_str_equal (json_node_get_string (node), name))
        return TRUE;

      node = json_object_get_member (processor, "classpath");

      if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
        continue;

      {
        JsonArray *array = json_node_get_array (node);

        for (guint j = 0; j < json_array_get_length (array); j++)
          {
            JsonNode *entry = json_array_get_element (array, j);

            if (JSON_NODE_HOLDS_VALUE (entry) &&
                json_node_get_value_type (entry) == G_TYPE_STRING &&
                g_str_equal (json_node_get_string (entry), name))
              return TRUE;
          }
      }
    }

  return FALSE;
}

/* The document of the loader, with the libraries of its own install
 * profile added to it.
 *
 * Those are the jars the loader runs the game with and the document does
 * not name: the loader itself is one of them, and it is the jar FML looks
 * for when it checks that a NeoForge installation is whole. The ones the
 * document already names are left as they are, and the tools of the
 * processors are left out, because they install the loader rather than
 * run the game with it. */
static NuvashaLauncherVersionDescription *
document_with_install_libraries (NuvashaLauncherLoader loader,
                                 const char *loader_version,
                                 JsonObject *profile_obj,
                                 GPtrArray *processors,
                                 const char *json,
                                 gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) document = NULL;
  JsonNode *root = NULL;
  JsonObject *object = NULL;
  JsonNode *libraries = NULL;
  JsonArray *array = NULL;
  JsonNode *installed = NULL;

  parser = json_parser_new ();

  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;

  root = json_parser_get_root (parser);

  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                   "the version document of %s %s is not a document nuvashalauncher can "
                   "read", nuvashalauncher_loader_display_name (loader),
                   loader_version);
      return NULL;
    }

  object = json_node_get_object (root);
  libraries = json_object_get_member (object, "libraries");

  /* A document with no libraries at all still gets a list to add them
     to. */
  if (libraries == NULL || !JSON_NODE_HOLDS_ARRAY (libraries))
    {
      JsonNode *empty = json_node_new (JSON_NODE_ARRAY);

      json_node_take_array (empty, json_array_new ());
      json_object_set_member (object, "libraries", empty);
      libraries = empty;
    }

  array = json_node_get_array (libraries);
  installed = json_object_get_member (profile_obj, "libraries");

  if (loader == NUVASHALAUNCHER_LOADER_NEOFORGE &&
      installed != NULL && JSON_NODE_HOLDS_ARRAY (installed))
    {
      JsonArray *installed_array = json_node_get_array (installed);

      for (guint i = 0; i < json_array_get_length (installed_array); i++)
        {
          JsonNode *entry = json_array_get_element (installed_array, i);
          JsonNode *name = NULL;
          gboolean known = FALSE;

          if (!JSON_NODE_HOLDS_OBJECT (entry))
            continue;

          name = json_object_get_member (json_node_get_object (entry), "name");

          if (name == NULL || !JSON_NODE_HOLDS_VALUE (name) ||
              json_node_get_value_type (name) != G_TYPE_STRING)
            continue;

          for (guint j = 0; j < json_array_get_length (array); j++)
            {
              JsonNode *known_entry = json_array_get_element (array, j);
              JsonNode *known_name = NULL;

              if (!JSON_NODE_HOLDS_OBJECT (known_entry))
                continue;

              known_name = json_object_get_member (
                json_node_get_object (known_entry), "name");

              if (known_name != NULL && JSON_NODE_HOLDS_VALUE (known_name) &&
                  json_node_get_value_type (known_name) == G_TYPE_STRING &&
                  g_str_equal (json_node_get_string (known_name),
                               json_node_get_string (name)))
                known = TRUE;
            }

          if (known ||
              !g_str_has_suffix (json_node_get_string (name), ":universal") ||
              is_a_processor_tool (processors, json_node_get_string (name)))
            continue;

          json_array_add_element (array, json_node_copy (entry));
        }
    }

  /* What the added libraries publish as a maven address rather than as a
     download becomes the download it means, which is the same work the
     profiles of the other loaders need. */
  if (!give_libraries_their_downloads (root, error))
    return NULL;

  document = nuvashalauncher_version_description_new_from_node (root, error);

  return g_steal_pointer (&document);
}

typedef struct
{
  InstallRequest *request;
  NuvashaLauncherLoader loader;
  char *loader_version;
  char *installer;
  char *embedded_entry;
  char *embedded_path;
  char *embedded_sha1;

  JsonParser *profile;
  GPtrArray *processors;
  NuvashaLauncherVersionDescription *description;
} ProfileLoadWork;

static void
profile_load_work_free (ProfileLoadWork *work)
{
  if (work == NULL)
    return;
  g_free (work->loader_version);
  g_free (work->installer);
  g_free (work->embedded_entry);
  g_free (work->embedded_path);
  g_free (work->embedded_sha1);
  g_clear_object (&work->profile);
  g_clear_pointer (&work->processors, g_ptr_array_unref);
  g_clear_object (&work->description);
  g_free (work);
}

static void
inherit_legacy_native_downloads (JsonNode *document, GPtrArray *vanilla_libraries)
{
  JsonNode *node = json_object_get_member (json_node_get_object (document), "libraries");
  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node) || vanilla_libraries == NULL)
    return;

  JsonArray *libraries = json_node_get_array (node);
  for (guint i = json_array_get_length (libraries); i > 0; i--)
    {
      JsonNode *entry = json_array_get_element (libraries, i - 1);
      if (!JSON_NODE_HOLDS_OBJECT (entry))
        continue;

      JsonObject *library = json_node_get_object (entry);
      if (!json_object_has_member (library, "natives") ||
          json_object_has_member (library, "url") ||
          json_object_has_member (library, "downloads"))
        continue;

      g_autofree char *name = nuvashalauncher_json_string (entry, "name");
      for (guint j = 0; name != NULL && j < vanilla_libraries->len; j++)
        {
          NuvashaLauncherLibrary *vanilla = g_ptr_array_index (vanilla_libraries, j);
          if (vanilla->classifiers != NULL && g_strcmp0 (name, vanilla->name) == 0)
            {
              /* Vanilla already supplies the classified JARs and their hashes. */
              json_array_remove_element (libraries, i - 1);
              break;
            }
        }
    }
}

static gboolean
legacy_forge_invalid (const char *loader_version, GError **error)
{
  g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
               NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
               "unsupported legacy Forge profile for %s", loader_version);
  return FALSE;
}

static gboolean
load_legacy_forge (ProfileLoadWork *work, JsonNode *profile, GError **error)
{
  JsonObject *object = json_node_get_object (profile);
  JsonNode *install = json_object_get_member (object, "install");
  JsonNode *document = json_object_get_member (object, "versionInfo");
  g_autoptr (JsonParser) version_parser = NULL;
  g_autofree char *coordinate = NULL;
  g_autofree char *entry = NULL;
  g_autofree char *game = NULL;
  g_autofree char *main_class = NULL;
  g_autofree char *parent_version = NULL;

  if (install != NULL && JSON_NODE_HOLDS_OBJECT (install) &&
      document != NULL && JSON_NODE_HOLDS_OBJECT (document))
    {
      coordinate = nuvashalauncher_json_string (install, "path");
      entry = nuvashalauncher_json_string (install, "filePath");
      game = nuvashalauncher_json_string (install, "minecraft");
      if (g_strcmp0 (game, work->request->game_version) != 0)
        return legacy_forge_invalid (work->loader_version, error);
    }
  else
    {
      JsonNode *spec = json_object_get_member (object, "spec");
      g_autofree char *version_path = nuvashalauncher_json_string (profile, "json");
      const char *path = version_path != NULL ? version_path : "version.json";
      while (*path == '/')
        path++;

      if (spec == NULL || !JSON_NODE_HOLDS_VALUE (spec) ||
          json_node_get_value_type (spec) != G_TYPE_INT64 ||
          json_node_get_int (spec) != 0 ||
          !nuvashalauncher_resolve_entry_name_is_safe (path))
        return legacy_forge_invalid (work->loader_version, error);

      coordinate = nuvashalauncher_json_string (profile, "path");
      g_autofree char *relative = coordinate != NULL
        ? nuvashalauncher_resolve_maven_path (coordinate) : NULL;
      if (relative == NULL)
        return legacy_forge_invalid (work->loader_version, error);
      entry = g_strconcat ("maven/", relative, NULL);

      g_autoptr (GBytes) bytes =
        nuvashalauncher_loader_read_zip_entry (work->installer, path, error);
      if (bytes == NULL)
        return FALSE;
      version_parser = json_parser_new ();
      if (!json_parser_load_from_data (version_parser, g_bytes_get_data (bytes, NULL),
                                       (gssize) g_bytes_get_size (bytes), error))
        return FALSE;
      document = json_parser_get_root (version_parser);
    }

  if (document == NULL || !JSON_NODE_HOLDS_OBJECT (document) ||
      coordinate == NULL || entry == NULL ||
      !nuvashalauncher_resolve_entry_name_is_safe (entry))
    return legacy_forge_invalid (work->loader_version, error);

  main_class = nuvashalauncher_json_string (document, "mainClass");
  parent_version = nuvashalauncher_json_string (document, "inheritsFrom");
  if (g_strcmp0 (main_class, "net.minecraft.launchwrapper.Launch") != 0 ||
      (parent_version != NULL &&
       g_strcmp0 (parent_version, work->request->game_version) != 0))
    return legacy_forge_invalid (work->loader_version, error);

  inherit_legacy_native_downloads (document, work->request->game_document->libraries);
  if (!give_libraries_their_downloads (document, error))
    return FALSE;
  work->description = nuvashalauncher_version_description_new_from_node (document, error);
  if (work->description == NULL)
    return FALSE;

  /* Current Java 8 disables the SHA-1 JAR signature used by this Mojang
   * client. The installer has already checked the original JAR's hash. */
  const NuvashaLauncherDownloadInfo *client = work->request->game_document->client;
  if (g_str_equal (work->request->game_version, "1.6.4") && client != NULL &&
      g_strcmp0 (client->sha1, "1703704407101cf72bd88e68579e3696ce733ecd") == 0)
    {
      NuvashaLauncherArgument *argument = g_new0 (NuvashaLauncherArgument, 1);
      argument->values = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (argument->values, g_strdup ("-Dfml.ignoreInvalidMinecraftCertificates=true"));
      g_ptr_array_add (work->description->jvm_arguments, argument);
    }

  for (guint i = 0; i < work->description->libraries->len; i++)
    {
      NuvashaLauncherLibrary *library = g_ptr_array_index (work->description->libraries, i);
      if (g_strcmp0 (library->name, coordinate) != 0 || library->artifact == NULL)
        continue;

      g_autofree char *relative = nuvashalauncher_resolve_maven_path (coordinate);
      if (relative == NULL || g_strcmp0 (library->artifact->path, relative) != 0)
        return legacy_forge_invalid (work->loader_version, error);
      work->embedded_path = artifact_path (work->request, coordinate);
      if (work->embedded_path == NULL)
        return legacy_forge_invalid (work->loader_version, error);
      work->embedded_entry = g_steal_pointer (&entry);
      work->embedded_sha1 = g_strdup (library->artifact->sha1);
      g_clear_pointer (&library->artifact->url, g_free);
      return TRUE;
    }

  return legacy_forge_invalid (work->loader_version, error);
}

static void
stage_profile_thread (GTask        *task,
                      gpointer      source_object G_GNUC_UNUSED,
                      gpointer      task_data,
                      GCancellable *cancellable)
{
  ProfileLoadWork *work = task_data;
  g_autoptr (GBytes) profile_bytes = NULL;
  g_autoptr (GBytes) document_bytes = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  const char *json_entry = "version.json";
  JsonNode *node = NULL;
  JsonObject *profile_obj = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  profile_bytes = nuvashalauncher_loader_read_zip_entry (
    work->installer, "install_profile.json", &error);
  if (profile_bytes == NULL)
    {
      /* Remove a corrupt or truncated cached installer so a retry re-downloads it. */
      if (!nuvashalauncher_error_is_cancelled (error))
        g_unlink (work->installer);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser,
                                   g_bytes_get_data (profile_bytes, NULL),
                                   (gssize) g_bytes_get_size (profile_bytes),
                                   &error))
    {
      g_unlink (work->installer);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  node = json_parser_get_root (parser);
  if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
    {
      /* A non-object profile cannot be used on retry either. */
      g_unlink (work->installer);
      g_task_return_new_error (task,
                               NUVASHALAUNCHER_LOADERS_ERROR,
                               NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                               "the install profile of %s %s is not a "
                               "document nuvashalauncher can read",
                               nuvashalauncher_loader_display_name (work->loader),
                               work->loader_version);
      return;
    }

  profile_obj = json_node_get_object (node);
  work->processors = g_ptr_array_new ();

  node = json_object_get_member (profile_obj, "processors");
  if (node != NULL && JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *array = json_node_get_array (node);

      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonNode *element = json_array_get_element (array, i);
          JsonNode *sides = NULL;
          gboolean wanted = TRUE;

          if (!JSON_NODE_HOLDS_OBJECT (element))
            continue;

          sides = json_object_get_member (json_node_get_object (element),
                                          "sides");
          if (sides != NULL && JSON_NODE_HOLDS_ARRAY (sides))
            {
              JsonArray *side_array = json_node_get_array (sides);
              wanted = FALSE;
              for (guint j = 0; j < json_array_get_length (side_array); j++)
                {
                  JsonNode *side = json_array_get_element (side_array, j);
                  if (JSON_NODE_HOLDS_VALUE (side) &&
                      json_node_get_value_type (side) == G_TYPE_STRING &&
                      g_str_equal (json_node_get_string (side), "client"))
                    wanted = TRUE;
                }
            }

          if (wanted)
            g_ptr_array_add (work->processors, element);
        }
    }

  if (work->loader == NUVASHALAUNCHER_LOADER_FORGE && work->processors->len == 0)
    {
      if (load_legacy_forge (work, json_parser_get_root (parser), &error))
        {
          work->profile = g_steal_pointer (&parser);
          g_task_return_boolean (task, TRUE);
        }
      else
        g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  if (work->processors->len == 0)
    {
      g_task_return_new_error (task,
                               NUVASHALAUNCHER_LOADERS_ERROR,
                               NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
                               "the install profile of %s %s runs no "
                               "processor for the client, which is not a "
                               "shape nuvashalauncher knows how to install",
                               nuvashalauncher_loader_display_name (work->loader),
                               work->loader_version);
      return;
    }

  node = json_object_get_member (profile_obj, "json");
  if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_STRING)
    json_entry = json_node_get_string (node);

  while (*json_entry == '/')
    json_entry++;

  document_bytes = nuvashalauncher_loader_read_zip_entry (
    work->installer, json_entry, &error);
  if (document_bytes == NULL)
    {
      if (!nuvashalauncher_error_is_cancelled (error))
        g_unlink (work->installer);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  work->description = document_with_install_libraries (
    work->loader, work->loader_version, profile_obj, work->processors,
    g_bytes_get_data (document_bytes, NULL),
    (gssize) g_bytes_get_size (document_bytes), &error);
  if (work->description == NULL)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  work->profile = g_steal_pointer (&parser);
  g_task_return_boolean (task, TRUE);
}

static void
stage_profile_ready (GObject      *source G_GNUC_UNUSED,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  ProfileLoadWork *work = user_data;
  InstallRequest *request = work->request;
  g_autoptr (GError) error = NULL;

  if (!g_task_propagate_boolean (G_TASK (result), &error))
    {
      profile_load_work_free (work);
      install_failed (request, g_steal_pointer (&error));
      return;
    }

  request->profile = g_steal_pointer (&work->profile);
  request->processors = g_steal_pointer (&work->processors);
  request->description = g_steal_pointer (&work->description);

  if (work->embedded_path != NULL)
    {
      request->stage = STAGE_LEGACY_ARTIFACT;
      queue_file (request, FILE_UNPACK, NULL, work->embedded_entry,
                  work->embedded_path, work->embedded_sha1, FALSE);
      profile_load_work_free (work);
      drain_pending (request);
      return;
    }

  profile_load_work_free (work);
  install_step_done (request);
}

/* The install profile out of the installer jar, and the document the
 * loader runs the game with, which is in the same jar. */
static void
stage_profile (InstallRequest *request)
{
  ProfileLoadWork *work = g_new0 (ProfileLoadWork, 1);
  g_autoptr (GTask) worker = NULL;

  request->stage = STAGE_PROFILE;
  work->request = request;
  work->loader = request->loader;
  work->loader_version = g_strdup (request->loader_version);
  work->installer = g_strdup (request->installer);

  worker = g_task_new (NULL, g_task_get_cancellable (request->task),
                       stage_profile_ready, work);
  g_task_set_task_data (worker, work, NULL);
  g_task_run_in_thread (worker, stage_profile_thread);
}

typedef struct
{
  InstallRequest *request;
  NuvashaLauncherLoader loader;
  char *loader_version;
  char *patched_jar;
} InstallDoneWork;

static void
install_done_work_free (InstallDoneWork *work)
{
  if (work == NULL)
    return;
  g_free (work->loader_version);
  g_free (work->patched_jar);
  g_free (work);
}

static void
install_done_thread (GTask        *task,
                     gpointer      source_object G_GNUC_UNUSED,
                     gpointer      task_data,
                     GCancellable *cancellable)
{
  InstallDoneWork *work = task_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *dists = NULL;

  if (g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                               "cancelled");
      return;
    }

  if (work->patched_jar == NULL ||
      !g_file_test (work->patched_jar, G_FILE_TEST_IS_REGULAR))
    {
      g_task_return_new_error (
        task, NUVASHALAUNCHER_LOADERS_ERROR,
        NUVASHALAUNCHER_LOADERS_ERROR_GENERATION,
        "the processors of %s %s did not leave a patched client jar behind, "
        "which is not a shape nuvashalauncher knows how to install",
        nuvashalauncher_loader_display_name (work->loader),
        work->loader_version);
      return;
    }

  dists = nuvashalauncher_loader_jar_manifest_attribute (
    work->patched_jar, "Minecraft-Dists");
  if (dists == NULL)
    dists = nuvashalauncher_loader_jar_manifest_attribute (
      work->patched_jar, "Minecraft-Dist");

  if (dists == NULL)
    {
      g_autofree char *orig_bytes = NULL;
      gsize orig_len = 0;
      g_autofree char *orig_sha1 = NULL;
      if (g_file_get_contents (work->patched_jar, &orig_bytes, &orig_len, NULL))
        orig_sha1 = g_compute_checksum_for_data (G_CHECKSUM_SHA1,
                                                 (const guchar *) orig_bytes,
                                                 orig_len);

      if (!nuvashalauncher_loader_write_jar_manifest_attribute (
            work->patched_jar, "Minecraft-Dists", "client", &error))
        {
          g_task_return_error (task, g_steal_pointer (&error));
          return;
        }

      if (orig_sha1 != NULL)
        {
          g_autofree char *new_bytes = NULL;
          gsize new_len = 0;
          if (g_file_get_contents (work->patched_jar, &new_bytes, &new_len, NULL))
            {
              g_autofree char *new_sha1 =
                g_compute_checksum_for_data (G_CHECKSUM_SHA1,
                                             (const guchar *) new_bytes,
                                             new_len);
              g_autofree char *stamp_path =
                g_strconcat (work->patched_jar, ".nuvasha-manifest-sha1", NULL);
              g_autofree char *stamp =
                g_strdup_printf ("%s %s\n", orig_sha1, new_sha1);
              nuvashalauncher_fs_replace_contents (stamp_path, stamp,
                                                   (gssize) strlen (stamp), 0644, NULL);
            }
        }
    }

  g_task_return_boolean (task, TRUE);
}

static void
install_done_ready (GObject      *source G_GNUC_UNUSED,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  InstallDoneWork *work = user_data;
  InstallRequest *request = work->request;
  g_autoptr (GError) error = NULL;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), &error);

  install_done_work_free (work);
  if (!ok)
    install_failed (request, g_steal_pointer (&error));
  else
    install_finished (request, NULL);
}

/* The patched client jar is what the game starts from, and the loader of
 * the game reads one thing out of it before it loads anything: which
 * distribution it is. What the processors of this generation of the
 * loader leave out is that one line of manifest, and without it the game
 * answers that the installation is corrupted and stops there. */
static void
install_done (InstallRequest *request)
{
  InstallDoneWork *work = g_new0 (InstallDoneWork, 1);
  g_autoptr (GTask) worker = NULL;

  work->request = request;
  work->loader = request->loader;
  work->loader_version = g_strdup (request->loader_version);
  work->patched_jar = g_strdup (request->patched_jar);

  worker = g_task_new (NULL, g_task_get_cancellable (request->task),
                       install_done_ready, work);
  g_task_set_task_data (worker, work, NULL);
  g_task_run_in_thread (worker, install_done_thread);
}

void
install_step_done (InstallRequest *request)
{
  switch (request->stage)
    {
    case STAGE_CLIENT_JAR:
      stage_installer (request);
      break;

    case STAGE_INSTALLER:
      stage_profile (request);
      break;

    case STAGE_PROFILE:
      request->index = 0;
      stage_processor (request);
      break;

    case STAGE_VARIABLES:
      stage_run (request);
      break;

    case STAGE_RUN:
      /* One processor has run: the next one, or the document. */
      request->index++;

      if (request->index < request->processors->len)
        stage_processor (request);
      else
        install_done (request);
      break;

    case STAGE_LEGACY_ARTIFACT:
      install_finished (request, NULL);
      break;

    }
}

/* Version strings become directory and file names, so they must be a single
 * plain path segment. */
static gboolean
version_is_path_segment (const char *version)
{
  if (version == NULL || *version == '\0' || g_str_equal (version, ".") ||
      g_str_equal (version, ".."))
    return FALSE;

  for (const char *p = version; *p != '\0'; p++)
    if (*p == '/' || *p == '\\' || (guchar) *p < 0x20)
      return FALSE;

  return TRUE;
}

NuvashaLauncherTaskScope *
nuvashalauncher_loaders_install_async (NuvashaLauncherLoader              loader,
                           const char            *game_version,
                           const char            *loader_version,
                           NuvashaLauncherVersionDescription *game_document,
                           const char            *java_executable,
                           const char            *data_dir,
                           NuvashaLauncherLoadersProgressFunc  progress,
                           gpointer                progress_data,
                           GAsyncReadyCallback     callback,
                           gpointer                user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  InstallRequest *request = NULL;
  g_autofree char *versions_dir = NULL;
  g_autofree char *jar_name = NULL;

  g_return_val_if_fail (game_version != NULL, NULL);
  g_return_val_if_fail (loader_version != NULL, NULL);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_VERSION_DESCRIPTION (game_document), NULL);
  g_return_val_if_fail (java_executable != NULL, NULL);

  if (!version_is_path_segment (game_version) ||
      !version_is_path_segment (loader_version))
    {
      nuvashalauncher_task_scope_return_error_deferred (
        scope,
        g_error_new_literal (NUVASHALAUNCHER_LOADERS_ERROR,
                             NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                             "a version is not usable as a file name"));
      return g_steal_pointer (&scope);
    }

  request = g_new0 (InstallRequest, 1);

  request->task = g_object_ref (nuvashalauncher_task_scope_task (scope));
  request->scope = nuvashalauncher_task_scope_ref (scope);
  request->loader = loader;
  request->game_version = g_strdup (game_version);
  request->game_document = g_object_ref (game_document);
  /* Modpack manifests (such as .mrpack) record Forge versions without the
     "<mc>-" prefix, while Forge's Maven repository requires "<mc>-<forge>". */
  if (loader == NUVASHALAUNCHER_LOADER_FORGE)
    {
      g_autofree char *prefix = g_strconcat (game_version, "-", NULL);

      if (!g_str_has_prefix (loader_version, prefix))
        request->loader_version = g_strconcat (prefix, loader_version, NULL);
    }
  if (request->loader_version == NULL)
    request->loader_version = g_strdup (loader_version);
  request->java = g_strdup (java_executable);
  request->pending = g_ptr_array_new_with_free_func (install_file_free);
  request->progress = progress;
  request->progress_data = progress_data;

  g_task_set_check_cancellable (request->task, FALSE);

  if (!nuvashalauncher_loader_publishes_an_installer (loader))
    {
      install_failed (request,
                      g_error_new (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_UNSUPPORTED,
                                   "%s publishes no installer to run",
                                   nuvashalauncher_loader_display_name (loader)));
      return g_steal_pointer (&scope);
    }

  if (data_dir != NULL)
    request->data_dir = g_strdup (data_dir);
  else
    request->data_dir = g_build_filename (g_get_user_data_dir (), "nuvashalauncher", NULL);

  /* Every loader version is installed in a directory of its own, with the
     artifacts of its profile in a maven beside it, so that the games and
     the installers share nothing and an unused version can be thrown away
     whole. */
  request->root = g_build_filename (request->data_dir, NUVASHALAUNCHER_LOADERS_SUBDIR,
                                    nuvashalauncher_loader_to_string (loader),
                                    request->loader_version, NULL);

  /* The artifacts of a profile go into the library directory of the games,
     which is where the document of the loader names them: the patched
     client jar among them, by its own coordinates. */
  request->libraries_dir = g_build_filename (request->data_dir, "libraries",
                                             NULL);

  jar_name = g_strdup_printf ("%s-%s-installer.jar",
                              nuvashalauncher_loader_to_string (loader),
                              request->loader_version);
  request->installer = g_build_filename (request->root, jar_name, NULL);

  /* The client jar of the game version is what the processors patch, and
     the install fetches that one file of the game itself: the resolve
     module is never asked for the game of a loader, only for the loader
     document over it. */
  if (game_document->client == NULL || game_document->client->url == NULL)
    {
      install_failed (request,
                      g_error_new (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                                   "Minecraft %s has no client jar to patch",
                                   game_version));
      return g_steal_pointer (&scope);
    }

  versions_dir = g_build_filename (request->data_dir, "versions",
                                   game_version, NULL);
  g_free (jar_name);
  jar_name = g_strdup_printf ("%s.jar", game_version);
  request->client_jar = g_build_filename (versions_dir, jar_name, NULL);

  request->stage = STAGE_CLIENT_JAR;

  queue_file (request, FILE_FETCH, game_document->client->url, NULL,
              request->client_jar, game_document->client->sha1, FALSE);
  drain_pending (request);

  return g_steal_pointer (&scope);
}

NuvashaLauncherLoaderInstall *
nuvashalauncher_loaders_install_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}
