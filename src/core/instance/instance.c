/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* NuvashaLauncherInstance: instance data with validation and JSON serialization. */

#define _GNU_SOURCE

#include "instance.h"
#include "util/fs.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

/* Default JVM arguments of a new instance: none. The version document
 * already carries the heap the game needs, and a guess that is wrong for
 * a machine the user never asked about is worse than nothing. */
#define DEFAULT_JVM_ARGS ""


#include "instance-private.h"

G_DEFINE_TYPE (NuvashaLauncherInstance, nuvashalauncher_instance, G_TYPE_OBJECT)

enum
{
  PROP_0,
  PROP_ID,
  PROP_NAME,
  PROP_DIRECTORY,
  PROP_MINECRAFT_VERSION,
  PROP_LOADER,
  PROP_LOADER_VERSION,
  PROP_ICON,
  PROP_JAVA_PATH,
  PROP_JVM_ARGS,
  PROP_MEMORY_MIB,
  PROP_MIN_MEMORY_MIB,
  PROP_PERMGEN_MIB,
  PROP_ACCOUNT_ID,
  PROP_GAME_WIDTH,
  PROP_GAME_HEIGHT,
  PROP_GAME_FULLSCREEN,
  PROP_USE_DEDICATED_GPU,
  PROP_USE_GAMEMODE,
  PROP_USE_MANGOHUD,
  PROP_PLAY_SECONDS,
  PROP_LAST_PLAYED_AT,
  PROP_CREATED_AT,
  PROP_LAUNCH_COUNT,
  PROP_CRASH_COUNT,
  PROP_MODPACK_NAME,
  PROP_MODPACK_SUMMARY,
  PROP_MODPACK_VERSION_ID,
  PROP_UPDATING_MODPACK,
  N_PROPS
};

static GParamSpec *properties[N_PROPS];

NuvashaLauncherInstance *
nuvashalauncher_instance_new (const char  *id,
                  const char  *name,
                  const char  *directory,
                  const char  *minecraft_version,
                  NuvashaLauncherLoader    loader,
                  GError     **error)
{
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  g_autofree char *generated_id = NULL;
  g_autofree char *canonical = NULL;

  if (directory == NULL || !g_path_is_absolute (directory))
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "instance directory must be an absolute path");
      return NULL;
    }

  if (nuvashalauncher_loader_to_string (loader) == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_INSTANCE_ERROR, NUVASHALAUNCHER_INSTANCE_ERROR_INVALID,
                   "unknown mod loader");
      return NULL;
    }

  canonical = g_canonicalize_filename (directory, NULL);

  if (id == NULL)
    {
      generated_id = g_uuid_string_random ();
      id = generated_id;
    }

  g_autofree char *normalized_name = nuvashalauncher_instance_normalize_name (name);
  NuvashaLauncherInstance *self =
    g_object_new (NUVASHALAUNCHER_TYPE_INSTANCE,
                  "id", id,
                  "name", normalized_name,
                  "directory", canonical,
                  "minecraft-version", minecraft_version,
                  "loader", loader,
                  NULL);

  if (!nuvashalauncher_instance_validate (self, error))
    {
      g_object_unref (self);
      return NULL;
    }

  return self;
}

const char *
nuvashalauncher_instance_get_id (NuvashaLauncherInstance *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), NULL);

  return self->id;
}

GHashTable *
nuvashalauncher_instance_get_components (NuvashaLauncherInstance *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_INSTANCE (self), NULL);

  return self->components;
}

/* Returns an allocated copy of an empty string as NULL: the nullable
 * fields use NULL, not "", for "not set". */
static char *
optional_string (const char *value)
{
  if (value == NULL || value[0] == '\0')
    return NULL;

  return g_strdup (value);
}

static void
nuvashalauncher_instance_set_property (GObject      *object,
                           guint         prop_id,
                           const GValue *value,
                           GParamSpec   *pspec)
{
  NuvashaLauncherInstance *self = NUVASHALAUNCHER_INSTANCE (object);

  switch (prop_id)
    {
    case PROP_ID:
      g_free (self->id);
      self->id = g_value_dup_string (value);
      break;

    case PROP_NAME:
      {
        g_autofree char *normalized =
          nuvashalauncher_instance_normalize_name (g_value_get_string (value));
        g_free (self->name);
        self->name = g_steal_pointer (&normalized);
      }
      break;

    case PROP_DIRECTORY:
      g_free (self->directory);
      self->directory = g_value_dup_string (value);
      break;

    case PROP_MINECRAFT_VERSION:
      g_free (self->minecraft_version);
      self->minecraft_version = g_value_dup_string (value);
      if (self->components != NULL)
        {
          if (self->minecraft_version != NULL)
            g_hash_table_replace (self->components, g_strdup ("net.minecraft"),
                                  g_strdup (self->minecraft_version));
          else
            g_hash_table_remove (self->components, "net.minecraft");
        }
      break;

    case PROP_LOADER:
      if (self->components != NULL)
        {
          g_hash_table_remove (self->components,
                               "net.fabricmc.fabric-loader");
          g_hash_table_remove (self->components, "net.minecraftforge");
          g_hash_table_remove (self->components,
                               "net.neoforged.neoforge");
          g_hash_table_remove (self->components, "org.quiltmc.quilt-loader");
        }
      self->loader = g_value_get_enum (value);
      if (self->components != NULL && self->loader_version != NULL)
        {
          const char *component = NULL;

          if (self->loader == NUVASHALAUNCHER_LOADER_FABRIC)
            component = "net.fabricmc.fabric-loader";
          else if (self->loader == NUVASHALAUNCHER_LOADER_FORGE)
            component = "net.minecraftforge";
          else if (self->loader == NUVASHALAUNCHER_LOADER_NEOFORGE)
            component = "net.neoforged.neoforge";
          else if (self->loader == NUVASHALAUNCHER_LOADER_QUILT)
            component = "org.quiltmc.quilt-loader";

          if (component != NULL)
            g_hash_table_replace (self->components, g_strdup (component),
                                  g_strdup (self->loader_version));
        }
      break;

    case PROP_LOADER_VERSION:
      g_free (self->loader_version);
      self->loader_version = optional_string (g_value_get_string (value));
      if (self->components != NULL)
        {
          const char *component = NULL;

          if (self->loader == NUVASHALAUNCHER_LOADER_FABRIC)
            component = "net.fabricmc.fabric-loader";
          else if (self->loader == NUVASHALAUNCHER_LOADER_FORGE)
            component = "net.minecraftforge";
          else if (self->loader == NUVASHALAUNCHER_LOADER_NEOFORGE)
            component = "net.neoforged.neoforge";
          else if (self->loader == NUVASHALAUNCHER_LOADER_QUILT)
            component = "org.quiltmc.quilt-loader";

          if (component != NULL)
            {
              if (self->loader_version != NULL)
                g_hash_table_replace (self->components, g_strdup (component),
                                      g_strdup (self->loader_version));
              else
                g_hash_table_remove (self->components, component);
            }
        }
      break;

    case PROP_ICON:
      g_free (self->icon);
      self->icon = optional_string (g_value_get_string (value));
      break;

    case PROP_JAVA_PATH:
      g_free (self->java_path);
      self->java_path = optional_string (g_value_get_string (value));
      break;

    case PROP_JVM_ARGS:
      g_free (self->jvm_args);
      /* An instance with no arguments holds an empty string, never a
       * null. What is here is what gets serialized, and the parser
       * refuses a null, so storing one writes a file that cannot be read
       * back and the manager answers by quarantining every instance in
       * it. */
      self->jvm_args = g_strdup (g_value_get_string (value) != NULL
                                    ? g_value_get_string (value) : "");
      break;

    case PROP_MEMORY_MIB:
      self->memory_mib = g_value_get_uint (value);
      break;

    case PROP_MIN_MEMORY_MIB:
      self->min_memory_mib = g_value_get_uint (value);
      break;

    case PROP_PERMGEN_MIB:
      self->permgen_mib = g_value_get_uint (value);
      break;

    case PROP_ACCOUNT_ID:
      g_free (self->account_id);
      self->account_id = optional_string (g_value_get_string (value));
      break;

    case PROP_GAME_WIDTH:
      self->game_width = g_value_get_uint (value);
      break;

    case PROP_GAME_HEIGHT:
      self->game_height = g_value_get_uint (value);
      break;

    case PROP_GAME_FULLSCREEN:
      self->game_fullscreen = g_value_get_int (value);
      break;

    case PROP_USE_DEDICATED_GPU:
      self->use_dedicated_gpu = g_value_get_int (value);
      break;

    case PROP_USE_GAMEMODE:
      self->use_gamemode = g_value_get_int (value);
      break;

    case PROP_USE_MANGOHUD:
      self->use_mangohud = g_value_get_int (value);
      break;

    case PROP_PLAY_SECONDS:
      self->play_seconds = g_value_get_uint64 (value);
      break;

    case PROP_LAST_PLAYED_AT:
      self->last_played_at = g_value_get_int64 (value);
      break;

    case PROP_CREATED_AT:
      self->created_at = g_value_get_int64 (value);
      break;

    case PROP_LAUNCH_COUNT:
      self->launch_count = g_value_get_uint (value);
      break;

    case PROP_CRASH_COUNT:
      self->crash_count = g_value_get_uint (value);
      break;

    case PROP_MODPACK_NAME:
      g_free (self->modpack_name);
      self->modpack_name = optional_string (g_value_get_string (value));
      break;

    case PROP_MODPACK_SUMMARY:
      g_free (self->modpack_summary);
      self->modpack_summary = optional_string (g_value_get_string (value));
      break;

    case PROP_MODPACK_VERSION_ID:
      g_free (self->modpack_version_id);
      self->modpack_version_id = optional_string (g_value_get_string (value));
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_instance_get_property (GObject    *object,
                           guint       prop_id,
                           GValue     *value,
                           GParamSpec *pspec)
{
  NuvashaLauncherInstance *self = NUVASHALAUNCHER_INSTANCE (object);

  switch (prop_id)
    {
    case PROP_ID:
      g_value_set_string (value, self->id);
      break;

    case PROP_NAME:
      g_value_set_string (value, self->name);
      break;

    case PROP_DIRECTORY:
      g_value_set_string (value, self->directory);
      break;

    case PROP_MINECRAFT_VERSION:
      g_value_set_string (value, self->minecraft_version);
      break;

    case PROP_LOADER:
      g_value_set_enum (value, self->loader);
      break;

    case PROP_LOADER_VERSION:
      g_value_set_string (value, self->loader_version);
      break;

    case PROP_ICON:
      g_value_set_string (value, self->icon);
      break;

    case PROP_JAVA_PATH:
      g_value_set_string (value, self->java_path);
      break;

    case PROP_JVM_ARGS:
      g_value_set_string (value, self->jvm_args);
      break;

    case PROP_MEMORY_MIB:
      g_value_set_uint (value, self->memory_mib);
      break;

    case PROP_MIN_MEMORY_MIB:
      g_value_set_uint (value, self->min_memory_mib);
      break;

    case PROP_PERMGEN_MIB:
      g_value_set_uint (value, self->permgen_mib);
      break;

    case PROP_ACCOUNT_ID:
      g_value_set_string (value, self->account_id);
      break;

    case PROP_GAME_WIDTH:
      g_value_set_uint (value, self->game_width);
      break;

    case PROP_GAME_HEIGHT:
      g_value_set_uint (value, self->game_height);
      break;

    case PROP_GAME_FULLSCREEN:
      g_value_set_int (value, self->game_fullscreen);
      break;

    case PROP_USE_DEDICATED_GPU:
      g_value_set_int (value, self->use_dedicated_gpu);
      break;

    case PROP_USE_GAMEMODE:
      g_value_set_int (value, self->use_gamemode);
      break;

    case PROP_USE_MANGOHUD:
      g_value_set_int (value, self->use_mangohud);
      break;

    case PROP_PLAY_SECONDS:
      g_value_set_uint64 (value, self->play_seconds);
      break;

    case PROP_LAST_PLAYED_AT:
      g_value_set_int64 (value, self->last_played_at);
      break;

    case PROP_CREATED_AT:
      g_value_set_int64 (value, self->created_at);
      break;

    case PROP_LAUNCH_COUNT:
      g_value_set_uint (value, self->launch_count);
      break;

    case PROP_CRASH_COUNT:
      g_value_set_uint (value, self->crash_count);
      break;

    case PROP_MODPACK_NAME:
      g_value_set_string (value, self->modpack_name);
      break;

    case PROP_MODPACK_SUMMARY:
      g_value_set_string (value, self->modpack_summary);
      break;

    case PROP_UPDATING_MODPACK:
      g_value_set_boolean (value, nuvashalauncher_instance_is_updating_modpack (self));
      break;

    case PROP_MODPACK_VERSION_ID:
      g_value_set_string (value, self->modpack_version_id);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_instance_finalize (GObject *object)
{
  NuvashaLauncherInstance *self = NUVASHALAUNCHER_INSTANCE (object);

  g_free (self->id);
  g_free (self->name);
  g_free (self->directory);
  g_free (self->minecraft_version);
  g_free (self->loader_version);
  g_free (self->icon);
  g_free (self->java_path);
  g_free (self->jvm_args);
  g_free (self->account_id);
  g_free (self->modpack_name);
  g_free (self->modpack_summary);
  g_free (self->modpack_version_id);
  g_clear_pointer (&self->components, g_hash_table_unref);

  G_OBJECT_CLASS (nuvashalauncher_instance_parent_class)->finalize (object);
}

static void
nuvashalauncher_instance_class_init (NuvashaLauncherInstanceClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->set_property = nuvashalauncher_instance_set_property;
  object_class->get_property = nuvashalauncher_instance_get_property;
  object_class->finalize = nuvashalauncher_instance_finalize;

  properties[PROP_ID] =
    g_param_spec_string ("id", "Id", "Unique instance id",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY |
                         G_PARAM_STATIC_STRINGS);

  properties[PROP_NAME] =
    g_param_spec_string ("name", "Name", "Display name",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  /* Settable, because an instance can be moved to another directory; the
   manager does the moving and the saving around it. */
  properties[PROP_DIRECTORY] =
    g_param_spec_string ("directory", "Directory",
                         "Absolute instance directory",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MINECRAFT_VERSION] =
    g_param_spec_string ("minecraft-version", "Minecraft version",
                         "Minecraft version to run",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_LOADER] =
    g_param_spec_enum ("loader", "Loader", "Mod loader",
                       nuvashalauncher_loader_get_type (),
                       NUVASHALAUNCHER_LOADER_VANILLA,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_LOADER_VERSION] =
    g_param_spec_string ("loader-version", "Loader version",
                         "Mod loader version, or NULL",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_ICON] =
    g_param_spec_string ("icon", "Icon",
                         "Icon name or path, or NULL",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_JAVA_PATH] =
    g_param_spec_string ("java-path", "Java path",
                         "Java executable, or NULL for the automatic choice",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_JVM_ARGS] =
    g_param_spec_string ("jvm-args", "JVM arguments",
                         "Command line arguments passed to the JVM",
                         DEFAULT_JVM_ARGS,
                          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MEMORY_MIB] =
    g_param_spec_uint ("memory-mib", "Maximum memory (MiB)",
                       "Maximum JVM heap memory in MiB (0 for global default)",
                       0, 1048576, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MIN_MEMORY_MIB] =
    g_param_spec_uint ("min-memory-mib", "Minimum memory (MiB)",
                       "Minimum JVM heap memory (-Xms) in MiB (0 for global default)",
                       0, 1048576, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_PERMGEN_MIB] =
    g_param_spec_uint ("permgen-mib", "PermGen (MiB)",
                       "JVM PermGen size (-XX:MaxPermSize) in MiB (0 for global default)",
                       0, 4096, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_ACCOUNT_ID] =
    g_param_spec_string ("account-id", "Account ID",
                         "Bound account ID for this instance, or NULL to use the active account",
                         NULL,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_GAME_WIDTH] =
    g_param_spec_uint ("game-width", "Game window width",
                       "Game window width override (0 for global default)",
                       0, 7680, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_GAME_HEIGHT] =
    g_param_spec_uint ("game-height", "Game window height",
                       "Game window height override (0 for global default)",
                       0, 4320, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_GAME_FULLSCREEN] =
    g_param_spec_int ("game-fullscreen", "Game fullscreen",
                      "Game fullscreen override (-1 for global default, 0 windowed, 1 fullscreen)",
                      -1, 1, -1,
                      G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_USE_DEDICATED_GPU] =
    g_param_spec_int ("use-dedicated-gpu", "Use dedicated GPU",
                      "Dedicated GPU override (-1 for global default, 0 off, 1 on)",
                      -1, 1, -1,
                      G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_USE_GAMEMODE] =
    g_param_spec_int ("use-gamemode", "Use GameMode",
                      "GameMode override (-1 for global default, 0 off, 1 on)",
                      -1, 1, -1,
                      G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_USE_MANGOHUD] =
    g_param_spec_int ("use-mangohud", "Use MangoHud",
                      "MangoHud override (-1 for global default, 0 off, 1 on)",
                      -1, 1, -1,
                      G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_PLAY_SECONDS] =
    g_param_spec_uint64 ("play-seconds", "Play time (seconds)",
                         "Total time the instance has been played",
                         0, G_MAXINT64, 0,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_LAST_PLAYED_AT] =
    g_param_spec_int64 ("last-played-at", "Last played at",
                        "Unix timestamp when the instance was last played",
                        0, G_MAXINT64, 0,
                        G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_CREATED_AT] =
    g_param_spec_int64 ("created-at", "Created at",
                        "Unix timestamp when the instance was created",
                        0, G_MAXINT64, 0,
                        G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_LAUNCH_COUNT] =
    g_param_spec_uint ("launch-count", "Launch count",
                       "Number of times the instance was launched",
                       0, G_MAXUINT, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_CRASH_COUNT] =
    g_param_spec_uint ("crash-count", "Crash count",
                       "Number of times the instance crashed",
                       0, G_MAXUINT, 0,
                       G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MODPACK_NAME] =
    g_param_spec_string ("modpack-name", "Modpack name",
                         "Original modpack name, or NULL",
                         NULL, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MODPACK_SUMMARY] =
    g_param_spec_string ("modpack-summary", "Modpack summary",
                         "Original modpack summary, or NULL",
                         NULL, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_MODPACK_VERSION_ID] =
    g_param_spec_string ("modpack-version-id", "Modpack version ID",
                         "Original modpack version ID, or NULL",
                         NULL, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

  properties[PROP_UPDATING_MODPACK] =
    g_param_spec_boolean ("updating-modpack", NULL, NULL, FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);
}

static void
nuvashalauncher_instance_init (NuvashaLauncherInstance *self)
{
  /* Property defaults only apply to construct properties, so the JVM
   * arguments are set here. */
  self->jvm_args = g_strdup (DEFAULT_JVM_ARGS);
  self->memory_mib = 0;
  self->game_width = 0;
  self->game_height = 0;
  self->game_fullscreen = -1;
  self->use_dedicated_gpu = -1;
  self->use_gamemode = -1;
  self->use_mangohud = -1;
  self->loader = NUVASHALAUNCHER_LOADER_VANILLA;
  self->components = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                             g_free);
}

int
nuvashalauncher_instance_lock_directory (NuvashaLauncherInstance *self, GError **error)
{
  g_autofree char *directory = g_build_filename (g_get_user_runtime_dir (),
                                                 "nuvashalauncher-instance-locks", NULL);
  g_autofree char *key = g_compute_checksum_for_string (G_CHECKSUM_SHA256, self->directory, -1);
  if (!nuvashalauncher_fs_make_directory (directory, 0700, error))
    return -1;

  int fd = nuvashalauncher_fs_open_file_nofollow (
    directory, key, O_CREAT | O_RDWR | O_NONBLOCK, 0700, 0600, error);
  if (fd < 0)
    return -1;

  if (flock (fd, LOCK_EX | LOCK_NB) != 0)
    {
      int code = errno;
      close (fd);
      g_set_error (error, G_IO_ERROR,
                   code == EWOULDBLOCK ? G_IO_ERROR_BUSY : g_io_error_from_errno (code),
                   "cannot lock the instance: %s", g_strerror (code));
      return -1;
    }
  return fd;
}

gboolean
nuvashalauncher_instance_is_updating_modpack (NuvashaLauncherInstance *self)
{
  return self != NULL && g_object_get_data (G_OBJECT (self), "updating-modpack") != NULL;
}

void
nuvashalauncher_instance_set_updating_modpack (NuvashaLauncherInstance *self, gboolean updating)
{
  if (nuvashalauncher_instance_is_updating_modpack (self) == updating)
    return;
  g_object_set_data (G_OBJECT (self), "updating-modpack", GINT_TO_POINTER (updating));
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_UPDATING_MODPACK]);
}

gboolean
nuvashalauncher_instance_has_file_changes (NuvashaLauncherInstance *self)
{
  return g_object_get_data (G_OBJECT (self), "instance-file-changes") != NULL;
}

void
nuvashalauncher_instance_track_file_change (NuvashaLauncherInstance *self, gboolean starting)
{
  guint count = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (self), "instance-file-changes"));
  g_return_if_fail (starting || count > 0);
  g_object_set_data (G_OBJECT (self), "instance-file-changes",
                     GUINT_TO_POINTER (starting ? count + 1 : count - 1));
}

char *
nuvashalauncher_loader_version_normalize (NuvashaLauncherLoader loader,
                                          const char           *mc_version,
                                          const char           *loader_version)
{
  if (loader_version == NULL || loader_version[0] == '\0')
    return NULL;

  gboolean needs_prefix = (loader == NUVASHALAUNCHER_LOADER_FORGE) ||
                          (loader == NUVASHALAUNCHER_LOADER_NEOFORGE &&
                           g_strcmp0 (mc_version, "1.20.1") == 0);
  if (needs_prefix && mc_version != NULL && mc_version[0] != '\0')
    {
      g_autofree char *mc_dash = g_strconcat (mc_version, "-", NULL);
      if (!g_str_has_prefix (loader_version, mc_dash))
        return g_strconcat (mc_dash, loader_version, NULL);
    }
  return g_strdup (loader_version);
}

const char *
nuvashalauncher_loader_version_strip_mc (NuvashaLauncherLoader loader,
                                         const char           *mc_version,
                                         const char           *loader_version)
{
  if (loader_version == NULL || loader_version[0] == '\0' ||
      mc_version == NULL || mc_version[0] == '\0')
    return loader_version;

  if (loader == NUVASHALAUNCHER_LOADER_FORGE || loader == NUVASHALAUNCHER_LOADER_NEOFORGE)
    {
      gsize mc_len = strlen (mc_version);
      if (strncmp (loader_version, mc_version, mc_len) == 0 &&
          loader_version[mc_len] == '-' && loader_version[mc_len + 1] != '\0')
        return loader_version + mc_len + 1;
    }
  return loader_version;
}
