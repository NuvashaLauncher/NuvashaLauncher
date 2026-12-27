/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Owns the instance list and stores external paths in external-instances.json.
 *
 * Copying, deleting, and opening directories use asynchronous GIO calls. */

/* realpath() is provided by glibc; nuvashalauncher targets Linux. */
#define _GNU_SOURCE

#include "instance-manager-private.h"
#include "instance-private.h"
#include "app/desktop-shortcut.h"
#include "util/i18n.h"
#include "util/fs.h"
#include "util/task.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

static gboolean assign_default_instance_icon (NuvashaLauncherInstance *instance,
                                              const char *directory);

#define METADATA_FILE "external-instances.json"

G_DEFINE_FINAL_TYPE (NuvashaLauncherInstanceManager, nuvashalauncher_instance_manager, G_TYPE_OBJECT)

guint nuvashalauncher_instance_manager_signals[NUVASHALAUNCHER_INSTANCE_MANAGER_N_SIGNALS];

GQuark
nuvashalauncher_instance_manager_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-instance-manager-error");
}

char *
instance_directory (NuvashaLauncherInstance *instance)
{
  char *directory = NULL;

  g_object_get (instance, "directory", &directory, NULL);
  return directory;
}

char *
instance_name (NuvashaLauncherInstance *instance)
{
  char *name = NULL;

  g_object_get (instance, "name", &name, NULL);
  return name;
}

char *
instance_name_key (const char *name)
{
  g_autofree char *normalized = nuvashalauncher_instance_normalize_name (name);
  return g_utf8_casefold (normalized, -1);
}

/* The display name is also the automatically chosen directory name. Do not
 * silently turn a name that cannot be a directory component into another
 * name; the user should fix it instead. */
gboolean
instance_name_is_usable (const char *name)
{
  g_autofree char *safe = nuvashalauncher_instance_sanitize_name (name);

  return g_strcmp0 (name, safe) == 0;
}

const char *
instance_name_forbidden_character (const char *name)
{
  if (name == NULL || *name == '\0')
    return NULL;

  if (strchr (name, '/') != NULL)
    return "/";

  if (strstr (name, "..") != NULL || name[0] == '.' ||
      name[strlen (name) - 1] == '.')
    return ".";

  for (const char *p = name; *p != '\0'; p = g_utf8_next_char (p))
    if (g_unichar_iscntrl (g_utf8_get_char (p)))
      return "control characters";

  return NULL;
}

static const char *
instance_name_key_cached (NuvashaLauncherInstance *inst, const char *name)
{
  const char *raw = g_object_get_data (G_OBJECT (inst), "nuvashalauncher-name-raw");
  const char *key = g_object_get_data (G_OBJECT (inst), "nuvashalauncher-name-key");

  if (key != NULL && g_strcmp0 (raw, name) == 0)
    return key;

  char *computed = instance_name_key (name);
  g_object_set_data_full (G_OBJECT (inst), "nuvashalauncher-name-raw",
                          g_strdup (name), g_free);
  g_object_set_data_full (G_OBJECT (inst), "nuvashalauncher-name-key",
                          computed, g_free);
  return computed;
}

gboolean
instance_name_is_taken (NuvashaLauncherInstanceManager *self, NuvashaLauncherInstance *except,
               const char *name)
{
  g_autofree char *wanted = instance_name_key (name);
  guint count = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  for (guint i = 0; i < count; i++)
    {
      g_autoptr (NuvashaLauncherInstance) other =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);
      g_autofree char *other_name = instance_name (other);
      const char *other_key = instance_name_key_cached (other, other_name);

      if (other != except && g_strcmp0 (wanted, other_key) == 0)
        return TRUE;
    }

  return FALSE;
}

/* TRUE when @path contains a ".." component, which would let a path
 * point outside of what was actually picked. */
static gboolean
path_has_parent_reference (const char *path)
{
  const char *segment = path;

  while (*segment != '\0')
    {
      const char *end = strchr (segment, '/');

      if (end == NULL)
        end = segment + strlen (segment);

      if (end - segment == 2 && segment[0] == '.' && segment[1] == '.')
        return TRUE;

      segment = (*end == '\0') ? end : end + 1;
    }

  return FALSE;
}

/* TRUE when @parent is @child or an ancestor of it. Both must be
 * canonical absolute paths. */
static gboolean
path_contains (const char *parent, const char *child)
{
  if (parent == NULL || child == NULL)
    return FALSE;

  gsize length = strlen (parent);

  if (g_strcmp0 (parent, child) == 0)
    return TRUE;

  return g_str_has_prefix (child, parent) && child[length] == '/';
}

char *
default_instance_directory (NuvashaLauncherInstanceManager *self,
                            const char *name)
{
  g_autofree char *safe_name = nuvashalauncher_instance_sanitize_name (name);

  return g_build_filename (self->instances_dir, safe_name, NULL);
}

char *
unused_instance_directory (NuvashaLauncherInstanceManager *self, const char *name)
{
  g_autofree char *base = default_instance_directory (self, name);

  for (guint suffix = 0; ; suffix++)
    {
      g_autofree char *path = suffix == 0 ? g_strdup (base) : g_strdup_printf ("%s-%u", base, suffix);
      if (!g_file_test (path, G_FILE_TEST_EXISTS) &&
          !g_file_test (path, G_FILE_TEST_IS_SYMLINK) &&
          !instance_directory_is_used (self, NULL, path))
        return g_steal_pointer (&path);
    }
}

/* Instance names are case-insensitively unique. Keep the first requested
 * name unchanged and give later instances the smallest numeric suffix that
 * is still available: test, test 1, test 2, ... . */
char *
unique_instance_name (NuvashaLauncherInstanceManager *self, const char *name)
{
  if (!instance_name_is_taken (self, NULL, name))
    return g_strdup (name);

  gsize name_len = strlen (name);

  for (guint suffix = 1; ; suffix++)
    {
      char suffix_buf[32];
      g_snprintf (suffix_buf, sizeof (suffix_buf), " %u", suffix);
      gsize suffix_len = strlen (suffix_buf);
      g_autofree char *candidate = NULL;

      if (name_len + suffix_len <= NUVASHALAUNCHER_INSTANCE_MAX_NAME_BYTES)
        {
          candidate = g_strconcat (name, suffix_buf, NULL);
        }
      else
        {
          gsize max_prefix = NUVASHALAUNCHER_INSTANCE_MAX_NAME_BYTES > suffix_len
                               ? NUVASHALAUNCHER_INSTANCE_MAX_NAME_BYTES - suffix_len
                               : 0;
          gsize offset = 0;
          gsize limit = 0;

          while (offset <= max_prefix && offset < name_len)
            {
              limit = offset;
              offset = (gsize) (g_utf8_next_char (name + offset) - name);
            }
          while (limit > 0 && (name[limit - 1] == ' ' || name[limit - 1] == '.'))
            limit--;

          g_autofree char *prefix = limit > 0
                                      ? g_strndup (name, limit)
                                      : g_strdup ("instance");
          candidate = g_strconcat (prefix, suffix_buf, NULL);
        }

      if (!instance_name_is_taken (self, NULL, candidate))
        return g_steal_pointer (&candidate);
    }
}

/* Checks that @directory may become an instance directory: absolute,
 * without "..", not the filesystem root and neither overlapping nor
 * nested with the directory of an instance that already exists.
 * Returns the canonical path.
 *
 * @moved is the instance whose directory is being changed, or NULL when
 * a new one is being made: an instance never overlaps itself, so the one
 * being moved is not counted against it. */
/* Resolve the nearest existing ancestor via realpath() so symlinked OS roots
 * such as /home -> /var/home on immutable distros canonicalize cleanly even
 * before the leaf instance directory is created. */
static char *
canonicalize_with_existing_ancestor (const char *path)
{
  g_autofree char *cur = g_canonicalize_filename (path, NULL);
  g_autoptr (GPtrArray) tail = g_ptr_array_new_with_free_func (g_free);

  while (cur != NULL && *cur != '\0')
    {
      char *resolved = realpath (cur, NULL);
      if (resolved != NULL)
        {
          g_autofree char *result = resolved;

          for (gsize i = tail->len; i > 0; i--)
            {
              const char *part = g_ptr_array_index (tail, i - 1);
              char *joined = g_build_filename (result, part, NULL);
              g_free (result);
              result = joined;
            }
          return g_steal_pointer (&result);
        }

      if (g_strcmp0 (cur, G_DIR_SEPARATOR_S) == 0)
        break;

      g_ptr_array_add (tail, g_path_get_basename (cur));
      {
        char *parent = g_path_get_dirname (cur);
        g_free (cur);
        cur = parent;
      }
    }

  return g_canonicalize_filename (path, NULL);
}

gboolean
instance_directory_is_used (NuvashaLauncherInstanceManager *self,
                            NuvashaLauncherInstance *except,
                            const char *directory)
{
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) other =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);
      g_autofree char *other_directory = instance_directory (other);

      if (other == except)
        continue;

      if (path_contains (directory, other_directory) ||
          path_contains (other_directory, directory))
        return TRUE;
    }

  return FALSE;
}

gboolean
check_instance_directory (NuvashaLauncherInstanceManager  *self,
                          const char          *directory,
                          NuvashaLauncherInstance         *moved,
                          char               **canonical,
                          GError             **error)
{
  if (directory == NULL || !g_path_is_absolute (directory))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the instance directory must be an absolute path");
      return FALSE;
    }

  if (path_has_parent_reference (directory))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the instance directory must not contain \"..\"");
      return FALSE;
    }

  g_autofree char *path = canonicalize_with_existing_ancestor (directory);

  g_autofree char *parent = g_path_get_dirname (path);
  if (!nuvashalauncher_fs_directory_is_real (parent))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the parent of the instance directory must not contain "
                   "symlinks and must already exist");
      return FALSE;
    }

  if (g_strcmp0 (path, G_DIR_SEPARATOR_S) == 0)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the filesystem root cannot be an instance directory");
      return FALSE;
    }

  /* The data directory holds external-instances.json: an instance may not be the
     data directory itself or an ancestor of it, or deleting it would wipe metadata. */
  if (self->data_dir != NULL && path_contains (path, self->data_dir))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   "the nuvashalauncher data directory cannot be an instance directory");
      return FALSE;
    }

  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) other =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);
      g_autofree char *other_name = instance_name (other);
      g_autofree char *other_directory = instance_directory (other);

      if (other == moved)
        continue;

      if (path_contains (path, other_directory) ||
          path_contains (other_directory, path))
        {
          if (g_strcmp0 (path, other_directory) == 0)
            g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                         NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_DIRECTORY_IN_USE,
                         "the directory is already used by instance \"%s\"",
                         other_name);
          else
            g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                         NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                         "the directory \"%s\" overlaps the directory of "
                         "instance \"%s\"",
                         path, other_name);
          return FALSE;
        }
    }

  *canonical = g_steal_pointer (&path);
  return TRUE;
}

static gboolean
on_dir_check_debounce (gpointer user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (user_data);

  self->dir_check_debounce_source = 0;
  check_instance_directories_async (self);
  return G_SOURCE_REMOVE;
}

static void
on_instances_dir_changed (GFileMonitor      *monitor G_GNUC_UNUSED,
                          GFile             *file G_GNUC_UNUSED,
                          GFile             *other_file G_GNUC_UNUSED,
                          GFileMonitorEvent  event_type,
                          gpointer           user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (user_data);

  if (event_type == G_FILE_MONITOR_EVENT_DELETED ||
      event_type == G_FILE_MONITOR_EVENT_MOVED_OUT ||
      event_type == G_FILE_MONITOR_EVENT_RENAMED)
    {
      g_clear_handle_id (&self->dir_check_debounce_source, g_source_remove);
      self->dir_check_debounce_source = g_timeout_add (250, on_dir_check_debounce, self);
    }
}

static void
nuvashalauncher_instance_manager_dispose (GObject *object)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (object);

  g_clear_handle_id (&self->directory_check_source, g_source_remove);
  g_clear_handle_id (&self->dir_check_debounce_source, g_source_remove);
  if (self->instances_monitor != NULL)
    {
      g_file_monitor_cancel (self->instances_monitor);
      g_clear_object (&self->instances_monitor);
    }
  instance_manager_dispose_saves (self);
  g_clear_object (&self->instances);

  G_OBJECT_CLASS (nuvashalauncher_instance_manager_parent_class)->dispose (object);
}

static void
nuvashalauncher_instance_manager_finalize (GObject *object)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (object);

  g_mutex_clear (&self->save_io_mutex);
  g_free (self->data_dir);
  g_free (self->metadata_path);
  g_free (self->instances_dir);

  G_OBJECT_CLASS (nuvashalauncher_instance_manager_parent_class)->finalize (object);
}

static gboolean
on_directory_check_timeout (gpointer user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (user_data);

  check_instance_directories_async (self);
  return G_SOURCE_CONTINUE;
}

static void
nuvashalauncher_instance_manager_class_init (NuvashaLauncherInstanceManagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_instance_manager_dispose;
  object_class->finalize = nuvashalauncher_instance_manager_finalize;

  nuvashalauncher_instance_manager_signals[NUVASHALAUNCHER_INSTANCE_MANAGER_SIGNAL_SAVES_IDLE] =
    g_signal_new ("saves-idle", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                  NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
nuvashalauncher_instance_manager_init (NuvashaLauncherInstanceManager *self)
{
  g_mutex_init (&self->save_io_mutex);
  self->instances = g_list_store_new (NUVASHALAUNCHER_TYPE_INSTANCE);
  self->directory_check_source =
    g_timeout_add_seconds (30, on_directory_check_timeout, self);
  g_source_set_name_by_id (self->directory_check_source,
                           "nuvashalauncher-instance-directory-check");
}

NuvashaLauncherInstanceManager *
nuvashalauncher_instance_manager_new (const char *data_dir)
{
  g_return_val_if_fail (data_dir == NULL || g_path_is_absolute (data_dir),
                        NULL);

  NuvashaLauncherInstanceManager *self =
    g_object_new (NUVASHALAUNCHER_TYPE_INSTANCE_MANAGER, NULL);

  if (data_dir == NULL)
    {
      g_autofree char *user_dir = nuvashalauncher_data_get_root_directory ();
      self->data_dir = canonicalize_with_existing_ancestor (user_dir);
    }
  else
    self->data_dir = canonicalize_with_existing_ancestor (data_dir);

  self->metadata_path =
    g_build_filename (self->data_dir, METADATA_FILE, NULL);
  self->instances_dir =
    g_build_filename (self->data_dir, "instances", NULL);

  {
    g_autoptr (GFile) instances_file = g_file_new_for_path (self->instances_dir);
    self->instances_monitor = g_file_monitor_directory (
      instances_file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (self->instances_monitor != NULL)
      g_signal_connect (self->instances_monitor, "changed",
                        G_CALLBACK (on_instances_dir_changed), self);
  }

  return self;
}

GListStore *
nuvashalauncher_instance_manager_get_instances (NuvashaLauncherInstanceManager *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);

  return self->instances;
}

char *
nuvashalauncher_instance_manager_default_directory (NuvashaLauncherInstanceManager *self,
                                        const char *name)
{
  g_autofree char *normalized = NULL;
  g_autofree char *unique = NULL;

  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);

  normalized = nuvashalauncher_instance_normalize_name (name);
  if (normalized[0] == '\0')
    return NULL;

  unique = unique_instance_name (self, normalized);
  return unused_instance_directory (self, unique);
}

static gboolean
assign_default_instance_icon (NuvashaLauncherInstance *instance, const char *directory)
{
  g_autofree char *source_path = nuvashalauncher_instance_default_icon_path ();
  g_autofree char *target_path = g_build_filename (directory, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
  /* An imported instance (for example a modpack) may already contain its
   * own icon. Never overwrite that user/pack-provided file with the default
   * icon while registering the directory. */
  if (source_path != NULL &&
      !g_file_test (target_path, G_FILE_TEST_IS_REGULAR))
    {
      g_autoptr (GFile) source = g_file_new_for_path (source_path);
      g_autoptr (GFile) target = g_file_new_for_path (target_path);
      if (nuvashalauncher_fs_copy_file (source, target, G_FILE_COPY_OVERWRITE, NULL, NULL))
        {
          nuvashalauncher_instance_set_string (instance, "icon", target_path, NULL);
          return TRUE;
        }
    }

  return FALSE;
}

NuvashaLauncherInstance *
nuvashalauncher_instance_manager_get_by_id (NuvashaLauncherInstanceManager *self, const char *id)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);

  if (id == NULL)
    return NULL;

  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);

      if (g_str_equal (nuvashalauncher_instance_get_id (instance), id))
        return instance;
    }

  return NULL;
}

NuvashaLauncherInstance *
nuvashalauncher_instance_manager_find (NuvashaLauncherInstanceManager *self,
                                       const char *key,
                                       GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  if (key == NULL || *key == '\0')
    {
      g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                           NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                           "no instance matches an empty identifier");
      return NULL;
    }

  NuvashaLauncherInstance *by_id = nuvashalauncher_instance_manager_get_by_id (self, key);
  if (by_id != NULL)
    return by_id;

  NuvashaLauncherInstance *match = NULL;
  guint n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);
      g_autofree char *name = NULL;

      g_object_get (instance, "name", &name, NULL);
      if (g_strcmp0 (name, key) != 0)
        continue;

      if (match != NULL)
        {
          g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                       "multiple instances match name \"%s\"; specify the UUID", key);
          return NULL;
        }
      match = instance;
    }

  if (match == NULL)
    g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                 NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                 "no instance matches \"%s\"", key);

  return match;
}

NuvashaLauncherInstance *
nuvashalauncher_instance_manager_create (NuvashaLauncherInstanceManager *self,
                             const char *name,
                             const char *directory,
                             const char *minecraft_version,
                             NuvashaLauncherLoader loader,
                             const char *loader_version,
                             GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autofree char *id = g_uuid_string_random ();
  g_autofree char *path = NULL;
  g_autofree char *normalized_name = nuvashalauncher_instance_normalize_name (name);

  if (normalized_name[0] == '\0' ||
      !instance_name_is_usable (normalized_name))
    {
      const char *forbidden = instance_name_forbidden_character (normalized_name);

      g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                   NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                   normalized_name[0] == '\0'
                      ? _("the instance name is empty")
                      : forbidden != NULL
                        ? _("Instances cannot contain %s in their name")
                        : _("the instance name cannot be used as a directory name"),
                   normalized_name[0] == '\0' || forbidden == NULL
                     ? "" : forbidden);
      return NULL;
    }

  {
    g_autofree char *unique =
      unique_instance_name (self, normalized_name);
    g_free (normalized_name);
    normalized_name = g_steal_pointer (&unique);
  }

  if (directory != NULL)
    {
      if (!check_instance_directory (self, directory, NULL, &path, error))
        return NULL;
    }
  else
    {
      g_autofree char *derived = unused_instance_directory (self, normalized_name);

      if (!check_instance_directory (self, derived, NULL, &path, error))
        return NULL;
    }

  g_autoptr (NuvashaLauncherInstance) instance =
     nuvashalauncher_instance_new (id, normalized_name, path, minecraft_version, loader,
                       error);

  if (instance == NULL)
    return NULL;

  if (loader_version != NULL)
    g_object_set (instance, "loader-version", loader_version, NULL);
  g_object_set (instance, "created-at", g_get_real_time () / G_USEC_PER_SEC, NULL);

  g_autoptr (GError) path_error = NULL;
  gboolean created_dir = FALSE;
  if (!g_file_test (path, G_FILE_TEST_IS_DIR))
    {
      if (!nuvashalauncher_fs_make_directory (path, 0755, &path_error))
        {
          g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_IO,
                        "cannot create \"%s\": %s", path,
                        path_error->message);
          return NULL;
        }
      created_dir = TRUE;
    }

  gboolean created_icon = assign_default_instance_icon (instance, path);
  g_list_store_append (self->instances, instance);

  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      /* Nothing on disk lists the instance, so nothing lists it here. */
      g_list_store_remove (self->instances,
                           g_list_model_get_n_items (G_LIST_MODEL (self->instances)) - 1);
      if (created_dir)
        nuvashalauncher_fs_remove_tree (path);
      else if (created_icon)
        {
          g_autofree char *default_icon = g_build_filename (path, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
          nuvashalauncher_fs_unlink (default_icon, NULL);
        }
      return NULL;
    }

  return g_steal_pointer (&instance);
}


gboolean
instance_manager_check_registered (NuvashaLauncherInstanceManager *self,
                                   NuvashaLauncherInstance *instance,
                                   guint *position, GError **error)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE_MANAGER (self), FALSE);
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (instance), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  if (g_list_store_find (self->instances, instance, position))
    return TRUE;

  g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                       NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_NOT_FOUND,
                       "the instance is not registered");
  return FALSE;
}

gboolean
remove_instance_and_save (NuvashaLauncherInstanceManager *self,
                          NuvashaLauncherInstance *instance,
                          GError **error)
{
  guint position = 0;

  if (!instance_manager_check_registered (self, instance, &position, error))
    return FALSE;

  g_autofree char *dir = instance_directory (instance);
  g_autofree char *id = g_strdup (nuvashalauncher_instance_get_id (instance));
  g_list_store_remove (self->instances, position);

  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      g_list_store_insert (self->instances, position, instance);
      return FALSE;
    }

  if (dir != NULL)
    {
      g_autofree char *inst_json = g_build_filename (dir, NUVASHALAUNCHER_INSTANCE_FILE, NULL);
      nuvashalauncher_fs_unlink (inst_json, NULL);
    }

  nuvashalauncher_desktop_shortcut_remove_for_instance (id);

  return TRUE;
}

/* Keep the model consistent with the filesystem. This deliberately checks
 * directories outside the normal nuvashalauncher instances root too, because users can
 * choose an arbitrary instance directory. */
gboolean
check_instance_directories (gpointer user_data)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (user_data);
  gboolean changed = FALSE;

  for (guint i = g_list_model_get_n_items (G_LIST_MODEL (self->instances));
       i > 0;
       i--)
    {
      guint position = i - 1;
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), position);
      g_autofree char *directory = instance_directory (instance);

      if (g_file_test (directory, G_FILE_TEST_IS_DIR))
        continue;

      /* If the instance was moved with user data (e.g. username change or backup restore),
       * check if it exists in the current instances directory before removing it,
       * provided no other registered instance already owns that directory. */
      g_autofree char *basename = g_path_get_basename (directory);
      g_autofree char *migrated = g_build_filename (self->instances_dir, basename, NULL);
      if (g_file_test (migrated, G_FILE_TEST_IS_DIR) &&
          !instance_directory_is_used (self, instance, migrated))
        {
          g_autoptr (GError) error = NULL;
          if (nuvashalauncher_instance_set_directory (instance, migrated, &error))
            {
              changed = TRUE;
              g_debug ("migrated instance directory to: %s", migrated);
              continue;
            }
        }

      /* Only auto-remove instances managed under self->instances_dir. Instances
       * stored on external or removable media must not be wiped when unmounted. */
      if (!path_contains (self->instances_dir, directory))
        continue;

          g_list_store_remove (self->instances, position);
      changed = TRUE;
      g_debug ("removed instance whose directory disappeared: %s", directory);
    }

  if (changed)
    {
      g_autoptr (GError) error = NULL;
      if (!nuvashalauncher_instance_manager_save (self, &error))
        g_warning ("could not persist instance directory changes: %s",
                   error->message);
    }

  return G_SOURCE_CONTINUE;
}

typedef enum {
  DIR_ACTION_KEEP,
  DIR_ACTION_MIGRATE,
  DIR_ACTION_REMOVE,
} DirCheckAction;

typedef struct {
  char *id;
  char *orig_directory;
  char *new_directory;
  DirCheckAction action;
} DirCheckEntry;

typedef struct {
  char *instances_dir;
  GPtrArray *entries;
} DirCheckWork;

static void
dir_check_entry_free (gpointer ptr)
{
  DirCheckEntry *entry = ptr;

  if (entry == NULL)
    return;
  g_free (entry->id);
  g_free (entry->orig_directory);
  g_free (entry->new_directory);
  g_free (entry);
}

static void
dir_check_work_free (gpointer ptr)
{
  DirCheckWork *work = ptr;

  if (work == NULL)
    return;
  g_free (work->instances_dir);
  g_clear_pointer (&work->entries, g_ptr_array_unref);
  g_free (work);
}

static void
dir_check_worker_thread (GTask        *task,
                         gpointer      source_object G_GNUC_UNUSED,
                         gpointer      task_data,
                         GCancellable *cancellable G_GNUC_UNUSED)
{
  DirCheckWork *work = task_data;

  for (guint i = 0; i < work->entries->len; i++)
    {
      DirCheckEntry *entry = g_ptr_array_index (work->entries, i);

      if (g_file_test (entry->orig_directory, G_FILE_TEST_IS_DIR))
        {
          entry->action = DIR_ACTION_KEEP;
          continue;
        }

      g_autofree char *basename = g_path_get_basename (entry->orig_directory);
      g_autofree char *candidate = g_build_filename (work->instances_dir, basename, NULL);
      if (g_file_test (candidate, G_FILE_TEST_IS_DIR))
        {
          entry->action = DIR_ACTION_MIGRATE;
          entry->new_directory = g_steal_pointer (&candidate);
        }
      else if (path_contains (work->instances_dir, entry->orig_directory))
        {
          entry->action = DIR_ACTION_REMOVE;
        }
      else
        {
          entry->action = DIR_ACTION_KEEP;
        }
    }

  g_task_return_boolean (task, TRUE);
}

static void
on_dir_check_done (GObject      *source,
                   GAsyncResult *result,
                   gpointer      user_data G_GNUC_UNUSED)
{
  NuvashaLauncherInstanceManager *self = NUVASHALAUNCHER_INSTANCE_MANAGER (source);
  DirCheckWork *work = g_task_get_task_data (G_TASK (result));
  gboolean changed = FALSE;

  g_task_propagate_boolean (G_TASK (result), NULL);
  self->dir_check_in_flight = FALSE;

  if (self->instances != NULL && work != NULL)
    {
      for (guint i = 0; i < work->entries->len; i++)
        {
          DirCheckEntry *entry = g_ptr_array_index (work->entries, i);

          if (entry->action == DIR_ACTION_KEEP)
            continue;

          NuvashaLauncherInstance *instance =
            nuvashalauncher_instance_manager_get_by_id (self, entry->id);
          if (instance == NULL)
            continue;

          g_autofree char *current_dir = instance_directory (instance);
          if (g_strcmp0 (current_dir, entry->orig_directory) != 0)
            continue;

          if (entry->action == DIR_ACTION_MIGRATE)
            {
              g_autoptr (GError) error = NULL;
              if (!instance_directory_is_used (self, instance, entry->new_directory) &&
                  nuvashalauncher_instance_set_directory (instance, entry->new_directory, &error))
                {
                  changed = TRUE;
                  g_debug ("migrated instance directory to: %s", entry->new_directory);
                }
            }
          else if (entry->action == DIR_ACTION_REMOVE)
            {
              guint position = 0;
              if (g_list_store_find (self->instances, instance, &position))
                {
                                  g_list_store_remove (self->instances, position);
                  changed = TRUE;
                  g_debug ("removed instance whose directory disappeared: %s",
                           entry->orig_directory);
                }
            }
        }

      if (changed)
        {
          g_autoptr (GError) error = NULL;
          if (!nuvashalauncher_instance_manager_save (self, &error))
            g_warning ("could not persist instance directory changes: %s",
                       error->message);
        }
    }

  if (self->dir_check_again)
    {
      self->dir_check_again = FALSE;
      check_instance_directories_async (self);
    }
}

void
check_instance_directories_async (NuvashaLauncherInstanceManager *self)
{
  guint n_items;

  if (self == NULL || self->instances == NULL)
    return;

  if (self->dir_check_in_flight)
    {
      self->dir_check_again = TRUE;
      return;
    }

  n_items = g_list_model_get_n_items (G_LIST_MODEL (self->instances));
  if (n_items == 0)
    return;

  DirCheckWork *work = g_new0 (DirCheckWork, 1);
  work->instances_dir = g_strdup (self->instances_dir);
  work->entries = g_ptr_array_new_full (n_items, dir_check_entry_free);

  for (guint i = 0; i < n_items; i++)
    {
      g_autoptr (NuvashaLauncherInstance) instance =
        g_list_model_get_item (G_LIST_MODEL (self->instances), i);
      DirCheckEntry *entry = g_new0 (DirCheckEntry, 1);
      entry->id = g_strdup (nuvashalauncher_instance_get_id (instance));
      entry->orig_directory = instance_directory (instance);
      g_ptr_array_add (work->entries, entry);
    }

  self->dir_check_in_flight = TRUE;
  self->dir_check_again = FALSE;

  g_autoptr (GTask) task = g_task_new (self, NULL, on_dir_check_done, NULL);
  g_task_set_task_data (task, work, dir_check_work_free);
  g_task_run_in_thread (task, dir_check_worker_thread);
}

NuvashaLauncherTaskScope *
copy_tree_async (GFile *source, GFile *destination,
                 GAsyncReadyCallback callback, gpointer user_data)
{
  return nuvashalauncher_fs_copy_tree_async (source, destination, callback, user_data);
}

gboolean
copy_tree_finish (GAsyncResult *result, GError **error)
{
  return nuvashalauncher_fs_copy_tree_finish (result, error);
}
