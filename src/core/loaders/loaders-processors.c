/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Loader processor variables, classpaths, and execution. */
#define _POSIX_C_SOURCE 200809L

#include "loaders-private.h"
#include "download/download.h"
#include "download/downloads.h"
#include "util/fs.h"
#include "minecraft/minecraft-resolve.h"
#include "util/task-private.h"
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Return the final lines of processor output for error reporting. */
static char *
what_a_processor_said (const char *output, guint count)
{
  g_auto (GStrv) lines = NULL;
  g_autoptr (GString) kept = NULL;
  guint saying = 0;

  if (output == NULL || *output == '\0')
    return NULL;

  lines = g_strsplit (output, "\n", -1);

  for (guint i = 0; lines[i] != NULL; i++)
    {
      if (*g_strstrip (lines[i]) != '\0')
        saying++;
    }

  if (saying == 0)
    return NULL;

  /* The last @count lines that say something: an error of a tool is in
     the last of them, not in the first. */
  kept = g_string_new (NULL);
  saying -= MIN (saying, count);

  for (guint i = 0; lines[i] != NULL; i++)
    {
      const char *line = g_strstrip (lines[i]);

      if (*line == '\0')
        continue;

      if (saying > 0)
        {
          saying--;
          continue;
        }

      if (kept->len > 0)
        g_string_append_c (kept, '\n');

      g_string_append (kept, line);
    }

  return g_strdup (kept->str);
}

#define PROCESSOR_OUTPUT_TAIL_BYTES (64 * 1024)

static void
read_processor_output (GTask *task,
                       gpointer source,
                       gpointer task_data G_GNUC_UNUSED,
                       GCancellable *cancellable)
{
  GSubprocess *process = G_SUBPROCESS (source);
  GInputStream *stream = g_subprocess_get_stdout_pipe (process);
  g_autoptr (GString) tail = g_string_sized_new (PROCESSOR_OUTPUT_TAIL_BYTES);
  g_autoptr (GError) error = NULL;
  char buffer[8192];
  gssize bytes;

  while ((bytes = g_input_stream_read (stream, buffer, sizeof buffer, cancellable, &error)) > 0)
    {
      gsize discard = tail->len + (gsize) bytes;
      if (discard > PROCESSOR_OUTPUT_TAIL_BYTES)
        g_string_erase (tail, 0, (gssize) (discard - PROCESSOR_OUTPUT_TAIL_BYTES));
      g_string_append_len (tail, buffer, bytes);
    }

  if (bytes < 0 || !g_subprocess_wait (process, cancellable, &error))
    {
      g_subprocess_force_exit (process);
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }

  g_task_return_pointer (task, g_utf8_make_valid (tail->str, (gssize) tail->len), g_free);
}

static void
processor_finished (GObject *source, GAsyncResult *result,
                    gpointer user_data)
{
  InstallRequest *request = user_data;
  GSubprocess *process = G_SUBPROCESS (source);
  g_autoptr (GError) error = NULL;
  g_autofree char *output = NULL;
  g_autofree char *said = NULL;

  output = g_task_propagate_pointer (G_TASK (result), &error);
  if (output == NULL)
    {
      g_subprocess_force_exit (process);
      install_failed (request, g_steal_pointer (&error));
      return;
    }

  if (g_subprocess_get_successful (process))
    {
      report_progress (request);
      install_step_done (request);
      return;
    }

  /* Processor output provides details not present in the exit status. */
  said = what_a_processor_said (output, 12);

  if (g_subprocess_get_if_exited (process))
    g_set_error (&error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                 "the processor that patches the game for %s %s failed with "
                 "status %d%s%s", nuvashalauncher_loader_display_name (request->loader),
                 request->loader_version, g_subprocess_get_exit_status (process),
                 said != NULL ? ": " : "", said != NULL ? said : "");
  else if (g_subprocess_get_if_signaled (process))
    g_set_error (&error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                 "the processor that patches the game for %s %s was terminated by "
                 "signal %d%s%s", nuvashalauncher_loader_display_name (request->loader),
                 request->loader_version, g_subprocess_get_term_sig (process),
                 said != NULL ? ": " : "", said != NULL ? said : "");
  else
    g_set_error (&error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                 "the processor that patches the game for %s %s failed%s%s",
                 nuvashalauncher_loader_display_name (request->loader),
                 request->loader_version,
                 said != NULL ? ": " : "", said != NULL ? said : "");

  install_failed (request, g_steal_pointer (&error));
}

/* The profile of the install, as the parser that read it keeps it. */
JsonObject *
install_profile (InstallRequest *request)
{
  JsonNode *root = NULL;

  if (request->profile == NULL)
    return NULL;

  root = json_parser_get_root (request->profile);

  if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
    return NULL;

  return json_node_get_object (root);
}

/* What the profile says about one name on the client side: either the
 * value is the same on every side, or each side names its own. */
static const char *
profile_data (InstallRequest *request, const char *name)
{
  JsonNode *data = NULL;
  JsonNode *entry = NULL;
  JsonObject *profile = install_profile (request);

  if (profile == NULL)
    return NULL;

  data = json_object_get_member (profile, "data");

  if (data == NULL || !JSON_NODE_HOLDS_OBJECT (data))
    return NULL;

  entry = json_object_get_member (json_node_get_object (data), name);

  if (entry == NULL)
    return NULL;

  if (JSON_NODE_HOLDS_VALUE (entry) &&
      json_node_get_value_type (entry) == G_TYPE_STRING)
    return json_node_get_string (entry);

  if (!JSON_NODE_HOLDS_OBJECT (entry))
    return NULL;

  entry = json_object_get_member (json_node_get_object (entry), "client");

  if (entry != NULL && JSON_NODE_HOLDS_VALUE (entry) &&
      json_node_get_value_type (entry) == G_TYPE_STRING)
    return json_node_get_string (entry);

  return NULL;
}

/* The names the installer gives to the files of an install itself: where
 * it is installed, the jar it was run from, the client jar its processors
 * patch, the side they run for and the version they are for. */
static const char *
installer_data (InstallRequest *request, const char *name)
{
  /* The root of an install is where its artifacts are, which is the
     directory the games keep their libraries in: that is where the
     documents of the loaders say to find them. */
  if (g_str_equal (name, "ROOT"))
    return request->data_dir;

  if (g_str_equal (name, "LIBRARY_DIR"))
    return request->libraries_dir;

  if (g_str_equal (name, "MINECRAFT_VERSION"))
    return request->game_version;

  if (g_str_equal (name, "INSTALLER"))
    return request->installer;

  if (g_str_equal (name, "MINECRAFT_JAR"))
    return request->client_jar;

  if (g_str_equal (name, "SIDE"))
    return "client";

  if (g_str_equal (name, "VERSION_NAME"))
    return request->game_version;

  if (g_str_equal (name, "CACHE_DIR"))
    return request->root;

  return NULL;
}

static char *
resolve_bracket_artifact (InstallRequest *request, const char *value,
                          gsize length, GError **error)
{
  g_autofree char *coordinate = g_strndup (value + 1, length - 2);
  g_autofree char *path = artifact_path (request, coordinate);

  if (path == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                   NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                   "\"%s\" is no path an artifact of %s can live at",
                   coordinate,
                   nuvashalauncher_loader_display_name (request->loader));
      return NULL;
    }

  queue_artifact (request, coordinate, TRUE);

  return g_steal_pointer (&path);
}

static gboolean
resolve_variable (InstallRequest *request, const char *name, GError **error)
{
  const char *value = NULL;
  gsize length = 0;

  if (g_hash_table_contains (request->variables, name))
    return TRUE;

  value = profile_data (request, name);

  if (value == NULL)
    {
      /* The names the installer itself gives are the paths it works on,
         not values of the profile: they are taken as they are. */
      value = installer_data (request, name);

      if (value == NULL)
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                       "the install profile of %s %s says nothing about "
                       "{%s}, which its processors ask for",
                       nuvashalauncher_loader_display_name (request->loader),
                       request->loader_version, name);
          return FALSE;
        }

      g_hash_table_insert (request->variables, g_strdup (name),
                           g_strdup (value));
      return TRUE;
    }

  length = strlen (value);

  /* An artifact of the maven of the loader, written as "[coordinate]". */
  if (length > 2 && value[0] == '[' && value[length - 1] == ']')
    {
      g_autofree char *path =
        resolve_bracket_artifact (request, value, length, error);

      if (path == NULL)
        return FALSE;

      if (g_str_equal (name, "PATCHED"))
        {
          g_free (request->patched_jar);
          request->patched_jar = g_strdup (path);
        }

      g_hash_table_insert (request->variables, g_strdup (name),
                           g_steal_pointer (&path));
      return TRUE;
    }

  /* A file inside the installer jar, written as a path in it. */
  if (value[0] == '/')
    {
      const char *entry = value;
      g_autofree char *path = NULL;

      while (*entry == '/')
        entry++;

      if (*entry == '\0' || strstr (entry, "..") != NULL ||
          !nuvashalauncher_resolve_entry_name_is_safe (entry))
        {
          g_set_error (error, NUVASHALAUNCHER_LOADERS_ERROR,
                       NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                       "the installer names an unsafe unpacked path \"%s\"",
                       value);
          return FALSE;
        }

      queue_unpacked (request, entry);
      path = g_build_filename (request->root, entry, NULL);

      g_hash_table_insert (request->variables, g_strdup (name),
                           g_steal_pointer (&path));
      return TRUE;
    }

  /* Single-quoted literal string in install_profile.json "data" (e.g. "'1.20.1'"). */
  if (length >= 2 && value[0] == '\'' && value[length - 1] == '\'')
    {
      g_hash_table_insert (request->variables, g_strdup (name),
                           g_strndup (value + 1, length - 2));
      return TRUE;
    }

  /* Anything else is a value the profile gives as it is: a mapping name, a
     version, a date. */
  g_hash_table_insert (request->variables, g_strdup (name), g_strdup (value));

  return TRUE;
}

/* One argument of a processor, with every "{NAME}" in it replaced by what
 * the name stands for. */
static char *
substitute_argument (InstallRequest *request, const char *argument,
                     GError **error)
{
  g_autoptr (GString) result = g_string_new (NULL);

  for (const char *p = argument; *p != '\0'; p++)
    {
      const char *end = NULL;
      const char *value = NULL;

      if (*p != '{')
        {
          g_string_append_c (result, *p);
          continue;
        }

      end = strchr (p, '}');

      /* A brace the profile did not open is a brace. */
      if (end == NULL)
        {
          g_string_append_c (result, *p);
          continue;
        }

      g_autofree char *name = g_strndup (p + 1, end - p - 1);

      if (!resolve_variable (request, name, error))
        return NULL;

      value = g_hash_table_lookup (request->variables, name);
      g_string_append (result, value != NULL ? value : name);

      p = end;
    }

  /* An argument written directly as "[coordinate]" resolves to the same
     artifact path as a data variable of that form. */
  if (result->len > 2 && result->str[0] == '[' &&
      result->str[result->len - 1] == ']')
    return resolve_bracket_artifact (request, result->str, result->len, error);

  return g_strdup (result->str);
}
static gboolean
resolve_processor_args (InstallRequest *request, JsonObject *processor,
                        GError **error)
{
  JsonNode *node = json_object_get_member (processor, "args");

  g_clear_pointer (&request->processor_args, g_ptr_array_unref);
  request->processor_args = g_ptr_array_new_with_free_func (g_free);

  if (node == NULL || !JSON_NODE_HOLDS_ARRAY (node))
    return TRUE;

  JsonArray *array = json_node_get_array (node);
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *element = json_array_get_element (array, i);
      g_autofree char *argument = NULL;

      if (!JSON_NODE_HOLDS_VALUE (element) ||
          json_node_get_value_type (element) != G_TYPE_STRING)
        continue;

      argument = substitute_argument (
        request, json_node_get_string (element), error);
      if (argument == NULL)
        return FALSE;

      g_ptr_array_add (request->processor_args, g_steal_pointer (&argument));
    }

  return TRUE;
}

  /* Resolve processor variables and required JARs before execution. */
void
stage_processor (InstallRequest *request)
{
  JsonNode *entry = NULL;
  JsonObject *processor = NULL;
  JsonNode *node = NULL;
  g_autoptr (GError) error = NULL;

  request->stage = STAGE_VARIABLES;

  if (request->index >= request->processors->len)
    {
      install_failed (request,
                      g_error_new (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                                   "the install of %s %s has no processor to "
                                   "run",
                                   nuvashalauncher_loader_display_name (request->loader),
                                   request->loader_version));
      return;
    }

  entry = g_ptr_array_index (request->processors, request->index);
  processor = json_node_get_object (entry);

  /* Each processor gets names of its own: two of them may well use the
     same name for different things. */
  g_clear_pointer (&request->variables, g_hash_table_unref);
  request->variables = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                              g_free);
  g_clear_pointer (&request->main_class, g_free);

  /* Resolve the files referenced by processor arguments. */
  if (!resolve_processor_args (request, processor, &error))
    {
      install_failed (request, g_steal_pointer (&error));
      return;
    }

  /* Then the jars it runs with: the tools of the processor, and the jar of
     the processor itself, which is where the class to run is read from. */
  node = json_object_get_member (processor, "classpath");

  if (node != NULL && JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *array = json_node_get_array (node);

      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonNode *element = json_array_get_element (array, i);

          if (JSON_NODE_HOLDS_VALUE (element) &&
              json_node_get_value_type (element) == G_TYPE_STRING)
            queue_artifact (request, json_node_get_string (element), FALSE);
        }
    }

  node = json_object_get_member (processor, "jar");

  if (node != NULL && JSON_NODE_HOLDS_VALUE (node) &&
      json_node_get_value_type (node) == G_TYPE_STRING)
    queue_artifact (request, json_node_get_string (node), FALSE);

  drain_pending (request);
}

typedef struct
{
  char *path;
  char *sha1;
} ProcessorOutput;

static void
processor_output_free (gpointer data)
{
  ProcessorOutput *output = data;

  if (output == NULL)
    return;
  g_free (output->path);
  g_free (output->sha1);
  g_free (output);
}

typedef struct
{
  InstallRequest *request;
  char *jar;
  char *tool;
  GPtrArray *outputs; /* ProcessorOutput * */
  gboolean up_to_date;
} ProcessorRunPrep;

static void
processor_run_prep_free (ProcessorRunPrep *prep)
{
  if (prep == NULL)
    return;
  g_free (prep->jar);
  g_free (prep->tool);
  g_clear_pointer (&prep->outputs, g_ptr_array_unref);
  g_free (prep);
}

static gboolean
file_matches_sha1 (const char *path, const char *expected_sha1)
{
  g_autoptr (GChecksum) checksum = NULL;
  struct stat st;
  guint8 buf[16384];
  int fd;

  if (path == NULL || expected_sha1 == NULL || *expected_sha1 == '\0')
    return FALSE;

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return FALSE;

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      close (fd);
      return FALSE;
    }

  checksum = g_checksum_new (G_CHECKSUM_SHA1);
  for (;;)
    {
      ssize_t n = read (fd, buf, sizeof (buf));
      if (n < 0)
        {
          close (fd);
          return FALSE;
        }
      if (n == 0)
        break;
      g_checksum_update (checksum, buf, (gsize) n);
    }
  close (fd);

  return g_ascii_strcasecmp (g_checksum_get_string (checksum), expected_sha1) == 0;
}

static void
processor_main_class_thread (GTask        *task,
                             gpointer      source_object G_GNUC_UNUSED,
                             gpointer      task_data,
                             GCancellable *cancellable)
{
  ProcessorRunPrep *prep = task_data;
  g_autoptr (GError) error = NULL;
  char *main_class = NULL;

  if (prep->outputs != NULL && prep->outputs->len > 0)
    {
      gboolean all_match = TRUE;

      for (guint i = 0; i < prep->outputs->len; i++)
        {
          ProcessorOutput *out = g_ptr_array_index (prep->outputs, i);

          if (g_cancellable_is_cancelled (cancellable))
            {
              g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                       "cancelled");
              return;
            }

          if (!file_matches_sha1 (out->path, out->sha1))
            {
              gboolean manifest_match = FALSE;
              g_autofree char *stamp_path =
                g_strconcat (out->path, ".nuvasha-manifest-sha1", NULL);
              g_autofree char *stamp = NULL;
              if (g_file_get_contents (stamp_path, &stamp, NULL, NULL))
                {
                  g_auto (GStrv) parts = g_strsplit_set (g_strstrip (stamp), " \t\r\n", 2);
                  if (parts[0] != NULL && parts[1] != NULL &&
                      g_ascii_strcasecmp (parts[0], out->sha1) == 0 &&
                      file_matches_sha1 (out->path, parts[1]))
                    manifest_match = TRUE;
                }
              if (!manifest_match)
                {
                  all_match = FALSE;
                  break;
                }
            }
        }

      if (all_match)
        {
          prep->up_to_date = TRUE;
          g_task_return_pointer (task, g_strdup (""), g_free);
          return;
        }
    }

  main_class = nuvashalauncher_loader_jar_main_class (prep->jar, &error);

  if (main_class == NULL)
    g_task_return_error (task, g_steal_pointer (&error));
  else
    g_task_return_pointer (task, main_class, g_free);
}

static void
processor_main_class_ready (GObject      *source G_GNUC_UNUSED,
                            GAsyncResult *result,
                            gpointer      user_data)
{
  ProcessorRunPrep *prep = user_data;
  InstallRequest *request = prep->request;
  JsonObject *processor =
    json_node_get_object (g_ptr_array_index (request->processors,
                                             request->index));
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) argv = NULL;
  g_autoptr (GString) classpath = NULL;
  JsonNode *node = NULL;

  request->main_class = g_task_propagate_pointer (G_TASK (result), &error);
  if (request->main_class == NULL)
    {
      processor_run_prep_free (prep);
      install_failed (request, g_steal_pointer (&error));
      return;
    }

  if (prep->up_to_date)
    {
      g_clear_pointer (&request->main_class, g_free);
      g_clear_pointer (&request->processor_args, g_ptr_array_unref);
      processor_run_prep_free (prep);
      report_progress (request);
      install_step_done (request);
      return;
    }

  /* The class path of a processor is the jar of the processor and the jars
     it runs with: NeoForge names its tool among them and Forge does not,
     and a tool that is not on its own class path has no class to run. */
  classpath = g_string_new (NULL);
  g_string_append (classpath, prep->jar);
  processor_run_prep_free (prep);

  node = json_object_get_member (processor, "classpath");

  if (node != NULL && JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *array = json_node_get_array (node);

      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonNode *element = json_array_get_element (array, i);
          g_autofree char *path = NULL;

          if (!JSON_NODE_HOLDS_VALUE (element) ||
              json_node_get_value_type (element) != G_TYPE_STRING)
            continue;

          path = artifact_path (request, json_node_get_string (element));

          if (path == NULL)
            continue;

          if (classpath->len > 0)
            g_string_append_c (classpath, ':');

          g_string_append (classpath, path);
        }
    }

  if (request->processor_args == NULL &&
      !resolve_processor_args (request, processor, &error))
    {
      install_failed (request, g_steal_pointer (&error));
      return;
    }

  argv = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_add (argv, g_strdup (request->java));
  g_ptr_array_add (argv, g_strdup ("-cp"));
  g_ptr_array_add (argv, g_strdup (classpath->str));
  g_ptr_array_add (argv, g_strdup (request->main_class));

  for (guint i = 0;
       request->processor_args != NULL && i < request->processor_args->len; i++)
    g_ptr_array_add (argv,
                     g_strdup (g_ptr_array_index (request->processor_args, i)));

  g_clear_pointer (&request->processor_args, g_ptr_array_unref);
  g_ptr_array_add (argv, NULL);

  {
    g_autoptr (GSubprocess) process = NULL;

    process = g_subprocess_newv (
      (const char *const *) argv->pdata,
      G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
      &error);

    if (process == NULL)
      {
        install_failed (request, g_steal_pointer (&error));
        return;
      }

    g_autoptr (GTask) reader = g_task_new (process, g_task_get_cancellable (request->task),
                                          processor_finished, request);
    g_task_run_in_thread (reader, read_processor_output);
  }
}

/* Run one processor using the configured Java and processor main class. */
void
stage_run (InstallRequest *request)
{
  JsonObject *processor =
    json_node_get_object (g_ptr_array_index (request->processors,
                                             request->index));
  JsonNode *node = NULL;
  const char *tool = NULL;
  g_autofree char *jar = NULL;
  ProcessorRunPrep *prep = NULL;
  g_autoptr (GTask) worker = NULL;

  request->stage = STAGE_RUN;

  node = json_object_get_member (processor, "jar");

  if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) ||
      json_node_get_value_type (node) != G_TYPE_STRING)
    {
      install_failed (request,
                      g_error_new (NUVASHALAUNCHER_LOADERS_ERROR,
                                   NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER,
                                   "a processor of %s %s names no jar to run",
                                   nuvashalauncher_loader_display_name (request->loader),
                                   request->loader_version));
      return;
    }

  tool = json_node_get_string (node);
  jar = artifact_path (request, tool);
  if (jar == NULL)
    {
      install_failed (
        request,
        g_error_new (NUVASHALAUNCHER_LOADERS_ERROR, NUVASHALAUNCHER_LOADERS_ERROR_NO_MAVEN,
                     "\"%s\" is no path a processor of %s can live at", tool,
                     nuvashalauncher_loader_display_name (request->loader)));
      return;
    }

  prep = g_new0 (ProcessorRunPrep, 1);
  prep->request = request;
  prep->jar = g_steal_pointer (&jar);
  prep->tool = g_strdup (tool);

  /* Resolve optional "outputs" map so up-to-date processors can be skipped. */
  node = json_object_get_member (processor, "outputs");
  if (node != NULL && JSON_NODE_HOLDS_OBJECT (node))
    {
      JsonObject *outputs_obj = json_node_get_object (node);
      g_autoptr (GList) keys = json_object_get_members (outputs_obj);
      g_autoptr (GPtrArray) outputs =
        g_ptr_array_new_with_free_func (processor_output_free);
      gboolean outputs_ok = TRUE;

      for (GList *l = keys; l != NULL; l = l->next)
        {
          const char *key = l->data;
          JsonNode *val_node = json_object_get_member (outputs_obj, key);
          g_autofree char *out_path = NULL;
          g_autofree char *out_sha1 = NULL;
          g_autoptr (GError) out_err = NULL;
          ProcessorOutput *out = NULL;

          if (val_node == NULL || !JSON_NODE_HOLDS_VALUE (val_node) ||
              json_node_get_value_type (val_node) != G_TYPE_STRING)
            {
              outputs_ok = FALSE;
              break;
            }

          out_path = substitute_argument (request, key, &out_err);
          if (out_path == NULL)
            {
              outputs_ok = FALSE;
              break;
            }

          out_sha1 = substitute_argument (
            request, json_node_get_string (val_node), &out_err);
          if (out_sha1 == NULL)
            {
              outputs_ok = FALSE;
              break;
            }

          {
            gsize sha_len = strlen (out_sha1);
            if (sha_len >= 2 && out_sha1[0] == '\'' &&
                out_sha1[sha_len - 1] == '\'')
              {
                char *unquoted = g_strndup (out_sha1 + 1, sha_len - 2);
                g_free (out_sha1);
                out_sha1 = unquoted;
              }
          }

          out = g_new0 (ProcessorOutput, 1);
          out->path = g_steal_pointer (&out_path);
          out->sha1 = g_steal_pointer (&out_sha1);
          g_ptr_array_add (outputs, out);
        }

      if (outputs_ok && outputs->len > 0)
        prep->outputs = g_steal_pointer (&outputs);
    }

  worker = g_task_new (NULL, g_task_get_cancellable (request->task),
                       processor_main_class_ready, prep);
  g_task_set_task_data (worker, prep, NULL);
  g_task_run_in_thread (worker, processor_main_class_thread);
}
