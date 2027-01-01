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

static char *
instance_name_key (const char *name)
{
  g_autofree char *normalized = nuvashalauncher_instance_normalize_name (name);
  return g_utf8_casefold (normalized, -1);
}

/* The display name is also the automatically chosen directory name. Do not
 * silently turn a name that cannot be a directory component into another
 * name; the user should fix it instead. */
static const char *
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

char *
instance_checked_name (const char *name, GError **error)
{
  g_autofree char *normalized = nuvashalauncher_instance_normalize_name (name);
  g_autofree char *safe = nuvashalauncher_instance_sanitize_display_name (normalized);
  if (*normalized != '\0' && g_str_equal (normalized, safe))
    return g_steal_pointer (&normalized);

  const char *forbidden = instance_name_forbidden_character (normalized);
  if (forbidden != NULL)
    g_set_error (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                 NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                 _("Instances cannot contain %s in their name"), forbidden);
  else
    g_set_error_literal (error, NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR,
                         NUVASHALAUNCHER_INSTANCE_MANAGER_ERROR_INVALID_PATH,
                         *normalized == '\0' ? _("the instance name is empty")
                                             : _("the instance name cannot be used as a directory name"));
  return NULL;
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
      if (other == except)
        continue;
      if (other->name_key == NULL)
        other->name_key = g_utf8_casefold (other->name, -1);
      if (g_str_equal (wanted, other->name_key))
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

  for (guint suffix = 1; ; suffix++)
    {
      char suffix_buf[32];
      g_snprintf (suffix_buf, sizeof (suffix_buf), " %u", suffix);
      gsize room = NUVASHALAUNCHER_INSTANCE_MAX_NAME_CHARS - strlen (suffix_buf);
      g_autofree char *prefix = g_utf8_substring (name, 0, MIN ((glong) room, g_utf8_strlen (name, -1)));
      g_autofree char *candidate = g_strconcat (g_strchomp (prefix), suffix_buf, NULL);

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
      const char *other_directory = other->directory;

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
      const char *other_name = other->name;
      const char *other_directory = other->directory;

      /* A move must also stay outside its own source tree. */
      if (path_contains (path, other_directory) ||
          path_contains (other_directory, path))
        {
          if (other != moved && g_strcmp0 (path, other_directory) == 0)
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

  g_clear_pointer (&self->preserved_external_dirs, g_ptr_array_unref);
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

  g_signal_new ("save-failed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                NULL, NULL, NULL, G_TYPE_NONE, 0);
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
      g_signal_connect_object (self->instances_monitor, "changed",
                               G_CALLBACK (on_instances_dir_changed), self, 0);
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

static gboolean
prepare_instance_icon (NuvashaLauncherInstanceManager *self,
                       NuvashaLauncherInstance        *instance,
                       const char                     *icon)
{
  gboolean created_icon = FALSE;
  if (!g_file_test (icon, G_FILE_TEST_IS_REGULAR))
    {
      if (self->deferred_save)
        instance->pending_default_icon = TRUE;
      else
        created_icon = instance_manager_write_icon (self->data_dir, icon);
    }
  if (created_icon || instance->pending_default_icon || g_file_test (icon, G_FILE_TEST_IS_REGULAR))
    nuvashalauncher_instance_set_string (instance, "icon", icon, NULL);

  /* Only remove a newly written icon if saving the instance fails. */
  return created_icon;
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
  g_autofree char *checked = instance_checked_name (name, error);
  if (checked == NULL)
    return NULL;
  g_autofree char *normalized_name = unique_instance_name (self, checked);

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

  g_autofree char *icon = g_build_filename (path, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
  gboolean created_icon = prepare_instance_icon (self, instance, icon);

  g_list_store_append (self->instances, instance);

  if (!nuvashalauncher_instance_manager_save (self, error))
    {
      /* Nothing on disk lists the instance, so nothing lists it here. */
      g_list_store_remove (self->instances,
                           g_list_model_get_n_items (G_LIST_MODEL (self->instances)) - 1);
      if (created_dir)
        nuvashalauncher_fs_remove_tree (path);
      else if (created_icon)
        nuvashalauncher_fs_unlink (icon, NULL);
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

  if (!nuvashalauncher_desktop_shortcut_cleanup (id))
    {
      g_message ("Some desktop shortcuts could not be removed");
      g_object_set_data (G_OBJECT (instance), "shortcuts-pending", GINT_TO_POINTER (TRUE));
    }

  return TRUE;
}

typedef enum {
  DIR_ACTION_KEEP,
  DIR_ACTION_MIGRATE,
  DIR_ACTION_UNAVAILABLE,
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

static char *
unique_instance_directory (const char *parent, const char *id)
{
  g_autoptr (GDir) dir = g_dir_open (parent, 0, NULL);
  g_autofree char *match = NULL;
  const char *name;
  while (dir && (name = g_dir_read_name (dir)))
    {
      if (*name == '.')
        continue;
      g_autofree char *path = g_build_filename (parent, name, NULL);
      if (!instance_directory_matches_id (path, id))
        continue;
      if (match)
        return NULL;
      match = g_steal_pointer (&path);
    }
  return g_steal_pointer (&match);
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

      g_autofree char *candidate = unique_instance_directory (work->instances_dir, entry->id);
      if (candidate)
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
          entry->action = DIR_ACTION_UNAVAILABLE;
        }
    }

  g_task_return_boolean (task, TRUE);
}

static void
mark_disconnected (NuvashaLauncherInstanceManager *self, NuvashaLauncherInstance *instance)
{
  if (instance->unavailable || nuvashalauncher_instance_has_file_changes (instance) ||
      nuvashalauncher_instance_is_updating_modpack (instance))
    return;
  g_autofd int lock = nuvashalauncher_instance_lock_directory (instance, NULL);
  guint position;
  if (lock < 0 || !g_list_store_find (self->instances, instance, &position))
    return;
  instance->unavailable = TRUE;
  g_list_model_items_changed (G_LIST_MODEL (self->instances), position, 1, 1);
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

          if (entry->action == DIR_ACTION_UNAVAILABLE)
            mark_disconnected (self, instance);
          else if (entry->action == DIR_ACTION_MIGRATE)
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
      if (instance->unavailable)
        continue;
      DirCheckEntry *entry = g_new0 (DirCheckEntry, 1);
      entry->id = g_strdup (nuvashalauncher_instance_get_id (instance));
      entry->orig_directory = instance_directory (instance);
      g_ptr_array_add (work->entries, entry);
    }

  self->dir_check_in_flight = TRUE;
  self->dir_check_again = FALSE;

  nuvashalauncher_task_scope_run_worker (
    nuvashalauncher_task_scope_new (self, NULL, on_dir_check_done, NULL),
    dir_check_worker_thread, work, dir_check_work_free);
}
