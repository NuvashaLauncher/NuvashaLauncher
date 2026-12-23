/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Path planning, compatibility filtering and argument expansion for a
 * resolved Minecraft version. Network and archive work remain separate. */

#include "minecraft-resolve-private.h"

#include "util/fs.h"

#include <string.h>

#define CLASSPATH_SEPARATOR ":"

/* A version id or a file name from a document is only a file name after
   everything a file name cannot hold has been taken out of it. */
char *
nuvashalauncher_resolve_safe_name (const char *id)
{
  if (id == NULL || *id == '\0' || g_str_equal (id, ".") || g_str_equal (id, ".."))
    return g_strdup ("_");

  char *name = g_strdup (id);

  for (char *p = name; *p != '\0'; p++)
    {
      if (!g_ascii_isalnum (*p) && *p != '.' && *p != '-' && *p != '_')
        *p = '_';
    }

  return name;
}

gboolean
nuvashalauncher_resolve_ensure_directory (const char *path, GError **error)
{
  g_autoptr (GError) local_error = NULL;
  if (!nuvashalauncher_fs_make_directory (path, 0755, &local_error))
    {
      g_set_error (error, NUVASHALAUNCHER_RESOLVE_ERROR, NUVASHALAUNCHER_RESOLVE_ERROR_IO,
                   "cannot create \"%s\": %s", path,
                   local_error->message);
      return FALSE;
    }

  return TRUE;
}

/* Creates the directory @path lives in. */
gboolean
nuvashalauncher_resolve_ensure_parent_directory (const char *path, GError **error)
{
  g_autofree char *parent = g_path_get_dirname (path);

  return nuvashalauncher_resolve_ensure_directory (parent, error);
}

/* ---------------------------------------------------------- *
 * Maven paths
 * ---------------------------------------------------------- */

/* TRUE when @part can be one component of a coordinate: nothing that
   would step out of the libraries directory when it becomes a path. */
static gboolean
is_coordinate_part (const char *part)
{
  if (part == NULL || part[0] == '\0')
    return FALSE;

  if (g_str_equal (part, ".") || g_str_equal (part, ".."))
    return FALSE;

  return strchr (part, '/') == NULL && strchr (part, '\\') == NULL;
}

/* The maven path of @coordinate, with @extra_classifier used when the
   coordinate does not name one itself. */
static char *
maven_path (const char *coordinate, const char *extra_classifier)
{
  g_auto (GStrv) parts = NULL;
  g_autofree char *classifier = NULL;
  g_autofree char *extension = NULL;
  g_autofree char *group_path = NULL;
  g_autofree char *version = NULL;
  g_autofree char *file = NULL;
  const char *at = NULL;
  guint count;

  if (coordinate == NULL)
    return NULL;

  parts = g_strsplit (coordinate, ":", -1);
  count = g_strv_length (parts);

  /* group:artifact:version, with an optional classifier. */
  if (count < 3 || count > 4)
    return NULL;

  if (!is_coordinate_part (parts[0]) || !is_coordinate_part (parts[1]))
    return NULL;

  /* The extension is written after an "@" on the last part of the
     coordinate, which is the version when there is no classifier and
     the classifier when there is one. */
  version = g_strdup (parts[2]);

  if (count == 4)
    {
      if (!is_coordinate_part (parts[3]))
        return NULL;

      classifier = g_strdup (parts[3]);
    }
  else if (extra_classifier != NULL && extra_classifier[0] != '\0')
    {
      if (!is_coordinate_part (extra_classifier))
        return NULL;

      classifier = g_strdup (extra_classifier);
    }

  at = strchr (classifier != NULL ? classifier : version, '@');

  if (at != NULL)
    {
      *((char *) at) = '\0';
      extension = g_strdup (at + 1);

      if (!is_coordinate_part (extension))
        return NULL;
    }

  if (!is_coordinate_part (version) ||
      (classifier != NULL && !is_coordinate_part (classifier)))
    return NULL;

  group_path = g_strdup (parts[0]);

  for (char *p = group_path; *p != '\0'; p++)
    {
      if (*p == '.')
        *p = '/';
    }

  if (classifier != NULL)
    file = g_strdup_printf ("%s-%s-%s.%s", parts[1], version, classifier,
                            extension != NULL ? extension : "jar");
  else
    file = g_strdup_printf ("%s-%s.%s", parts[1], version,
                            extension != NULL ? extension : "jar");

  {
    g_autofree char *directory =
      g_build_filename (group_path, parts[1], version, NULL);

    return g_build_filename (directory, file, NULL);
  }
}

char *
nuvashalauncher_resolve_maven_path (const char *coordinate)
{
  return maven_path (coordinate, NULL);
}

char *
nuvashalauncher_resolve_maven_path_classified (const char *coordinate,
                                   const char *classifier)
{
  return maven_path (coordinate, classifier);
}

/* ---------------------------------------------------------- *
 * Choosing the natives of a library
 * ---------------------------------------------------------- */

static const char *const *
arch_spellings (const char *arch)
{
  static const char *const x86_64[] = { "x86_64", "x86-64", "amd64", NULL };
  static const char *const aarch64[] = { "arm64", "aarch64", NULL };
  static const char *const x86[] = { "x86", "i386", "i686", NULL };
  static const char *const none[] = { NULL };

  if (arch == NULL)
    return none;

  if (g_str_equal (arch, "x86_64") || g_str_equal (arch, "amd64"))
    return x86_64;

  if (g_str_equal (arch, "aarch64") || g_str_equal (arch, "arm64"))
    return aarch64;

  if (g_str_equal (arch, "x86") || g_str_equal (arch, "i386") ||
      g_str_equal (arch, "i686"))
    return x86;

  return none;
}

static char *
expand_native_arch (const char *value, const char *os_arch)
{
  if (value == NULL)
    return NULL;
  if (strstr (value, "${arch}") == NULL)
    return g_strdup (value);

  const char *bits = "64";
  if (os_arch != NULL &&
      (g_ascii_strcasecmp (os_arch, "x86") == 0 ||
       g_ascii_strcasecmp (os_arch, "i386") == 0 ||
       g_ascii_strcasecmp (os_arch, "i686") == 0))
    bits = "32";

  g_autoptr (GString) out = g_string_new (NULL);
  const char *p = value;
  const char *hit;
  while ((hit = strstr (p, "${arch}")) != NULL)
    {
      g_string_append_len (out, p, (gssize) (hit - p));
      g_string_append (out, bits);
      p = hit + strlen ("${arch}");
    }
  g_string_append (out, p);
  return g_string_free (g_steal_pointer (&out), FALSE);
}

const char *
nuvashalauncher_resolve_native_classifier (const NuvashaLauncherLibrary       *library,
                               const NuvashaLauncherRuleContext *context)
{
  const char *value = NULL;
  const char *const *spellings = NULL;

  g_return_val_if_fail (library != NULL, NULL);
  g_return_val_if_fail (context != NULL, NULL);

  /* Without a jar published under a classifier there are no natives to
     pick, whatever the tables say. */
  if (library->classifiers == NULL || context->os_name == NULL)
    return NULL;

  /* Prefer architecture-specific classifiers (e.g. natives-linux-arm64 on
     aarch64) before falling back to a generic OS classifier such as
     natives-linux, which is typically x86_64-only. */
  spellings = arch_spellings (context->os_arch);
  for (guint i = 0; spellings[i] != NULL; i++)
    {
      g_autofree char *name =
        g_strdup_printf ("natives-%s-%s", context->os_name, spellings[i]);
      gpointer orig_key = NULL;

      if (g_hash_table_lookup_extended (library->classifiers, name, &orig_key, NULL))
        return orig_key;
    }

  if (library->natives != NULL)
    value = g_hash_table_lookup (library->natives, context->os_name);

  if (value != NULL)
    {
      g_autofree char *expanded = expand_native_arch (value, context->os_arch);
      gpointer orig_key = NULL;
      if (expanded != NULL &&
          g_hash_table_lookup_extended (library->classifiers, expanded, &orig_key, NULL))
        return orig_key;
    }

  return NULL;
}

gboolean
nuvashalauncher_resolve_entry_name_is_safe (const char *entry_name)
{
  g_auto (GStrv) parts = NULL;

  if (entry_name == NULL || entry_name[0] == '\0')
    return FALSE;

  /* An absolute name would ignore the directory it is written into. */
  if (entry_name[0] == '/' || strchr (entry_name, '\\') != NULL)
    return FALSE;

  parts = g_strsplit (entry_name, "/", -1);

  for (guint i = 0; parts[i] != NULL; i++)
    {
      if (parts[i][0] == '\0' || g_str_equal (parts[i], ".") ||
          g_str_equal (parts[i], ".."))
        return FALSE;
    }

  return TRUE;
}

/* ---------------------------------------------------------- *
 * The files a version needs
 * ---------------------------------------------------------- */

void
nuvashalauncher_resolve_file_free (NuvashaLauncherResolveFile *file)
{
  if (file == NULL)
    return;

  g_free (file->path);
  g_free (file->url);
  g_free (file->sha1);
  g_free (file);
}

NuvashaLauncherResolveFile *
nuvashalauncher_resolve_file_new (const char *path, const char *url, const char *sha1,
                      gboolean natives, GPtrArray *exclude)
{
  NuvashaLauncherResolveFile *file = g_new0 (NuvashaLauncherResolveFile, 1);

  file->path = g_strdup (path);
  file->url = g_strdup (url);
  file->sha1 = g_strdup (sha1);
  file->natives = natives;
  file->exclude = exclude;

  return file;
}

/* Where the jar of @library belongs: its own maven path, which already
   carries the classifier of a natives jar. NULL when the coordinates
   make no path. */
static char *
library_file_path (const NuvashaLauncherLibrary *library, const char *classifier,
                   const char *libraries_dir)
{
  g_autofree char *from_coordinates = NULL;

  if (classifier != NULL)
    from_coordinates =
      nuvashalauncher_resolve_maven_path_classified (library->name, classifier);
  else
    from_coordinates = nuvashalauncher_resolve_maven_path (library->name);

  if (from_coordinates == NULL ||
      !nuvashalauncher_resolve_entry_name_is_safe (from_coordinates))
    return NULL;

  return g_build_filename (libraries_dir, from_coordinates, NULL);
}

/* Build a versionless Maven identity key (group:artifact[:classifier][@ext])
 * so child/loader libraries override parent/vanilla versions instead of
 * placing duplicate JAR versions on the classpath. */
static char *
library_identity_key (const NuvashaLauncherLibrary *library,
                      const char                   *classifier,
                      gboolean                      natives)
{
  if (library == NULL || library->name == NULL)
    return NULL;

  g_autofree char *coord = g_strdup (library->name);
  const char *ext = "jar";
  char *at = strchr (coord, '@');
  if (at != NULL)
    {
      *at = '\0';
      if (at[1] != '\0')
        ext = at + 1;
    }

  g_auto (GStrv) parts = g_strsplit (coord, ":", -1);
  guint n = g_strv_length (parts);
  if (n < 3)
    return NULL;

  const char *eff_classifier = classifier != NULL ? classifier : (n >= 4 ? parts[3] : "");
  return g_strdup_printf ("%s:%s:%s@%s#%d",
                          parts[0], parts[1], eff_classifier, ext, natives ? 1 : 0);
}

/* Adds @info to @files when there is something to fetch or an existing local
   artifact (e.g. Forge/NeoForge locally patched JARs with url == ""). When a
   later library has the same Maven identity, it replaces the earlier one. */
static void
add_file (GPtrArray *files, GHashTable *seen_paths, GHashTable *by_identity,
          const NuvashaLauncherLibrary *library,
          const NuvashaLauncherDownloadInfo *info, const char *classifier,
          const char *libraries_dir, gboolean natives)
{
  g_autofree char *path = NULL;
  const char *published = info->path;
  gboolean has_url = (info->url != NULL && info->url[0] != '\0');

  /* What the document published is where the jar belongs; the maven
     path of the coordinate is the same thing written out again.
     Instance-local libraries (from Prism/MMC patches) carry a validated
     absolute local_path under the instance's libraries directory. */
  if (info->local_path != NULL && info->local_path[0] != '\0')
    path = g_strdup (info->local_path);
  else if (published != NULL && nuvashalauncher_resolve_entry_name_is_safe (published))
    path = g_build_filename (libraries_dir, published, NULL);
  else
    path = library_file_path (library, classifier, libraries_dir);

  if (path == NULL)
    return;

  if (!has_url && !g_file_test (path, G_FILE_TEST_IS_REGULAR))
    return;

  if (g_hash_table_contains (seen_paths, path))
    return;

  g_autofree char *identity = library_identity_key (library, classifier, natives);
  NuvashaLauncherResolveFile *entry =
    nuvashalauncher_resolve_file_new (path, has_url ? info->url : NULL,
                                      info->sha1, natives, library->exclude);

  gpointer existing_idx_ptr = NULL;
  if (identity != NULL &&
      g_hash_table_lookup_extended (by_identity, identity, NULL, &existing_idx_ptr))
    {
      guint existing_idx = GPOINTER_TO_UINT (existing_idx_ptr);
      NuvashaLauncherResolveFile *old = g_ptr_array_index (files, existing_idx);
      g_hash_table_remove (seen_paths, old->path);
      nuvashalauncher_resolve_file_free (old);
      files->pdata[existing_idx] = entry;
      g_hash_table_add (seen_paths, entry->path);
      return;
    }

  guint idx = files->len;
  g_hash_table_add (seen_paths, entry->path);
  g_ptr_array_add (files, entry);
  if (identity != NULL)
    g_hash_table_insert (by_identity, g_steal_pointer (&identity), GUINT_TO_POINTER (idx));
}

GPtrArray *
nuvashalauncher_resolve_library_files (NuvashaLauncherVersionDescription *description,
                           const NuvashaLauncherRuleContext   *context,
                           const char             *libraries_dir)
{
  g_autoptr (GPtrArray) files =
    g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_resolve_file_free);
  g_autoptr (GHashTable) seen_paths = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GHashTable) by_identity = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  g_return_val_if_fail (description != NULL, NULL);
  g_return_val_if_fail (context != NULL, NULL);
  g_return_val_if_fail (libraries_dir != NULL, NULL);

  for (guint i = 0; i < description->libraries->len; i++)
    {
      NuvashaLauncherLibrary *library = g_ptr_array_index (description->libraries, i);
      const char *classifier = NULL;

      if (!nuvashalauncher_library_allowed (library, context))
        continue;

      /* The jar of the library goes on the classpath, whatever its
         coordinate says. Since 1.20.5 the natives are published as
         libraries of their own whose coordinate carries the classifier,
         and those jars belong on the classpath too: the document points
         LWJGL, JNA and netty at the directories where they unpack
         themselves out of the jars they find there. */
      if (library->artifact != NULL)
        add_file (files, seen_paths, by_identity, library, library->artifact, NULL, libraries_dir,
                  FALSE);

      /* The older spelling: the library keeps its own jar in
         "downloads.artifact" and publishes the natives of this machine
         under a classifier of the "natives" table. Those are unpacked
         into java.library.path instead of being run from. */
      classifier = nuvashalauncher_resolve_native_classifier (library, context);

      if (classifier != NULL)
        add_file (files, seen_paths, by_identity, library,
                  g_hash_table_lookup (library->classifiers, classifier),
                  classifier, libraries_dir, TRUE);
    }

  return g_steal_pointer (&files);
}

char *
nuvashalauncher_resolve_classpath_from_files (GPtrArray  *files,
                                            const char *client_jar)
{
  GString *classpath = g_string_new (NULL);
  gboolean first = TRUE;

  g_return_val_if_fail (files != NULL, NULL);

  for (guint i = 0; i < files->len; i++)
    {
      const NuvashaLauncherResolveFile *file = g_ptr_array_index (files, i);

      /* A natives jar is unpacked, not put on the classpath. */
      if (file->natives)
        continue;

      if (!first)
        g_string_append (classpath, CLASSPATH_SEPARATOR);

      g_string_append (classpath, file->path);
      first = FALSE;
    }

  /* Append the client JAR last. */
  if (client_jar != NULL)
    {
      if (!first)
        g_string_append (classpath, CLASSPATH_SEPARATOR);

      g_string_append (classpath, client_jar);
    }

  return g_string_free (classpath, FALSE);
}

char *
nuvashalauncher_resolve_classpath (NuvashaLauncherVersionDescription *description,
                       const NuvashaLauncherRuleContext   *context,
                       const char             *libraries_dir,
                       const char             *client_jar)
{
  g_autoptr (GPtrArray) files =
    nuvashalauncher_resolve_library_files (description, context, libraries_dir);

  return nuvashalauncher_resolve_classpath_from_files (files, client_jar);
}

/* ---------------------------------------------------------- *
 * Arguments
 * ---------------------------------------------------------- */

static GPtrArray *
arguments_of (NuvashaLauncherVersionDescription *description,
              const NuvashaLauncherRuleContext   *context, gboolean jvm)
{
  GPtrArray *arguments =
    jvm ? description->jvm_arguments : description->game_arguments;
  g_autoptr (GPtrArray) values = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < arguments->len; i++)
    {
      const NuvashaLauncherArgument *argument = g_ptr_array_index (arguments, i);

      if (!nuvashalauncher_argument_allowed (argument, context))
        continue;

      for (guint j = 0; j < argument->values->len; j++)
        g_ptr_array_add (
            values, g_strdup (g_ptr_array_index (argument->values, j)));
    }

  return g_steal_pointer (&values);
}

GPtrArray *
nuvashalauncher_resolve_jvm_arguments (NuvashaLauncherVersionDescription *description,
                           const NuvashaLauncherRuleContext   *context)
{
  g_return_val_if_fail (description != NULL, NULL);
  g_return_val_if_fail (context != NULL, NULL);

  return arguments_of (description, context, TRUE);
}

GPtrArray *
nuvashalauncher_resolve_game_arguments (NuvashaLauncherVersionDescription *description,
                            const NuvashaLauncherRuleContext   *context)
{
  g_return_val_if_fail (description != NULL, NULL);
  g_return_val_if_fail (context != NULL, NULL);

  /* A version old enough to have one line instead of an array says so
     with the absence of the modern object. */
  if (!description->modern_arguments)
    return nuvashalauncher_version_description_legacy_argv (description);

  return arguments_of (description, context, FALSE);
}
