/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Automated, deterministic screenshot and showcase-video frame capture tool
 * for Nuvasha Launcher. Drives the real GTK 4 / libadwaita UI against an
 * isolated, seeded temporary XDG directory so both light and dark captures are
 * pixel-aligned and never touch the user's real launcher data. */

#define _POSIX_C_SOURCE 200809L

#include "capture-art.h"
#include "content/content-files.h"
#include "content/content-browser-model.h"
#include "download/download-private.h"
#include "loaders/loaders.h"
#include "minecraft/minecraft-versions.h"
#include "accounts/accounts.h"
#include "instance/instance-components.h"
#include "dialogs/modpack/download-modpack-dialog-private.h"
#include "widgets/modrinth-browser-ui.h"
#include "widgets/icons.h"
#include "widgets/ui-feedback.h"
#include "util/fs.h"
#include "instance/instance-manager.h"
#include "instance/instance-manager-private.h"
#include "launcher/launcher-private.h"
#include "minecraft/nbt.h"
#include "pages/content/content-page-private.h"
#include "pages/instance/instance-page-private.h"
#include "users/skin-view.h"
#include "users/skin-view-private.h"
#include "users/users-popover-private.h"
#include "users/users-popover-skin-private.h"
#include "window/main-window-private.h"

#include <adwaita.h>
#include <cairo.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_surface_t, cairo_surface_destroy)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_t, cairo_destroy)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_pattern_t, cairo_pattern_destroy)

typedef enum {
  CAPTURE_MODE_SCREENSHOTS,
  CAPTURE_MODE_SHOWCASE
} CaptureMode;

typedef struct {
  CaptureMode mode;
  gboolean dark;
  char *out_dir;
  int fps;

  char *tmp_root;
  AdwApplication *app;
  NuvashaLauncherMainWindow *win;
  NuvashaLauncherInstance *survival;
  NuvashaLauncherUsersPopover *users_popover;
  GtkImage *skin_avatar;
  cairo_surface_t *wallpaper;
  int wallpaper_w;
  int wallpaper_h;
  gboolean wallpaper_dark;
  NuvashaLauncherAccount *account;
  char *preview_skin_path;
  char *preview_cape_path;
  GPtrArray *demo_icons;
  GtkPopover *active_popover;
  GtkWidget *active_popover_anchor;
  GskRenderer *renderer;

  cairo_surface_t *frame;
  int exit_code;
} CaptureApp;

static void
drain_events (void)
{
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
}

static void
wait_ms (guint ms)
{
  gint64 deadline = g_get_monotonic_time () + (gint64) ms * 1000;

  while (g_get_monotonic_time () < deadline)
    {
      while (g_main_context_pending (NULL))
        g_main_context_iteration (NULL, FALSE);
      g_usleep (5000);
    }
  drain_events ();
}

static GtkWidget *
find_widget_by_type (GtkWidget *root, GType type)
{
  if (root == NULL)
    return NULL;
  if (G_TYPE_CHECK_INSTANCE_TYPE (root, type))
    return root;

  for (GtkWidget *child = gtk_widget_get_first_child (root);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_widget_by_type (child, type);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static void
seed_survival_worlds_and_servers (const char *instance_dir, GPtrArray *icons)
{
  g_autofree char *saves_dir = g_build_filename (instance_dir, "saves", NULL);
  g_mkdir_with_parents (saves_dir, 0755);

  struct {
    const char *folder;
    const char *name;
    gint32 game_type;
    gint64 seed;
    gint64 last_played_ms;
    int icon_style;
  } worlds[] = {
    { "survival", "Survival", 0, 282702026, 1796850000000LL, 0 },
    { "new-world", "New World", 0, 121401610, 1796780000000LL, 1 },
    { "redstone-testing", "Redstone Testing", 1, 420028, 1796700000000LL, 2 },
    { "creative", "Creative", 1, 777405, 1796600000000LL, 3 },
    { "hardcore", "Hardcore", 0, 915780, 1796500000000LL, 4 },
    { "test-world", "Test World", 1, 20261209, 1796400000000LL, 5 },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (worlds); i++)
    {
      g_autofree char *wdir = g_build_filename (saves_dir, worlds[i].folder, NULL);
      g_autofree char *level_dat = g_build_filename (wdir, NUVASHALAUNCHER_WORLD_LEVEL_FILE, NULL);
      g_autofree char *icon_png = g_build_filename (wdir, NUVASHALAUNCHER_WORLD_ICON_FILE, NULL);
      g_mkdir_with_parents (wdir, 0755);

      capture_write_world (icon_png, worlds[i].icon_style);

      g_autoptr (NuvashaLauncherNbtTag) root =
        nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
      NuvashaLauncherNbtTag *data =
        nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "Data");
      nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_string ("LevelName", worlds[i].name));
      nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_int ("GameType", worlds[i].game_type));
      nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_long ("LastPlayed", worlds[i].last_played_ms));
      nuvashalauncher_nbt_compound_set (data, nuvashalauncher_nbt_new_long ("RandomSeed", worlds[i].seed));
      nuvashalauncher_nbt_compound_set (root, data);
      nuvashalauncher_nbt_write_file (root, level_dat, TRUE, NULL);
    }

  const struct {
    const char *name;
    const char *ip;
  } servers[] = {
    { "Local Server", "localhost:25565" },
    { "Friends SMP", "smp.example.net" },
    { "Creative", "creative.example.net" },
    { "Minigames", "play.example.org" },
    { "Modded SMP", "modded.example.net" },
    { "Skyblock", "sky.example.org" },
  };

  g_autoptr (NuvashaLauncherNbtTag) sroot =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  NuvashaLauncherNbtTag *slist =
    nuvashalauncher_nbt_new_list ("servers", NUVASHALAUNCHER_NBT_COMPOUND);

  for (gsize i = 0; i < G_N_ELEMENTS (servers); i++)
    {
      g_autofree char *raw = NULL;
      gsize raw_len = 0;
      g_autofree char *b64 = NULL;

      if (!g_file_get_contents (g_ptr_array_index (icons, 6 + i), &raw, &raw_len, NULL))
        g_error ("Could not read demo server icon");
      b64 = g_base64_encode ((const guchar *) raw, raw_len);

      NuvashaLauncherNbtTag *entry =
        nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, NULL);
      nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_string ("name", servers[i].name));
      nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_string ("ip", servers[i].ip));
      nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_byte ("acceptTextures", 1));
      if (b64 != NULL)
        nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_string ("icon", b64));
      g_ptr_array_add (slist->v_list.items, entry);
    }

  nuvashalauncher_nbt_compound_set (sroot, slist);
  g_autofree char *servers_dat = g_build_filename (instance_dir, NUVASHALAUNCHER_SERVERS_FILE, NULL);
  nuvashalauncher_nbt_write_file (sroot, servers_dat, FALSE, NULL);
}

static void
seed_survival_logs (CaptureApp *cap)
{
  if (cap->survival == NULL)
    return;

  const char *id = nuvashalauncher_instance_get_id (cap->survival);
  NuvashaLauncher *launcher = window_launcher (cap->win, id);
  if (launcher == NULL)
    return;

  g_autofree char *version = nuvashalauncher_instance_component_get_version (
    cap->survival, NUVASHALAUNCHER_COMPONENT_MINECRAFT);
  log_launch_header (launcher, version, FALSE);
  NuvashaLauncherLoader loader;
  g_autofree char *release = NULL;
  g_object_get (cap->survival, "loader", &loader, "loader-version", &release, NULL);
  if (release)
    log_loader_fetch (launcher, nuvashalauncher_loader_display_name (loader), release, version);

  g_autoptr (GPtrArray) mods = g_ptr_array_new ();
  g_ptr_array_add (mods, "fabric-api-0.114.0+1.21.4.jar");
  g_ptr_array_add (mods, "ferritecore-7.1.1-fabric.jar");
  g_ptr_array_add (mods, "iris-fabric-1.8.1+mc1.21.4.jar" NUVASHALAUNCHER_CONTENT_DISABLED_SUFFIX);
  g_ptr_array_add (mods, "lithium-fabric-0.14.7+mc1.21.4.jar");
  log_launch_mods (launcher, mods);
  log_java_runtime (launcher, NULL, 21, "/usr/lib/jvm/java-21-openjdk/bin/java", NULL, 854, 480, FALSE);
  log_process_id (launcher, "48219");
  flush_log_batch (launcher);
}

static void
cache_metadata (const char *url, const char *json)
{
  DownloadRequest request = { .url = (char *) url };
  g_autofree char *path = nuvashalauncher_download_api_cache_path (&request);
  g_autofree char *directory = g_path_get_dirname (path);
  g_autofree char *encoded = nuvashalauncher_download_cache_encode (json, NULL, NULL);
  if (g_mkdir_with_parents (directory, 0755) != 0 || !g_file_set_contents (path, encoded, -1, NULL))
    g_error ("Could not seed the demo version catalog");
}

/* Use the real list factory with verified open-source Modrinth projects.
 * Icons are fetched by capture-media.sh at generation time (with local
 * fallback when offline) so light and dark themes stay identical. */
static void
populate_catalog (GListStore *store, gboolean packs)
{
  static const struct {
    const char *slug;
    const char *name;
    const char *description;
    const char *fallback;
  } projects[][7] = {
    {
      { "fabric-api", "Fabric API", "Lightweight and modular API providing common hooks and intercompatibility measures utilized by mods using the Fabric toolchain.", "gear.png" },
      { "lithium", "Lithium", "No-compromises game logic optimization mod, useful for both single-player games and multi-player servers.", "crystals.png" },
      { "iris", "Iris Shaders", "A modern shader pack loader for Minecraft intended to be compatible with existing OptiFine shader packs", "sun.png" },
      { "modmenu", "Mod Menu", "Adds a mod menu to view the list of mods you have installed.", "book.png" },
      { "ferrite-core", "FerriteCore", "Memory usage optimizations", "shield.png" },
      { "appleskin", "AppleSkin", "Food/hunger-related HUD improvements", "heart.png" },
      { "immediatelyfast", "ImmediatelyFast", "Speed up immediate mode rendering in Minecraft", "flame.png" }
    },
    {
      { "fabulously-optimized", "Fabulously Optimized", "Beautiful graphics, speedy performance and familiar features in a simple package.", "sun.png" },
      { "vanilla-perfected", "Vanilla Perfected", "A compilation of Vanilla Plus mods & packs to perfect the Minecraft experience without drifting too far from the feel of the base game!", "sprout.png" },
      { "additive", "Additive", "A modern, open-source alternative to OptiFine for Fabric", "crystals.png" },
      { "adrenaline", "Adrenaline", "A lightweight, open-source performance modpack for Fabric", "flame.png" },
      { "create_plus", "Create+", "A simple, optimized, Vanilla+ pack, with the special exception of Create (and its addons).", "gear.png" },
      { "remarkably", "Remarkably Optimized", "A performance mod pack to save your computer from doubling as a starchy spud with a remarkably optimized collection of mods!", "mountains.png" },
      { "aged", "Aged", "realistic / medieval / progression based modpack for Fabric 1.21.1", "castle.png" }
    }
  };
  const char *fetched_dir = g_getenv ("CAPTURE_CATALOG_ICONS_DIR");
  g_autofree char *cache = nuvashalauncher_icon_cache_directory ();
  g_mkdir_with_parents (cache, 0755);
  g_list_store_remove_all (store);
  for (guint i = 0; i < G_N_ELEMENTS (projects[0]); i++)
    {
      g_autofree char *url = g_strdup_printf ("https://catalog.example/%d/%s.png", packs, projects[packs][i].slug);
      g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA256, url, -1);
      g_autofree char *icon = g_strdup_printf ("%s/%s.png", cache, hash);
      g_autofree char *fetched = fetched_dir
        ? g_strdup_printf ("%s/%s.png", fetched_dir, projects[packs][i].slug)
        : NULL;
      g_autofree char *source = (fetched && g_file_test (fetched, G_FILE_TEST_IS_REGULAR))
        ? g_steal_pointer (&fetched)
        : g_build_filename (g_get_user_data_dir (), "nuvashalauncher",
                            "icons", projects[packs][i].fallback, NULL);
      g_unlink (icon);
      if (link (source, icon) != 0)
        {
          g_autoptr (GFile) src_f = g_file_new_for_path (source);
          g_autoptr (GFile) dst_f = g_file_new_for_path (icon);
          if (!nuvashalauncher_fs_copy_file (src_f, dst_f, G_FILE_COPY_OVERWRITE, NULL, NULL))
            g_error ("Cannot seed catalog icon %s", source);
        }
      NuvashaLauncherCatalogProject project = {
        .project_id = hash,
        .title = (char *) projects[packs][i].name,
        .description = (char *) projects[packs][i].description,
        .icon_url = url,
      };
      g_autoptr (NuvashaLauncherModrinthRowItem) item =
        nuvashalauncher_modrinth_row_item_new (&project, FALSE);
      g_list_store_append (store, item);
    }
}

static void
seed_demo_data (CaptureApp *cap)
{
  g_autofree char *data = g_build_filename (cap->tmp_root, "data", NULL);
  g_autofree char *config = g_build_filename (cap->tmp_root, "config", NULL);
  g_autofree char *cache = g_build_filename (cap->tmp_root, "cache", NULL);
  g_autofree char *skins_dir = g_build_filename (data, "nuvashalauncher", "skins", NULL);

  g_mkdir_with_parents (data, 0755);
  g_mkdir_with_parents (config, 0755);
  g_mkdir_with_parents (cache, 0755);
  g_mkdir_with_parents (skins_dir, 0755);

  g_autofree char *secrets = g_build_filename (cap->tmp_root, "secrets.json", NULL);
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE_FILE", secrets, TRUE);
  g_setenv ("XDG_DATA_HOME", data, TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);

  cache_metadata (NUVASHALAUNCHER_VERSION_MANIFEST_URL,
                  "{\"latest\":{\"release\":\"1.21.4\",\"snapshot\":\"1.21.4\"},"
                  "\"versions\":[{\"id\":\"1.21.4\",\"type\":\"release\","
                  "\"url\":\"https://catalog.example/version.json\","
                  "\"sha1\":\"0000000000000000000000000000000000000000\","
                  "\"releaseTime\":\"2024-12-03T10:12:57Z\"}]}");
  cache_metadata (NUVASHALAUNCHER_FABRIC_META_URL "/versions/loader/1.21.4",
                  "[{\"loader\":{\"version\":\"0.16.10\",\"stable\":true}}]");

  const char *skins[] = { "Main.png", "Winter.png", "Nether.png", "Builder.png", "Classic.png" };
  for (guint i = 0; i < G_N_ELEMENTS (skins); i++)
    {
      g_autofree char *path = g_build_filename (skins_dir, skins[i], NULL);
      capture_write_skin (path, i);
      if (i == 0)
        cap->preview_skin_path = g_strdup (path);
    }
  cap->preview_cape_path = g_build_filename (cap->tmp_root, "preview-cape.png", NULL);
  capture_write_cape (cap->preview_cape_path);
}

static void
seed_demo_instances (CaptureApp *cap)
{
  NuvashaLauncherInstanceManager *manager = cap->win->model->manager;
  g_autofree char *instances_root =
    g_build_filename (cap->tmp_root, "data", "nuvashalauncher", "instances", NULL);
  g_mkdir_with_parents (instances_root, 0755);

  static const struct {
    const char *name;
    const char *dir;
    const char *mc;
    NuvashaLauncherLoader loader;
    const char *loader_ver;
    gint64 playtime;
    guint launches;
  } demos[] = {
    { "Survival",        "survival",       "1.21.4", NUVASHALAUNCHER_LOADER_FABRIC,   "0.16.10",  98880, 42 },
    { "1.21.4 Vanilla",  "vanilla-1-21",   "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA,  NULL,       11700,  9 },
    { "NeoForge 1.21.1", "neoforge-1-21",  "1.21.1", NUVASHALAUNCHER_LOADER_NEOFORGE, "21.1.119", 24000, 14 },
    { "Creative",        "creative",       "1.21.4", NUVASHALAUNCHER_LOADER_FABRIC,   "0.16.10",  18400, 12 },
    { "1.20.4 Forge",    "forge-1-20",     "1.20.4", NUVASHALAUNCHER_LOADER_FORGE,    "49.1.0",    8640,  7 },
    { "Hardcore",        "hardcore",       "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA,  NULL,        3900,  4 },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (demos); i++)
    {
      g_autoptr (GError) error = NULL;
      g_autofree char *dir = g_build_filename (instances_root, demos[i].dir, NULL);
      g_autofree char *icon_path =
        g_build_filename (dir, NUVASHALAUNCHER_INSTANCE_ICON_FILE, NULL);
      g_mkdir_with_parents (dir, 0755);
      if (link (g_ptr_array_index (cap->demo_icons, i), icon_path) != 0)
        g_error ("Cannot seed instance icon");

      g_autoptr (NuvashaLauncherInstance) inst = nuvashalauncher_instance_manager_create (
        manager, demos[i].name, dir, demos[i].mc, demos[i].loader, demos[i].loader_ver, &error);
      if (inst == NULL)
        g_error ("Cannot create demo instance: %s", error->message);

      g_object_set (inst,
                    "play-seconds", (guint64) demos[i].playtime,
                    "launch-count", demos[i].launches,
                    "created-at", (gint64) 1794000000 - (gint64) i * 86400,
                    "last-played-at", (gint64) 1796850000 - (gint64) i * 86400,
                    NULL);
      nuvashalauncher_instance_manager_save (manager, NULL);

      if (i == 0)
        {
          /* Seed realistic worlds, servers, mods dir, and logs inside Survival. */
          g_autofree char *mods_dir = g_build_filename (dir, "mods", NULL);
          g_mkdir_with_parents (mods_dir, 0755);
          seed_survival_worlds_and_servers (dir, cap->demo_icons);
          cap->survival = g_object_ref (inst);
        }
    }
}

static void
seed_instances_and_account (CaptureApp *cap)
{
  NuvashaLauncherInstanceManager *manager = cap->win->model->manager;

  /* Independent processes share one shuffle for both themes and formats. */
  cap->demo_icons = instance_manager_icon_paths (manager->data_dir);
  if (cap->demo_icons->len < 12)
    g_error ("Missing sample icons. Run the website-media target.");
  g_ptr_array_sort_values (cap->demo_icons, (GCompareFunc) g_strcmp0);
  const char *seed = g_getenv ("CAPTURE_ICON_SEED");
  g_autoptr (GRand) random = seed ? g_rand_new_with_seed (g_str_hash (seed)) : g_rand_new ();
  for (guint i = cap->demo_icons->len; i > 1; i--)
    {
      guint j = g_rand_int_range (random, 0, i);
      gpointer tmp = cap->demo_icons->pdata[i - 1];
      cap->demo_icons->pdata[i - 1] = cap->demo_icons->pdata[j];
      cap->demo_icons->pdata[j] = tmp;
    }

  seed_demo_instances (cap);

  /* Add a demo offline account with the Main skin head for the header + popover. */
  g_autoptr (GError) acc_err = NULL;
  NuvashaLauncherAccount *acc = nuvashalauncher_account_new_offline ("Player", &acc_err);
  if (acc != NULL)
    {
      if (cap->preview_skin_path != NULL)
        acc->avatar_url = g_filename_to_uri (cap->preview_skin_path, NULL, NULL);
      nuvashalauncher_accounts_add (cap->win->model->accounts, acc, NULL);
      cap->account = acc;
    }

  cap->users_popover = g_object_ref_sink (
    nuvashalauncher_users_popover_new (cap->win->model->accounts));
  cap->skin_avatar = GTK_IMAGE (g_object_ref_sink (gtk_image_new ()));

  nuvashalauncher_main_window_set_loading (cap->win, FALSE);
  seed_survival_logs (cap);
  drain_events ();
}

static cairo_surface_t *
create_wallpaper_surface (int w, int h, gboolean dark)
{
  g_autoptr (cairo_surface_t) surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  g_autoptr (cairo_t) cr = cairo_create (surface);

  g_autoptr (cairo_pattern_t) bg = cairo_pattern_create_linear (0, 0, w, h);
  if (dark)
    {
      cairo_pattern_add_color_stop_rgb (bg, 0.0, 0.08, 0.09, 0.14);
      cairo_pattern_add_color_stop_rgb (bg, 0.5, 0.12, 0.13, 0.21);
      cairo_pattern_add_color_stop_rgb (bg, 1.0, 0.07, 0.10, 0.16);
    }
  else
    {
      cairo_pattern_add_color_stop_rgb (bg, 0.0, 0.84, 0.87, 0.95);
      cairo_pattern_add_color_stop_rgb (bg, 0.5, 0.90, 0.91, 0.96);
      cairo_pattern_add_color_stop_rgb (bg, 1.0, 0.80, 0.85, 0.94);
    }
  cairo_set_source (cr, bg);
  cairo_paint (cr);

  /* Soft ambient glow circles */
  g_autoptr (cairo_pattern_t) glow1 = cairo_pattern_create_radial (w * 0.22, h * 0.25, 10,
                                                        w * 0.22, h * 0.25, w * 0.45);
  if (dark)
    {
      cairo_pattern_add_color_stop_rgba (glow1, 0.0, 0.38, 0.34, 0.68, 0.28);
      cairo_pattern_add_color_stop_rgba (glow1, 1.0, 0.38, 0.34, 0.68, 0.0);
    }
  else
    {
      cairo_pattern_add_color_stop_rgba (glow1, 0.0, 0.58, 0.62, 0.92, 0.35);
      cairo_pattern_add_color_stop_rgba (glow1, 1.0, 0.58, 0.62, 0.92, 0.0);
    }
  cairo_set_source (cr, glow1);
  cairo_paint (cr);

  g_autoptr (cairo_pattern_t) glow2 = cairo_pattern_create_radial (w * 0.80, h * 0.78, 10,
                                                        w * 0.80, h * 0.78, w * 0.42);
  if (dark)
    {
      cairo_pattern_add_color_stop_rgba (glow2, 0.0, 0.20, 0.45, 0.58, 0.24);
      cairo_pattern_add_color_stop_rgba (glow2, 1.0, 0.20, 0.45, 0.58, 0.0);
    }
  else
    {
      cairo_pattern_add_color_stop_rgba (glow2, 0.0, 0.48, 0.72, 0.88, 0.30);
      cairo_pattern_add_color_stop_rgba (glow2, 1.0, 0.48, 0.72, 0.88, 0.0);
    }
  cairo_set_source (cr, glow2);
  cairo_paint (cr);

  /* Layered curved wave ribbons */
  for (int layer = 0; layer < 3; layer++)
    {
      double y_base = h * (0.42 + layer * 0.17);
      cairo_move_to (cr, 0, h);
      cairo_line_to (cr, 0, y_base);
      cairo_curve_to (cr,
                      w * 0.30, y_base - h * (0.12 - layer * 0.02),
                      w * 0.65, y_base + h * (0.14 - layer * 0.02),
                      w, y_base - h * 0.04);
      cairo_line_to (cr, w, h);
      cairo_close_path (cr);

      g_autoptr (cairo_pattern_t) wave = cairo_pattern_create_linear (0, y_base - h * 0.1, w, h);
      if (dark)
        {
          double a = 0.14 + layer * 0.05;
          cairo_pattern_add_color_stop_rgba (wave, 0.0, 0.24, 0.22, 0.44, a);
          cairo_pattern_add_color_stop_rgba (wave, 1.0, 0.10, 0.22, 0.34, a);
        }
      else
        {
          double a = 0.22 + layer * 0.06;
          cairo_pattern_add_color_stop_rgba (wave, 0.0, 0.62, 0.66, 0.90, a);
          cairo_pattern_add_color_stop_rgba (wave, 1.0, 0.54, 0.76, 0.90, a);
        }
      cairo_set_source (cr, wave);
      cairo_fill_preserve (cr);

      /* Subtle highlight edge along each wave */
      cairo_set_source_rgba (cr, dark ? 0.65 : 1.0, dark ? 0.72 : 1.0, dark ? 0.98 : 1.0,
                             dark ? 0.08 : 0.22);
      cairo_set_line_width (cr, 1.5);
      cairo_stroke (cr);
    }

  /* Subtle diagonal geometric accent */
  cairo_set_source_rgba (cr, dark ? 1.0 : 0.2, dark ? 1.0 : 0.25, dark ? 1.0 : 0.45,
                         dark ? 0.035 : 0.045);
  for (int i = -h; i < w + h; i += 64)
    {
      cairo_move_to (cr, i, 0);
      cairo_line_to (cr, i + h * 0.4, h);
    }
  cairo_set_line_width (cr, 1.0);
  cairo_stroke (cr);

  /* Soft bokeh accents */
  static const double dots[][3] = {
    { 0.12, 0.18, 28 }, { 0.88, 0.15, 36 }, { 0.08, 0.72, 22 },
    { 0.92, 0.64, 30 }, { 0.48, 0.10, 20 }, { 0.74, 0.88, 26 },
  };
  for (size_t i = 0; i < G_N_ELEMENTS (dots); i++)
    {
      double cx = w * dots[i][0];
      double cy = h * dots[i][1];
      double r = dots[i][2];
      cairo_arc (cr, cx, cy, r, 0, G_PI * 2.0);
      cairo_set_source_rgba (cr, dark ? 0.65 : 1.0, dark ? 0.75 : 1.0, 1.0,
                             dark ? 0.045 : 0.14);
      cairo_fill (cr);
    }

  return g_steal_pointer (&surface);
}

static gboolean
capture_window (CaptureApp *cap, const char *path, gboolean with_wallpaper)
{
  GtkWidget *widget = GTK_WIDGET (cap->win);
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (widget);
  g_autoptr (GskRenderNode) node = NULL;
  int width = 0, height = 0;

  for (int attempt = 0; attempt < 40; attempt++)
    {
      if (cap->active_popover == NULL)
        drain_events ();

      width = gtk_widget_get_width (widget);
      height = gtk_widget_get_height (widget);
      if (width > 0 && height > 0)
        {
          g_autoptr (GtkSnapshot) snapshot = gtk_snapshot_new ();
          if (path == NULL && cap->wallpaper != NULL)
            {
              /* Headless Broadway can throttle the display clock to 1 Hz.
               * Lay out each animation step before taking its snapshot. */
              gtk_widget_allocate (widget, width, height, -1, NULL);
              GTK_WIDGET_GET_CLASS (widget)->snapshot (widget, snapshot);
            }
          else
            gdk_paintable_snapshot (paintable, snapshot, width, height);
          node = gtk_snapshot_free_to_node (g_steal_pointer (&snapshot));
          if (node != NULL)
            break;
        }
      wait_ms (50);
    }

  if (node == NULL)
    {
      g_printerr ("capture-media: empty render node (%dx%d) for %s\n", width, height, path ? path : "video");
      return FALSE;
    }

  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, (float) width, (float) height);
  g_autoptr (GdkTexture) texture =
    gsk_renderer_render_texture (cap->renderer, node, &bounds);
  if (texture == NULL)
    {
      g_printerr ("capture-media: failed to render texture for %s\n", path ? path : "video");
      return FALSE;
    }

  if (!with_wallpaper)
    return gdk_texture_save_to_png (texture, path);

  const int pad_x = cap->mode == CAPTURE_MODE_SHOWCASE ? 64 : 80;
  const int pad_y = cap->mode == CAPTURE_MODE_SHOWCASE ? 32 : 80;
  const int out_w = width + pad_x * 2;
  const int out_h = height + pad_y * 2;

  g_autoptr (cairo_surface_t) win_surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
  unsigned char *win_data = cairo_image_surface_get_data (win_surf);
  int win_stride = cairo_image_surface_get_stride (win_surf);
  gdk_texture_download (texture, win_data, (gsize) win_stride);
  cairo_surface_mark_dirty (win_surf);

  gboolean dark = adw_style_manager_get_dark (adw_style_manager_get_default ());
  if (cap->wallpaper == NULL || cap->wallpaper_w != out_w ||
      cap->wallpaper_h != out_h || cap->wallpaper_dark != dark)
    {
      g_clear_pointer (&cap->wallpaper, cairo_surface_destroy);
      cap->wallpaper = create_wallpaper_surface (out_w, out_h, dark);
      cap->wallpaper_w = out_w;
      cap->wallpaper_h = out_h;
      cap->wallpaper_dark = dark;
    }

  g_autoptr (cairo_surface_t) bg = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, out_w, out_h);
  g_autoptr (cairo_t) cr = cairo_create (bg);
  cairo_set_source_surface (cr, cap->wallpaper, 0, 0);
  cairo_paint (cr);

  /* Soft drop shadow behind the window */
  for (int i = 18; i >= 1; i -= 3)
    {
      double alpha = 0.025 * (19 - i) / 18.0;
      cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, alpha);
      double d = i * .5;
      cairo_new_sub_path (cr);
      cairo_arc (cr, pad_x + width - 12, pad_y + 18, 12 + d, -G_PI_2, 0);
      cairo_arc (cr, pad_x + width - 12, pad_y + height - 6, 12 + d, 0, G_PI_2);
      cairo_arc (cr, pad_x + 12, pad_y + height - 6, 12 + d, G_PI_2, G_PI);
      cairo_arc (cr, pad_x + 12, pad_y + 18, 12 + d, G_PI, 3 * G_PI_2);
      cairo_fill (cr);
    }

  /* Clip to Adwaita's 12px rounded window corners so corner pixels show the wallpaper */
  const double r = 12.0;
  cairo_save (cr);
  cairo_new_sub_path (cr);
  cairo_arc (cr, pad_x + width - r, pad_y + r, r, -G_PI_2, 0);
  cairo_arc (cr, pad_x + width - r, pad_y + height - r, r, 0, G_PI_2);
  cairo_arc (cr, pad_x + r, pad_y + height - r, r, G_PI_2, G_PI);
  cairo_arc (cr, pad_x + r, pad_y + r, r, G_PI, 3 * G_PI_2);
  cairo_close_path (cr);
  cairo_clip (cr);

  /* Direct widget snapshots omit the toplevel CSS background. */
  cairo_set_source_rgb (cr, dark ? .133 : .98, dark ? .133 : .98, dark ? .149 : .98);
  cairo_paint (cr);
  cairo_set_source_surface (cr, win_surf, pad_x, pad_y);
  cairo_paint (cr);
  cairo_restore (cr);

  /* Composite any active native popover onto the padded canvas so its arrow
   * stays centered on the header button and it can overhang the window edge. */
  if (cap->active_popover != NULL && cap->active_popover_anchor != NULL &&
      gtk_widget_get_visible (GTK_WIDGET (cap->active_popover)))
    {
      GtkWidget *pop = GTK_WIDGET (cap->active_popover);
      int pop_w = gtk_widget_get_width (pop);
      int pop_h = gtk_widget_get_height (pop);
      if (pop_w <= 0 || pop_h <= 0)
        {
          int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
          gtk_widget_measure (pop, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w, NULL, NULL);
          pop_w = MAX (min_w, nat_w);
          gtk_widget_measure (pop, GTK_ORIENTATION_VERTICAL, pop_w, &min_h, &nat_h, NULL, NULL);
          pop_h = MAX (min_h, nat_h);
          if (pop_w > 0 && pop_h > 0)
            gtk_widget_allocate (pop, pop_w, pop_h, -1, NULL);
        }
      graphene_rect_t anchor;
      if (pop_w > 0 && pop_h > 0 &&
          gtk_widget_compute_bounds (cap->active_popover_anchor, widget, &anchor))
        {
          g_autoptr (GtkSnapshot) pop_snap = gtk_snapshot_new ();
          GTK_WIDGET_GET_CLASS (pop)->snapshot (pop, pop_snap);
          g_autoptr (GskRenderNode) pop_node =
            gtk_snapshot_free_to_node (g_steal_pointer (&pop_snap));
          if (pop_node != NULL)
            {
              graphene_rect_t pb;
              gsk_render_node_get_bounds (pop_node, &pb);
              int tex_w = (int) ceilf (pb.size.width);
              int tex_h = (int) ceilf (pb.size.height);
              if (tex_w > 0 && tex_h > 0)
                {
                  g_autoptr (GdkTexture) pop_tex =
                    gsk_renderer_render_texture (cap->renderer, pop_node, &pb);
                  if (pop_tex != NULL)
                    {
                      g_autoptr (cairo_surface_t) pop_surf =
                        cairo_image_surface_create (CAIRO_FORMAT_ARGB32, tex_w, tex_h);
                      gdk_texture_download (pop_tex,
                                            cairo_image_surface_get_data (pop_surf),
                                            (gsize) cairo_image_surface_get_stride (pop_surf));
                      cairo_surface_mark_dirty (pop_surf);
                      double px = pad_x + anchor.origin.x + (anchor.size.width - pop_w) * 0.5;
                      double py = pad_y + anchor.origin.y + anchor.size.height - 6.0;
                      GdkSurface *pop_surface = gtk_native_get_surface (GTK_NATIVE (pop));
                      if (GDK_IS_POPUP (pop_surface))
                        {
                          double win_sx = 0, win_sy = 0;
                          gtk_native_get_surface_transform (GTK_NATIVE (cap->win), &win_sx, &win_sy);
                          px = pad_x + gdk_popup_get_position_x (GDK_POPUP (pop_surface)) - win_sx;
                          py = pad_y + gdk_popup_get_position_y (GDK_POPUP (pop_surface)) - win_sy - 18.0;
                        }
                      cairo_set_source_surface (cr, pop_surf,
                                                px + pb.origin.x, py + pb.origin.y);
                      cairo_paint (cr);
                    }
                }
            }
        }
    }


  if (path == NULL)
    {
      cap->frame = g_steal_pointer (&bg);
      return TRUE;
    }
  gboolean ok = cairo_surface_write_to_png (bg, path) == CAIRO_STATUS_SUCCESS;
  return ok;
}

static void
resize_window (CaptureApp *cap, int width, int height)
{
  gtk_window_set_default_size (GTK_WINDOW (cap->win), width, height);
  gtk_widget_set_size_request (GTK_WIDGET (cap->win), width, height);
  wait_ms (250);
}

static void
close_visible_dialog (CaptureApp *cap)
{
  AdwDialog *dlg = adw_application_window_get_visible_dialog (
    ADW_APPLICATION_WINDOW (cap->win));
  if (dlg != NULL)
    {
      adw_dialog_force_close (dlg);
      wait_ms (220);
    }
}

static void
wait_for_frame (GtkWidget *widget)
{
  gtk_widget_queue_draw (widget);
  GdkFrameClock *clock = gtk_widget_get_frame_clock (widget);
  if (clock == NULL)
    {
      wait_ms (150);
      return;
    }
  gint64 start = gdk_frame_clock_get_frame_counter (clock);
  gint64 deadline = g_get_monotonic_time () + 1500 * G_TIME_SPAN_MILLISECOND;
  while (gdk_frame_clock_get_frame_counter (clock) == start &&
         g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (5000);
    }
  drain_events ();
}

static void
select_instance_section (CaptureApp *cap, NuvashaLauncherInstancePage *page,
                         const char *section_name)
{
  if (page == NULL)
    return;

  if (g_strcmp0 (section_name, "stats") == 0)
    {
      GtkListBoxRow *row = gtk_list_box_get_row_at_index (page->stats_list, 0);
      if (row != NULL)
        gtk_list_box_select_row (page->stats_list, row);
      wait_for_frame (GTK_WIDGET (cap->win));
      return;
    }

  for (int i = 0; ; i++)
    {
      GtkListBoxRow *row = gtk_list_box_get_row_at_index (page->sidebar_list, i);
      if (row == NULL)
        break;
      const char *name = g_object_get_data (G_OBJECT (row), "nuvashalauncher-page-name");
      if (g_strcmp0 (name, section_name) == 0)
        {
          gtk_list_box_select_row (page->sidebar_list, row);
          break;
        }
    }
  wait_for_frame (GTK_WIDGET (cap->win));
}

/* Feed the encoder directly. Holding a scene reuses one snapshot, and
 * animation timing depends on frame numbers rather than rendering speed. */
static void
emit_frame (cairo_surface_t *frame)
{
  cairo_surface_flush (frame);
  gsize size = cairo_image_surface_get_stride (frame) * cairo_image_surface_get_height (frame);
  if (fwrite (cairo_image_surface_get_data (frame), 1, size, stdout) != size)
    g_error ("Cannot write showcase frame");
}

static double
ease (double t)
{
  return t * t * (3.0 - 2.0 * t);
}

static void
record_frame (CaptureApp *cap, double seconds, gboolean transition)
{
  g_autoptr (cairo_surface_t) previous = cap->frame;
  cap->frame = NULL;
  if (!capture_window (cap, NULL, TRUE))
    g_error ("Cannot capture showcase frame");

  int w = cairo_image_surface_get_width (cap->frame);
  int h = cairo_image_surface_get_height (cap->frame);
  if (w != 1152 || h != 768)
    g_error ("Unexpected showcase size %d × %d", w, h);
  if (previous == NULL)
    {
      g_autofree char *poster = g_build_filename (cap->out_dir, "poster.png", NULL);
      if (cairo_surface_write_to_png (cap->frame, poster) != CAIRO_STATUS_SUCCESS)
        g_error ("Cannot save showcase poster");
    }
  else
    {
      if (transition)
        {
          int steps = MAX (2, cap->fps / 5);
          g_autoptr (cairo_surface_t) blend = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
          g_autoptr (cairo_t) cr = cairo_create (blend);
          for (int i = 1; i < steps; i++)
            {
              cairo_set_source_surface (cr, previous, 0, 0);
              cairo_paint (cr);
              cairo_set_source_surface (cr, cap->frame, 0, 0);
              cairo_paint_with_alpha (cr, ease ((double) i / steps));
              emit_frame (blend);
            }
        }
    }

  int count = MAX (1, (int) (seconds * cap->fps + .5));
  for (int i = 0; i < count; i++)
    emit_frame (cap->frame);
}

static void
wait_for_dialog_ready (CaptureApp *cap, AdwDialog *dlg)
{
  if (dlg == NULL)
    return;

  /* Force floating sheet inside the main window so it never pops out as a
   * separate OS window on headless backends. */
  adw_dialog_set_presentation_mode (dlg, ADW_DIALOG_FLOATING);

  for (int i = 0; i < 30; i++)
    {
      GtkWidget *child = adw_dialog_get_child (dlg);
      gtk_widget_queue_resize (GTK_WIDGET (cap->win));
      gtk_widget_queue_draw (GTK_WIDGET (cap->win));
      drain_events ();
      if (child != NULL && gtk_widget_get_mapped (child) &&
          gtk_widget_get_width (child) > 0)
        {
          wait_ms (150);
          wait_for_frame (GTK_WIDGET (cap->win));
          return;
        }
      wait_ms (50);
    }
}

static void
configure_skin_dialog (CaptureApp *cap, AdwDialog *skin_dlg)
{
  if (skin_dlg == NULL)
    return;

  GtkWidget *child = adw_dialog_get_child (skin_dlg);

  /* Match the selected library entry to the preview texture. */
  GtkWidget *lv_w = find_widget_by_type (child, GTK_TYPE_LIST_VIEW);
  if (lv_w != NULL && cap->preview_skin_path != NULL)
    {
      g_autofree char *preview_base = g_path_get_basename (cap->preview_skin_path);
      GtkSelectionModel *sel = gtk_list_view_get_model (GTK_LIST_VIEW (lv_w));
      if (GTK_IS_SINGLE_SELECTION (sel))
        {
          GListModel *store = gtk_single_selection_get_model (GTK_SINGLE_SELECTION (sel));
          guint n = store != NULL ? g_list_model_get_n_items (store) : 0;
          for (guint i = 0; i < n; i++)
            {
              g_autoptr (GObject) item = g_list_model_get_item (store, i);
              if (NUVASHALAUNCHER_IS_SKIN_ITEM (item))
                {
                  NuvashaLauncherSkinItem *si = NUVASHALAUNCHER_SKIN_ITEM (item);
                  const char *si_url = nuvashalauncher_skin_item_get_url (si);
                  if (si_url != NULL && g_str_has_suffix (si_url, preview_base))
                    {
                      gtk_single_selection_set_selected (GTK_SINGLE_SELECTION (sel), i);
                      break;
                    }
                }
            }
        }
    }

  GtkWidget *dd_w = find_widget_by_type (child, GTK_TYPE_DROP_DOWN);
  if (dd_w != NULL)
    {
      GListModel *model = gtk_drop_down_get_model (GTK_DROP_DOWN (dd_w));
      if (GTK_IS_STRING_LIST (model))
        {
          if (g_list_model_get_n_items (model) < 2)
            gtk_string_list_append (GTK_STRING_LIST (model), "Star");
          gtk_drop_down_set_selected (GTK_DROP_DOWN (dd_w), 1);
        }
    }

  GtkWidget *view_w = find_widget_by_type (child, NUVASHALAUNCHER_TYPE_SKIN_VIEW);
  if (view_w != NULL)
    {
      NuvashaLauncherSkinView *view = NUVASHALAUNCHER_SKIN_VIEW (view_w);
      nuvashalauncher_skin_view_set_slim (view, FALSE);
      if (cap->preview_cape_path != NULL)
        {
          g_autoptr (GdkTexture) cape_tex =
            gdk_texture_new_from_filename (cap->preview_cape_path, NULL);
          nuvashalauncher_skin_view_set_cape (view, cape_tex);
        }
      else
        {
          nuvashalauncher_skin_view_set_cape (view, NULL);
        }
      if (cap->preview_skin_path != NULL)
        {
          g_autoptr (GdkTexture) skin_tex =
            gdk_texture_new_from_filename (cap->preview_skin_path, NULL);
          if (skin_tex != NULL)
            nuvashalauncher_skin_view_set_skin (view, skin_tex);
        }
      view->yaw = G_PI;
      view->pitch = 0.0;
      view->sw_texture_dirty = TRUE;
      gtk_widget_queue_draw (GTK_WIDGET (view));
    }

  wait_ms (200);
}

static void
open_skin_dialog (CaptureApp *cap)
{
  AdwDialog *skin_dlg =
    nuvashalauncher_users_skin_menu_new (cap->users_popover, cap->skin_avatar, cap->account);
  adw_dialog_set_presentation_mode (skin_dlg, ADW_DIALOG_FLOATING);
  adw_dialog_present (skin_dlg, GTK_WIDGET (cap->win));
  wait_for_dialog_ready (cap, skin_dlg);
  configure_skin_dialog (cap, skin_dlg);
}

static AdwDialog *
open_modpacks (CaptureApp *cap)
{
  NuvashaLauncherDownloadModpackDialog *browser =
    nuvashalauncher_download_modpack_dialog_new (cap->win->model->manager);
  AdwDialog *dlg = ADW_DIALOG (browser);
  adw_dialog_set_presentation_mode (dlg, ADW_DIALOG_FLOATING);
  adw_dialog_present (dlg, GTK_WIDGET (cap->win));
  wait_for_dialog_ready (cap, dlg);
  browser->search_generation++;
  populate_catalog (browser->results_store, TRUE);
  adw_view_stack_set_visible_child_name (browser->results_stack, "results");
  wait_ms (200);
  wait_for_frame (GTK_WIDGET (cap->win));
  return dlg;
}

static NuvashaLauncherInstancePage *
open_survival (CaptureApp *cap)
{
  open_instance_dialog (cap->win, cap->survival);
  AdwDialog *dlg = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (cap->win));
  wait_for_dialog_ready (cap, dlg);
  NuvashaLauncherInstancePage *page = NUVASHALAUNCHER_INSTANCE_PAGE (
    find_widget_by_type (adw_dialog_get_child (dlg), NUVASHALAUNCHER_TYPE_INSTANCE_PAGE));
  gtk_label_set_text (page->directory_path_label, "~/.local/share/nuvashalauncher/instances/survival");
  gtk_label_set_text (page->icon_path_label, "~/.local/share/nuvashalauncher/instances/survival/icon.png");
  wait_ms (180);
  return page;
}

static void
run_screenshots (CaptureApp *cap)
{
  const char *suffix = cap->dark ? "dark" : "light";

  /* 1. Hero (1040x720) */
  resize_window (cap, 880, 560);
  {
    g_autofree char *path = g_strdup_printf ("%s/hero-%s.png", cap->out_dir, suffix);
    if (!capture_window (cap, path, TRUE))
      cap->exit_code = 1;
  }

  /* 2. Explorer: Main menu (1010x674) */
  resize_window (cap, 1010, 674);
  {
    g_autofree char *path = g_strdup_printf ("%s/main-menu-%s.png", cap->out_dir, suffix);
    if (!capture_window (cap, path, FALSE))
      cap->exit_code = 1;
  }

  /* 3. Explorer: Instance settings (1010x674) */
  if (cap->survival != NULL)
    {
      open_survival (cap);
      g_autofree char *path = g_strdup_printf ("%s/instance-settings-%s.png", cap->out_dir, suffix);
      if (!capture_window (cap, path, FALSE))
        cap->exit_code = 1;
      close_visible_dialog (cap);
    }

  /* 4. Explorer: Modpack downloader (1010x674) */
  open_modpacks (cap);
  {
    g_autofree char *path = g_strdup_printf ("%s/modpack-downloader-%s.png", cap->out_dir, suffix);
    if (!capture_window (cap, path, FALSE))
      cap->exit_code = 1;
  }
  close_visible_dialog (cap);

  /* 5. Explorer: Skin menu (1010x674) */
  if (cap->account != NULL)
    {
      open_skin_dialog (cap);
      g_autofree char *path = g_strdup_printf ("%s/skin-menu-%s.png", cap->out_dir, suffix);
      if (!capture_window (cap, path, FALSE))
        cap->exit_code = 1;
      close_visible_dialog (cap);
    }
}

static GtkScrolledWindow *
find_scrollable_with_overflow (GtkWidget *root)
{
  if (root == NULL || !gtk_widget_get_mapped (root))
    return NULL;

  if (GTK_IS_SCROLLED_WINDOW (root))
    {
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (root));
      if (adj != NULL &&
          gtk_adjustment_get_upper (adj) > gtk_adjustment_get_page_size (adj) + 40.0)
        return GTK_SCROLLED_WINDOW (root);
    }

  for (GtkWidget *child = gtk_widget_get_first_child (root);
       child != NULL;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkScrolledWindow *found = find_scrollable_with_overflow (child);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static void
record_scroll (CaptureApp *cap, GtkWidget *container, double seconds, double limit)
{
  GtkWidget *window = GTK_WIDGET (cap->win);
  gtk_widget_allocate (window, gtk_widget_get_width (window), gtk_widget_get_height (window), -1, NULL);
  GtkScrolledWindow *scroller = find_scrollable_with_overflow (container);
  GtkAdjustment *adj = scroller ? gtk_scrolled_window_get_vadjustment (scroller) : NULL;
  double end = adj ? gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj) : 0;
  if (end < 1)
    {
      record_frame (cap, seconds, TRUE);
      return;
    }

  gtk_adjustment_set_value (adj, 0);
  wait_ms (60);
  record_frame (cap, .85, TRUE);
  int steps = MAX (1, (int) (seconds * cap->fps + .5));
  double target = limit > 0 ? MIN (end, limit) : end;
  for (int i = 1; i <= steps; i++)
    {
      gtk_adjustment_set_value (adj, ease ((double) i / steps) * target);
      wait_ms (17);
      record_frame (cap, 0, FALSE);
    }
  record_frame (cap, .7, FALSE);
}

static void
record_skin (CaptureApp *cap)
{
  open_skin_dialog (cap);
  AdwDialog *dialog = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (cap->win));
  NuvashaLauncherSkinView *view = NUVASHALAUNCHER_SKIN_VIEW (
    find_widget_by_type (adw_dialog_get_child (dialog), NUVASHALAUNCHER_TYPE_SKIN_VIEW));
  record_frame (cap, .65, TRUE);
  double start = view->yaw;
  int steps = 3 * cap->fps;
  for (int i = 1; i <= steps; i++)
    {
      view->yaw = start + G_PI * 2 * ease ((double) i / steps);
      view->sw_texture_dirty = TRUE;
      gtk_widget_queue_draw (GTK_WIDGET (view));
      wait_ms (17);
      record_frame (cap, 0, FALSE);
    }
  record_frame (cap, .65, FALSE);
  close_visible_dialog (cap);
}

static void
show_example_directory (GtkWidget *widget, const char *root)
{
  if (ADW_IS_ACTION_ROW (widget))
    {
      AdwActionRow *row = ADW_ACTION_ROW (widget);
      const char *subtitle = adw_action_row_get_subtitle (row);
      if (subtitle && g_str_has_prefix (subtitle, root))
        adw_action_row_set_subtitle (row, "~/.local/share/nuvashalauncher/instances");
    }
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    show_example_directory (child, root);
}

static GtkWidget *
find_create_button (GtkWidget *widget)
{
  if (GTK_IS_BUTTON (widget) &&
      g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), "Create") == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_create_button (child);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_combo_by_title (GtkWidget *widget, const char *title)
{
  if (ADW_IS_COMBO_ROW (widget) &&
      g_strcmp0 (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (widget)), title) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_combo_by_title (child, title);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_menu_button_by_tooltip (GtkWidget *widget, const char *tooltip)
{
  if (GTK_IS_MENU_BUTTON (widget) &&
      g_strcmp0 (gtk_widget_get_tooltip_text (widget), tooltip) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child;
       child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_menu_button_by_tooltip (child, tooltip);
      if (found != NULL)
        return found;
    }
  return NULL;
}

static void
show_header_popover (CaptureApp *cap, const char *tooltip, double hold_seconds)
{
  GtkWidget *btn = find_menu_button_by_tooltip (GTK_WIDGET (cap->win), tooltip);
  if (btn == NULL || !GTK_IS_MENU_BUTTON (btn))
    return;
  GtkPopover *popover = gtk_menu_button_get_popover (GTK_MENU_BUTTON (btn));
  if (popover == NULL)
    g_error ("Missing %s popover", tooltip);
  gtk_popover_set_autohide (popover, FALSE);
  wait_for_frame (GTK_WIDGET (cap->win));
  /* Broadway shares the window frame clock with native popovers. Snapshot
   * the menu directly and release its surface before the next display tick
   * so the same frame is never submitted twice. */
  gtk_menu_button_popup (GTK_MENU_BUTTON (btn));
  cap->active_popover = popover;
  cap->active_popover_anchor = btn;
  record_frame (cap, hold_seconds, TRUE);
  cap->active_popover = NULL;
  cap->active_popover_anchor = NULL;
  gtk_menu_button_popdown (GTK_MENU_BUTTON (btn));
  gtk_widget_unrealize (GTK_WIDGET (popover));
  wait_ms (120);
  gtk_window_present (GTK_WINDOW (cap->win));
  wait_for_frame (GTK_WIDGET (cap->win));
}

static void
select_loader_in_dialog (AdwDialog *dlg, const char *loader_name)
{
  GtkWidget *combo = find_combo_by_title (adw_dialog_get_child (dlg), "Loader");
  if (combo == NULL)
    return;
  GListModel *model = adw_combo_row_get_model (ADW_COMBO_ROW (combo));
  if (!GTK_IS_STRING_LIST (model))
    return;
  guint n = g_list_model_get_n_items (model);
  for (guint i = 0; i < n; i++)
    {
      if (g_strcmp0 (gtk_string_list_get_string (GTK_STRING_LIST (model), i), loader_name) == 0)
        {
          adw_combo_row_set_selected (ADW_COMBO_ROW (combo), i);
          break;
        }
    }
}

static void
record_selection (CaptureApp *cap, guint position, double seconds)
{
  /* Allow the inspector's delayed scan and icon load to finish before holding the frame. */
  wait_ms (400);
  wait_for_frame (GTK_WIDGET (cap->win));
  if (gtk_single_selection_get_selected (cap->win->ui.selection) != position ||
      nuvashalauncher_instance_inspector_get_instance (cap->win->ui.inspector) !=
        gtk_single_selection_get_selected_item (cap->win->ui.selection))
    g_error ("Inspector did not follow the selected instance");
  /* A crossfade would leave both selection outlines visible during the cut. */
  record_frame (cap, seconds, FALSE);
}

static void
select_and_record (CaptureApp *cap, guint position, double seconds)
{
  gtk_single_selection_set_selected (cap->win->ui.selection, position);
  gtk_grid_view_scroll_to (cap->win->ui.instances, position, GTK_LIST_SCROLL_FOCUS, NULL);
  record_selection (cap, position, seconds);
}

static void
record_create (CaptureApp *cap)
{
  g_action_group_activate_action (G_ACTION_GROUP (cap->win), "create-instance", NULL);
  AdwDialog *dlg = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (cap->win));
  wait_for_dialog_ready (cap, dlg);
  GtkWidget *entry = find_widget_by_type (adw_dialog_get_child (dlg), ADW_TYPE_ENTRY_ROW);
  show_example_directory (adw_dialog_get_child (dlg), cap->tmp_root);
  wait_for_frame (GTK_WIDGET (cap->win));
  const char *name = "Sky Islands";
  record_frame (cap, .45, TRUE);
  for (gsize i = 1; i <= strlen (name); i++)
    {
      g_autofree char *prefix = g_strndup (name, i);
      gtk_editable_set_text (GTK_EDITABLE (entry), prefix);
      gtk_editable_set_position (GTK_EDITABLE (entry), -1);
      wait_ms (25);
      record_frame (cap, name[i - 1] == ' ' ? .16 : .08, FALSE);
    }
  select_loader_in_dialog (dlg, "Fabric");
  for (int i = 0; i < 30; i++)
    {
      GtkWidget *btn = find_create_button (adw_dialog_get_child (dlg));
      drain_events ();
      if (btn != NULL && gtk_widget_get_sensitive (btn))
        break;
      wait_ms (30);
    }
  wait_for_frame (GTK_WIDGET (cap->win));
  record_frame (cap, .6, TRUE);

  GtkWidget *create_btn = find_create_button (adw_dialog_get_child (dlg));
  if (create_btn == NULL || !gtk_widget_get_sensitive (create_btn))
    g_error ("Create button not ready in showcase");
  GListModel *instances =
    G_LIST_MODEL (nuvashalauncher_instance_manager_get_instances (cap->win->model->manager));
  guint before = g_list_model_get_n_items (instances);
  g_signal_emit_by_name (create_btn, "clicked");
  drain_events ();
  if (g_list_model_get_n_items (instances) != before + 1)
    g_error ("Create Instance did not add a new instance (count stayed %u)", before);
  g_autoptr (NuvashaLauncherInstance) created = g_list_model_get_item (instances, before);
  g_object_set (created, "icon", g_ptr_array_index (cap->demo_icons, before), NULL);
  close_visible_dialog (cap);
  record_selection (cap, before, 2.1);
}

static void
record_logs (CaptureApp *cap)
{
  const char *id = nuvashalauncher_instance_get_id (cap->survival);
  NuvashaLauncher *launcher = window_launcher (cap->win, id);
  static const char *const lines[] = {
    "[18:04:11] [main/INFO]: Loading Minecraft 1.21.4 with Fabric Loader 0.16.10",
    "[18:04:11] [main/INFO]: Loading 4 mods:",
    "\t- fabric-api 0.114.0+1.21.4",
    "\t- ferritecore 7.1.1",
    "\t- lithium 0.14.7+mc1.21.4",
    "\t- minecraft 1.21.4",
    "[18:04:12] [main/INFO]: SpongePowered MIXIN Subsystem Version=0.8.7 Source=file:/libraries/net/fabricmc/sponge-mixin/0.15.4+mixin.0.8.7/sponge-mixin-0.15.4+mixin.0.8.7.jar",
    "[18:04:12] [main/INFO]: Loaded configuration file for Lithium: 147 options available, 0 override(s) found",
    "[18:04:13] [Datafixer Bootstrap/INFO]: 243 Datafixer optimizations took 192 milliseconds",
    "[18:04:14] [Render thread/INFO]: Environment: Environment[sessionHost=https://sessionserver.mojang.com, servicesHost=https://api.minecraftservices.com]",
    "[18:04:14] [Render thread/INFO]: Setting user: Player",
    "[18:04:15] [Render thread/INFO]: Backend library: LWJGL version 3.3.3+5",
    "[18:04:15] [Render thread/INFO]: Reloading ResourceManager: vanilla, fabric (fabric-api, ferritecore, lithium)",
    "[18:04:16] [Worker-Main-2/INFO]: Found unifont_all_no_pua-16.0.01.hex, loading",
    "[18:04:16] [Render thread/WARN]: Missing sound for event: minecraft:item.goat_horn.play",
    "[18:04:17] [Render thread/INFO]: OpenAL initialized on device OpenAL Soft on Built-in Audio",
    "[18:04:17] [Render thread/INFO]: Sound engine started",
    "[18:04:17] [Render thread/INFO]: Created: 1024x512x4 minecraft:textures/atlas/blocks.png-atlas",
    "[18:04:18] [Render thread/INFO]: Created: 256x256x4 minecraft:textures/atlas/signs.png-atlas",
    "[18:04:18] [Render thread/INFO]: Starting integrated minecraft server version 1.21.4",
    "[18:04:19] [Server thread/INFO]: Preparing start region for dimension minecraft:overworld",
    "[18:04:19] [Server thread/INFO]: Time elapsed: 412 ms",
    "[18:04:20] [Server thread/INFO]: Player joined the game",
  };

  record_frame (cap, .65, TRUE);
  if (launcher == NULL)
    return;

  for (guint i = 0; i < G_N_ELEMENTS (lines); i++)
    {
      log_line_raw (launcher, TAG_STDOUT, lines[i]);
      flush_log_batch (launcher);
      drain_events ();
      record_frame (cap, .11, FALSE);
    }
  record_frame (cap, .8, FALSE);
}

static void
record_library (CaptureApp *cap)
{
  GtkEditable *search = GTK_EDITABLE (cap->win->ui.search_entry);
  const char *query = "Fabric";

  gtk_window_set_focus (GTK_WINDOW (cap->win), NULL);
  wait_ms (400);
  record_frame (cap, 3.2, FALSE);
  select_and_record (cap, 2, 1.8);
  gtk_widget_grab_focus (GTK_WIDGET (search));
  for (gsize i = 1; i <= strlen (query); i++)
    {
      g_autofree char *prefix = g_strndup (query, i);
      gtk_editable_set_text (search, prefix);
      gtk_editable_set_position (search, -1);
      wait_ms (30);
      record_frame (cap, .1, FALSE);
    }
  wait_ms (550);
  if (g_list_model_get_n_items (G_LIST_MODEL (cap->win->ui.selection)) != 2)
    g_error ("Expected two Fabric instances in the showcase");
  record_frame (cap, 1.6, TRUE);
  g_signal_emit_by_name (search, "stop-search");
  wait_ms (300);
  select_and_record (cap, 0, 1.5);
}

static void
run_showcase (CaptureApp *cap)
{
  /* Fit seven cards without pushing the menu past Broadway's 1024px display. */
  resize_window (cap, 1024, 704);
  record_library (cap);
  show_header_popover (cap, "Add", .9);
  record_create (cap);
  select_and_record (cap, 0, 1.6);

  NuvashaLauncherInstancePage *page = open_survival (cap);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_scroll (cap, adw_view_stack_get_visible_child (page->stack), 2.8, 0);
  select_instance_section (cap, page, "mods");
  NuvashaLauncherContentPage *mods = NUVASHALAUNCHER_CONTENT_PAGE (
    adw_view_stack_get_visible_child (page->stack));
  /* Supply local results before switching tabs so no search is started. */
  mods->browse.model->searched = TRUE;
  populate_catalog (mods->browse.store, FALSE);
  gtk_toggle_button_set_active (mods->switcher_browse, TRUE);
  gtk_widget_set_visible (GTK_WIDGET (mods->browse.results_loading), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (mods->browse.results_status), FALSE);
  gtk_widget_set_visible (GTK_WIDGET (mods->browse.results_scroller), TRUE);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_scroll (cap, GTK_WIDGET (mods->browse.results_scroller), 1.25, 210);

  const char *pages[] = { "worlds", "servers", "logs", "stats" };
  for (guint i = 0; i < G_N_ELEMENTS (pages); i++)
    {
      select_instance_section (cap, page, pages[i]);
      if (g_str_equal (pages[i], "logs"))
        record_logs (cap);
      else
        record_frame (cap, 2, TRUE);
    }
  close_visible_dialog (cap);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_frame (cap, 1.3, TRUE);

  show_header_popover (cap, "Add", .65);
  AdwDialog *packs = open_modpacks (cap);
  record_scroll (cap, GTK_WIDGET (packs), 1.5, 215);
  close_visible_dialog (cap);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_frame (cap, 1.3, TRUE);

  show_header_popover (cap, "Accounts", .85);
  record_skin (cap);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_frame (cap, 1.3, TRUE);

  show_header_popover (cap, "Main menu", .65);
  AdwDialog *prefs = main_window_create_settings_dialog (cap->win);
  adw_dialog_set_presentation_mode (prefs, ADW_DIALOG_FLOATING);
  adw_dialog_present (prefs, GTK_WIDGET (cap->win));
  wait_for_dialog_ready (cap, prefs);
  wait_ms (200);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_scroll (cap, GTK_WIDGET (prefs), 2.8, 0);
  close_visible_dialog (cap);
  wait_for_frame (GTK_WIDGET (cap->win));
  record_frame (cap, 2.5, TRUE);
  if (fflush (stdout) != 0)
    cap->exit_code = 1;
}

static gboolean
run_capture_idle (gpointer user_data)
{
  CaptureApp *cap = user_data;

  if (cap->mode == CAPTURE_MODE_SCREENSHOTS)
    run_screenshots (cap);
  else
    run_showcase (cap);

  g_application_quit (G_APPLICATION (cap->app));
  return G_SOURCE_REMOVE;
}

static void
load_application_css (void)
{
  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    provider, "/io/github/nuvashalauncher/nuvashalauncher/nuvashalauncher.css");
  gtk_style_context_add_provider_for_display (
    gdk_display_get_default (), GTK_STYLE_PROVIDER (provider),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static void
on_activate (GApplication *app, gpointer user_data)
{
  CaptureApp *cap = user_data;
  AdwStyleManager *style = adw_style_manager_get_default ();

  g_object_set (gtk_settings_get_default (),
                "gtk-enable-animations", FALSE,
                "gtk-cursor-blink", FALSE,
                "gtk-decoration-layout", ":close",
                NULL);
  load_application_css ();
  nuvashalauncher_ui_ensure_icons ();
  adw_style_manager_set_color_scheme (
    style, cap->dark ? ADW_COLOR_SCHEME_FORCE_DARK : ADW_COLOR_SCHEME_FORCE_LIGHT);

  g_autoptr (NuvashaLauncherInstanceManager) manager = nuvashalauncher_instance_manager_new (NULL);
  cap->win = nuvashalauncher_main_window_new (ADW_APPLICATION (app), manager);
  seed_instances_and_account (cap);

  gtk_window_set_default_size (GTK_WINDOW (cap->win), 1010, 674);
  gtk_window_present (GTK_WINDOW (cap->win));
  wait_ms (200);

  cap->renderer = gsk_cairo_renderer_new ();
  g_autoptr (GError) err = NULL;
  if (!gsk_renderer_realize (cap->renderer, NULL, &err))
    {
      g_printerr ("capture-media: failed to realize cairo renderer: %s\n",
                  err != NULL ? err->message : "unknown error");
      cap->exit_code = 1;
      g_application_quit (app);
      return;
    }

  g_idle_add (run_capture_idle, cap);
}

int
main (int argc, char **argv)
{
  CaptureApp cap = {
    .mode = CAPTURE_MODE_SCREENSHOTS,
    .dark = FALSE,
    .fps = 60,
    .exit_code = 0,
  };

  for (int i = 1; i < argc; i++)
    {
      if (g_str_has_prefix (argv[i], "--mode="))
        {
          const char *val = argv[i] + 7;
          if (g_str_equal (val, "showcase"))
            cap.mode = CAPTURE_MODE_SHOWCASE;
          else
            cap.mode = CAPTURE_MODE_SCREENSHOTS;
        }
      else if (g_str_has_prefix (argv[i], "--theme="))
        {
          cap.dark = g_str_equal (argv[i] + 8, "dark");
        }
      else if (g_str_has_prefix (argv[i], "--out="))
        {
          g_free (cap.out_dir);
          cap.out_dir = g_strdup (argv[i] + 6);
        }
      else if (g_str_has_prefix (argv[i], "--fps="))
        {
          cap.fps = MAX (1, atoi (argv[i] + 6));
        }
    }

  if (cap.out_dir == NULL || *cap.out_dir == '\0')
    {
      g_printerr ("Usage: %s --mode=screenshots|showcase --theme=light|dark --out=DIR [--fps=60]\n",
                  argv[0]);
      return 2;
    }

  g_mkdir_with_parents (cap.out_dir, 0755);

  cap.tmp_root = g_dir_make_tmp ("nuvasha-capture-XXXXXX", NULL);
  if (cap.tmp_root == NULL)
    {
      g_printerr ("capture-media: failed to create temp directory\n");
      return 1;
    }

  g_setenv ("NUVASHALAUNCHER_TEST_OFFLINE", "1", TRUE);
  g_setenv ("NUVASHALAUNCHER_TEST_SECRET_STORE", "1", TRUE);
  seed_demo_data (&cap);

  cap.app = adw_application_new ("io.github.nuvashalauncher.nuvashalauncher.capture",
                                 G_APPLICATION_NON_UNIQUE);
  g_signal_connect (cap.app, "activate", G_CALLBACK (on_activate), &cap);
  g_application_run (G_APPLICATION (cap.app), 0, NULL);

  if (cap.renderer != NULL)
    {
      gsk_renderer_unrealize (cap.renderer);
      g_clear_object (&cap.renderer);
    }
  g_clear_pointer (&cap.frame, cairo_surface_destroy);
  g_clear_pointer (&cap.wallpaper, cairo_surface_destroy);
  g_clear_object (&cap.survival);
  g_clear_object (&cap.users_popover);
  g_clear_object (&cap.skin_avatar);
  g_clear_pointer (&cap.account, nuvashalauncher_account_free);
  g_clear_object (&cap.app);
  g_free (cap.preview_skin_path);
  g_free (cap.preview_cape_path);
  g_clear_pointer (&cap.demo_icons, g_ptr_array_unref);
  nuvashalauncher_fs_remove_tree (cap.tmp_root);
  g_free (cap.out_dir);
  g_free (cap.tmp_root);

  return cap.exit_code;
}
