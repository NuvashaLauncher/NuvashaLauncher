/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Automated, deterministic screenshot and showcase-video frame capture tool
 * for Nuvasha Launcher. Drives the real GTK 4 / libadwaita UI against an
 * isolated, seeded temporary XDG directory so both light and dark captures are
 * pixel-aligned and never touch the user's real launcher data. */

#define _POSIX_C_SOURCE 200809L

#include "accounts/accounts.h"
#include "instance/instance-manager.h"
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

typedef enum {
  CAPTURE_MODE_SCREENSHOTS,
  CAPTURE_MODE_SHOWCASE
} CaptureMode;

typedef struct {
  CaptureMode mode;
  gboolean dark;
  char *out_dir;
  char *ext_skins_dir;
  char *ext_steve_path;
  char *ext_cape_path;
  char *ext_server_icons_dir;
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
  char *steve_skin_path;
  char *builders_cape_path;
  GskRenderer *renderer;

  guint frame_index;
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
write_demo_skin_png (const char *path, int variant)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 64);
  cairo_t *cr = cairo_create (surface);

  /* Transparent base */
  cairo_set_operator (cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint (cr);
  cairo_set_operator (cr, CAIRO_OPERATOR_OVER);

  if (variant == 0)
    {
      /* Classic Steve */
      cairo_set_source_rgb (cr, 0.78, 0.58, 0.44); /* skin */
      cairo_rectangle (cr, 0, 8, 32, 8);
      cairo_rectangle (cr, 8, 0, 16, 8);
      cairo_rectangle (cr, 40, 26, 16, 6);
      cairo_rectangle (cr, 32, 58, 16, 6);
      cairo_fill (cr);

      /* Hair */
      cairo_set_source_rgb (cr, 0.24, 0.16, 0.10);
      cairo_rectangle (cr, 8, 0, 8, 8);
      cairo_rectangle (cr, 0, 8, 32, 3);
      cairo_rectangle (cr, 16, 8, 16, 7);
      cairo_rectangle (cr, 0, 11, 8, 2);
      cairo_rectangle (cr, 24, 11, 8, 2);
      cairo_fill (cr);

      /* Eyes + goatee */
      cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
      cairo_rectangle (cr, 9, 12, 2, 1);
      cairo_rectangle (cr, 13, 12, 2, 1);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.26, 0.22, 0.56);
      cairo_rectangle (cr, 10, 12, 1, 1);
      cairo_rectangle (cr, 13, 12, 1, 1);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.52, 0.34, 0.24);
      cairo_rectangle (cr, 10, 14, 4, 2);
      cairo_fill (cr);

      /* Cyan shirt */
      cairo_set_source_rgb (cr, 0.0, 0.62, 0.68);
      cairo_rectangle (cr, 16, 20, 24, 12);
      cairo_rectangle (cr, 20, 16, 16, 4);
      cairo_rectangle (cr, 40, 20, 16, 6);
      cairo_rectangle (cr, 32, 52, 16, 6);
      cairo_fill (cr);

      /* Indigo jeans + grey shoes */
      cairo_set_source_rgb (cr, 0.22, 0.24, 0.52);
      cairo_rectangle (cr, 0, 20, 16, 10);
      cairo_rectangle (cr, 16, 52, 16, 10);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.38, 0.38, 0.40);
      cairo_rectangle (cr, 0, 30, 16, 2);
      cairo_rectangle (cr, 16, 62, 16, 2);
      cairo_fill (cr);
    }
  else if (variant == 1)
    {
      /* Alex */
      cairo_set_source_rgb (cr, 0.92, 0.77, 0.64);
      cairo_rectangle (cr, 0, 8, 32, 8);
      cairo_rectangle (cr, 8, 0, 16, 8);
      cairo_rectangle (cr, 40, 25, 16, 7);
      cairo_rectangle (cr, 32, 57, 16, 7);
      cairo_fill (cr);

      cairo_set_source_rgb (cr, 0.80, 0.42, 0.16); /* ginger hair */
      cairo_rectangle (cr, 8, 0, 8, 8);
      cairo_rectangle (cr, 0, 8, 32, 3);
      cairo_rectangle (cr, 16, 8, 16, 8);
      cairo_fill (cr);

      cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
      cairo_rectangle (cr, 9, 12, 2, 1);
      cairo_rectangle (cr, 13, 12, 2, 1);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.28, 0.56, 0.24);
      cairo_rectangle (cr, 10, 12, 1, 1);
      cairo_rectangle (cr, 13, 12, 1, 1);
      cairo_fill (cr);

      cairo_set_source_rgb (cr, 0.42, 0.64, 0.28); /* green tunic */
      cairo_rectangle (cr, 16, 20, 24, 12);
      cairo_rectangle (cr, 20, 16, 16, 4);
      cairo_rectangle (cr, 40, 20, 16, 5);
      cairo_rectangle (cr, 32, 52, 16, 5);
      cairo_fill (cr);

      cairo_set_source_rgb (cr, 0.36, 0.28, 0.22); /* brown pants */
      cairo_rectangle (cr, 0, 20, 16, 12);
      cairo_rectangle (cr, 16, 52, 16, 12);
      cairo_fill (cr);
    }
  else if (variant == 2)
    {
      /* Enderman */
      cairo_set_source_rgb (cr, 0.08, 0.08, 0.10);
      cairo_rectangle (cr, 0, 8, 32, 8);
      cairo_rectangle (cr, 8, 0, 16, 8);
      cairo_rectangle (cr, 16, 20, 24, 12);
      cairo_rectangle (cr, 40, 20, 16, 12);
      cairo_rectangle (cr, 32, 52, 16, 12);
      cairo_rectangle (cr, 0, 20, 16, 12);
      cairo_rectangle (cr, 16, 52, 16, 12);
      cairo_fill (cr);

      /* Glowing magenta eyes */
      cairo_set_source_rgb (cr, 0.90, 0.52, 0.98);
      cairo_rectangle (cr, 9, 12, 2, 1);
      cairo_rectangle (cr, 13, 12, 2, 1);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.65, 0.14, 0.88);
      cairo_rectangle (cr, 10, 12, 1, 1);
      cairo_rectangle (cr, 13, 12, 1, 1);
      cairo_fill (cr);
    }
  else if (variant == 3)
    {
      /* Diamond Knight */
      cairo_set_source_rgb (cr, 0.24, 0.78, 0.80); /* diamond helm + armor */
      cairo_rectangle (cr, 0, 8, 32, 8);
      cairo_rectangle (cr, 8, 0, 16, 8);
      cairo_rectangle (cr, 16, 20, 24, 12);
      cairo_rectangle (cr, 40, 20, 16, 12);
      cairo_rectangle (cr, 32, 52, 16, 12);
      cairo_rectangle (cr, 0, 20, 16, 12);
      cairo_rectangle (cr, 16, 52, 16, 12);
      cairo_fill (cr);

      /* Visor slit */
      cairo_set_source_rgb (cr, 0.10, 0.12, 0.16);
      cairo_rectangle (cr, 9, 11, 6, 3);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.60, 0.96, 1.0);
      cairo_rectangle (cr, 10, 12, 1, 1);
      cairo_rectangle (cr, 13, 12, 1, 1);
      cairo_fill (cr);
    }
  else
    {
      /* Creeper Hoodie */
      cairo_set_source_rgb (cr, 0.30, 0.72, 0.24);
      cairo_rectangle (cr, 0, 8, 32, 8);
      cairo_rectangle (cr, 8, 0, 16, 8);
      cairo_rectangle (cr, 16, 20, 24, 12);
      cairo_rectangle (cr, 40, 20, 16, 12);
      cairo_rectangle (cr, 32, 52, 16, 12);
      cairo_fill (cr);

      /* Creeper face */
      cairo_set_source_rgb (cr, 0.08, 0.10, 0.08);
      cairo_rectangle (cr, 9, 10, 2, 2);
      cairo_rectangle (cr, 13, 10, 2, 2);
      cairo_rectangle (cr, 11, 12, 2, 2);
      cairo_rectangle (cr, 10, 13, 4, 2);
      cairo_rectangle (cr, 10, 14, 1, 2);
      cairo_rectangle (cr, 13, 14, 1, 2);
      cairo_fill (cr);

      /* Dark jeans */
      cairo_set_source_rgb (cr, 0.18, 0.20, 0.24);
      cairo_rectangle (cr, 0, 20, 16, 12);
      cairo_rectangle (cr, 16, 52, 16, 12);
      cairo_fill (cr);
    }

  cairo_surface_write_to_png (surface, path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}


static void
write_builders_cape_png (const char *path)
{
  /* Standard 64x32 Minecraft cape atlas:
   * Front (visible back of cape): x=1..11, y=1..17
   * Back  (inner side):           x=12..22, y=1..17
   * Edges: top (1..11,0), bottom (11..21,0), left (0,1..17), right (11,1..17).
   * Styled after the Minecraft Builder's Cape (rich slate/stone border,
   * warm terracotta/brick & golden pickaxe/block emblem). */
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 32);
  cairo_t *cr = cairo_create (surface);

  cairo_set_operator (cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint (cr);
  cairo_set_operator (cr, CAIRO_OPERATOR_OVER);

  /* Base cape cloth (warm slate-navy) */
  cairo_set_source_rgb (cr, 0.24, 0.28, 0.36);
  cairo_rectangle (cr, 0, 0, 22, 17);
  cairo_fill (cr);

  /* Stone brick border on outer cape face (x=1..11, y=1..17) */
  cairo_set_source_rgb (cr, 0.48, 0.50, 0.54);
  cairo_rectangle (cr, 1, 1, 10, 16);
  cairo_fill (cr);
  cairo_set_source_rgb (cr, 0.20, 0.24, 0.32);
  cairo_rectangle (cr, 2, 2, 8, 14);
  cairo_fill (cr);

  /* Warm golden-amber builder block / compass emblem in center */
  cairo_set_source_rgb (cr, 0.88, 0.64, 0.22);
  cairo_rectangle (cr, 4, 5, 4, 6);
  cairo_rectangle (cr, 3, 6, 6, 4);
  cairo_fill (cr);
  cairo_set_source_rgb (cr, 0.98, 0.86, 0.42);
  cairo_rectangle (cr, 5, 6, 2, 4);
  cairo_rectangle (cr, 4, 7, 4, 2);
  cairo_fill (cr);

  /* Bottom gold trim */
  cairo_set_source_rgb (cr, 0.82, 0.56, 0.18);
  cairo_rectangle (cr, 2, 14, 8, 1);
  cairo_fill (cr);

  cairo_surface_write_to_png (surface, path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}


static void
write_instance_icon_png (const char *path, int style)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 64);
  cairo_t *cr = cairo_create (surface);

  switch (style)
    {
    case 0: /* Survival: Grass block */
      cairo_set_source_rgb (cr, 0.48, 0.34, 0.22);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.39, 0.27, 0.17);
      for (int y = 24; y < 64; y += 8)
        for (int x = ((y / 8) % 2) * 8; x < 64; x += 16)
          cairo_rectangle (cr, x, y, 8, 8);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.36, 0.68, 0.24);
      cairo_rectangle (cr, 0, 0, 64, 22);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.28, 0.56, 0.18);
      for (int x = 0; x < 64; x += 16)
        cairo_rectangle (cr, x, 18, 8, 10);
      cairo_fill (cr);
      break;

    case 1: /* Vanilla: Crafting table */
      cairo_set_source_rgb (cr, 0.66, 0.46, 0.26);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.40, 0.25, 0.12);
      cairo_rectangle (cr, 0, 0, 64, 6);
      cairo_rectangle (cr, 0, 58, 64, 6);
      cairo_rectangle (cr, 0, 0, 6, 64);
      cairo_rectangle (cr, 58, 0, 6, 64);
      cairo_rectangle (cr, 20, 6, 4, 52);
      cairo_rectangle (cr, 40, 6, 4, 52);
      cairo_rectangle (cr, 6, 20, 52, 4);
      cairo_rectangle (cr, 6, 40, 52, 4);
      cairo_fill (cr);
      break;

    case 2: /* NeoForge Tech: Industrial furnace/redstone core */
      cairo_set_source_rgb (cr, 0.24, 0.26, 0.31);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.36, 0.39, 0.45);
      cairo_rectangle (cr, 6, 6, 52, 52);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.16, 0.17, 0.21);
      cairo_rectangle (cr, 14, 14, 36, 36);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.90, 0.42, 0.16);
      cairo_rectangle (cr, 20, 20, 24, 24);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 1.0, 0.78, 0.28);
      cairo_rectangle (cr, 26, 26, 12, 12);
      cairo_fill (cr);
      break;

    case 3: /* Quilt Shaders: Sunset & ocean prism */
      {
        cairo_pattern_t *grad = cairo_pattern_create_linear (0, 0, 0, 64);
        cairo_pattern_add_color_stop_rgb (grad, 0.0, 0.29, 0.24, 0.62);
        cairo_pattern_add_color_stop_rgb (grad, 0.55, 0.85, 0.44, 0.52);
        cairo_pattern_add_color_stop_rgb (grad, 1.0, 0.98, 0.76, 0.36);
        cairo_set_source (cr, grad);
        cairo_paint (cr);
        cairo_pattern_destroy (grad);
        cairo_set_source_rgb (cr, 1.0, 0.95, 0.75);
        cairo_arc (cr, 32, 34, 12, 0, 6.2831853);
        cairo_fill (cr);
        cairo_set_source_rgb (cr, 0.16, 0.22, 0.44);
        cairo_rectangle (cr, 0, 42, 64, 22);
        cairo_fill (cr);
        cairo_set_source_rgb (cr, 0.98, 0.76, 0.42);
        cairo_rectangle (cr, 18, 46, 28, 4);
        cairo_rectangle (cr, 24, 53, 16, 3);
        cairo_fill (cr);
      }
      break;

    case 4: /* Creative Builds: Quartz & gold pillars */
      cairo_set_source_rgb (cr, 0.91, 0.89, 0.84);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.80, 0.77, 0.71);
      cairo_rectangle (cr, 0, 0, 64, 8);
      cairo_rectangle (cr, 0, 56, 64, 8);
      cairo_rectangle (cr, 16, 8, 6, 48);
      cairo_rectangle (cr, 42, 8, 6, 48);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.88, 0.68, 0.20);
      cairo_rectangle (cr, 0, 8, 64, 4);
      cairo_rectangle (cr, 0, 52, 64, 4);
      cairo_rectangle (cr, 26, 24, 12, 16);
      cairo_fill (cr);
      break;

    default: /* Skyblock: Floating island */
      cairo_set_source_rgb (cr, 0.42, 0.72, 0.96);
      cairo_paint (cr);
      /* Tree */
      cairo_set_source_rgb (cr, 0.46, 0.30, 0.16);
      cairo_rectangle (cr, 38, 18, 6, 18);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.22, 0.56, 0.22);
      cairo_rectangle (cr, 28, 8, 26, 14);
      cairo_fill (cr);
      /* Floating grass + dirt island */
      cairo_set_source_rgb (cr, 0.36, 0.68, 0.24);
      cairo_rectangle (cr, 12, 34, 40, 8);
      cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.50, 0.34, 0.20);
      cairo_rectangle (cr, 16, 42, 32, 8);
      cairo_rectangle (cr, 24, 50, 16, 6);
      cairo_fill (cr);
      break;
    }

  cairo_surface_write_to_png (surface, path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static void
write_world_or_server_icon_png (const char *path, int style)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 64);
  cairo_t *cr = cairo_create (surface);

  switch (style)
    {
    case 0: /* Nuvasha Valley: emerald valley + mountain peaks */
      cairo_set_source_rgb (cr, 0.36, 0.62, 0.90);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.34, 0.32, 0.62);
      cairo_move_to (cr, 0, 44); cairo_line_to (cr, 22, 16); cairo_line_to (cr, 44, 44);
      cairo_close_path (cr); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.48, 0.45, 0.78);
      cairo_move_to (cr, 26, 44); cairo_line_to (cr, 48, 18); cairo_line_to (cr, 64, 44);
      cairo_close_path (cr); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.28, 0.66, 0.30);
      cairo_rectangle (cr, 0, 40, 64, 24); cairo_fill (cr);
      break;
    case 1: /* Aether Citadel: sky clouds + golden arch */
      cairo_set_source_rgb (cr, 0.56, 0.78, 0.98);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.94, 0.94, 0.96);
      cairo_rectangle (cr, 10, 22, 44, 28); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.90, 0.72, 0.22);
      cairo_rectangle (cr, 10, 16, 44, 6);
      cairo_rectangle (cr, 24, 30, 16, 20); cairo_fill (cr);
      break;
    case 2: /* Redstone Lab: circuit board */
      cairo_set_source_rgb (cr, 0.16, 0.17, 0.22);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.86, 0.16, 0.18);
      cairo_rectangle (cr, 8, 28, 48, 8);
      cairo_rectangle (cr, 28, 8, 8, 48); cairo_fill (cr);
      cairo_set_source_rgb (cr, 1.0, 0.52, 0.36);
      cairo_rectangle (cr, 24, 24, 16, 16); cairo_fill (cr);
      break;
    case 3: /* Hardcore Island: deep ocean + warm campfire island */
      cairo_set_source_rgb (cr, 0.10, 0.26, 0.48);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.84, 0.74, 0.48);
      cairo_rectangle (cr, 14, 34, 36, 14); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.95, 0.48, 0.14);
      cairo_rectangle (cr, 26, 18, 12, 16); cairo_fill (cr);
      cairo_set_source_rgb (cr, 1.0, 0.84, 0.26);
      cairo_rectangle (cr, 29, 22, 6, 10); cairo_fill (cr);
      break;
    case 4: /* Prismarine Cove: ocean monument teal */
      cairo_set_source_rgb (cr, 0.12, 0.42, 0.44);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.24, 0.64, 0.62);
      cairo_rectangle (cr, 8, 8, 48, 48); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.74, 0.96, 0.90);
      cairo_rectangle (cr, 20, 20, 24, 24); cairo_fill (cr);
      break;
    case 5: /* Nuvasha emblem: indigo/purple diamond star */
      cairo_set_source_rgb (cr, 0.20, 0.18, 0.38);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.46, 0.44, 0.78);
      cairo_rectangle (cr, 10, 10, 44, 44); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.88, 0.86, 1.0);
      cairo_move_to (cr, 32, 14); cairo_line_to (cr, 50, 32);
      cairo_line_to (cr, 32, 50); cairo_line_to (cr, 14, 32);
      cairo_close_path (cr); cairo_fill (cr);
      break;
    case 6: /* Hypixel gold H shield */
      cairo_set_source_rgb (cr, 0.18, 0.14, 0.10);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.92, 0.72, 0.18);
      cairo_rectangle (cr, 12, 10, 10, 44);
      cairo_rectangle (cr, 42, 10, 10, 44);
      cairo_rectangle (cr, 22, 27, 20, 10); cairo_fill (cr);
      break;
    case 7: /* MCC Island teal/gold crown */
      cairo_set_source_rgb (cr, 0.10, 0.48, 0.56);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.98, 0.80, 0.20);
      cairo_rectangle (cr, 12, 34, 40, 14);
      cairo_rectangle (cr, 12, 20, 8, 14);
      cairo_rectangle (cr, 28, 16, 8, 18);
      cairo_rectangle (cr, 44, 20, 8, 14); cairo_fill (cr);
      break;
    case 8: /* Wynncraft emerald crest */
      cairo_set_source_rgb (cr, 0.12, 0.24, 0.16);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.18, 0.76, 0.40);
      cairo_move_to (cr, 32, 10); cairo_line_to (cr, 50, 26);
      cairo_line_to (cr, 32, 54); cairo_line_to (cr, 14, 26);
      cairo_close_path (cr); cairo_fill (cr);
      break;
    case 9: /* 2b2t obsidian & nether flame */
      cairo_set_source_rgb (cr, 0.10, 0.08, 0.14);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.34, 0.14, 0.46);
      cairo_rectangle (cr, 8, 8, 48, 48); cairo_fill (cr);
      cairo_set_source_rgb (cr, 0.92, 0.34, 0.14);
      cairo_rectangle (cr, 20, 20, 24, 24); cairo_fill (cr);
      break;
    default: /* LAN dev terminal node */
      cairo_set_source_rgb (cr, 0.12, 0.16, 0.14);
      cairo_paint (cr);
      cairo_set_source_rgb (cr, 0.26, 0.82, 0.48);
      cairo_rectangle (cr, 12, 16, 40, 8);
      cairo_rectangle (cr, 12, 30, 28, 8);
      cairo_rectangle (cr, 12, 44, 18, 8); cairo_fill (cr);
      break;
    }

  cairo_surface_write_to_png (surface, path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static void
seed_survival_worlds_and_servers (CaptureApp *cap, const char *instance_dir)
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
    { "nuvasha-valley",  "Nuvasha Valley",  0, 282702026LL, 1796850000000LL, 0 },
    { "aether-citadel",  "Aether Citadel",  1, 121401610LL, 1796780000000LL, 1 },
    { "redstone-lab",    "Redstone Lab",    1,    420028LL, 1796700000000LL, 2 },
    { "hardcore-island", "Hardcore Island", 0,    777405LL, 1796600000000LL, 3 },
    { "prismarine-cove", "Prismarine Cove", 0,    915780LL, 1796500000000LL, 4 },
    { "mountain-base",   "Mountain Base",   0,  20261209LL, 1796400000000LL, 5 },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (worlds); i++)
    {
      g_autofree char *wdir = g_build_filename (saves_dir, worlds[i].folder, NULL);
      g_autofree char *level_dat = g_build_filename (wdir, "level.dat", NULL);
      g_autofree char *icon_png = g_build_filename (wdir, "icon.png", NULL);
      g_mkdir_with_parents (wdir, 0755);

      write_world_or_server_icon_png (icon_png, worlds[i].icon_style);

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

  /* Seed 6 real public Minecraft servers with their real fetched PNG icons. */
  struct {
    const char *name;
    const char *ip;
    int fallback_style;
  } servers[] = {
    { "Hypixel",     "mc.hypixel.net",     6 },
    { "MCC Island",  "play.mccisland.net", 7 },
    { "Wynncraft",   "play.wynncraft.com", 8 },
    { "2b2t",        "2b2t.org",           9 },
    { "CubeCraft",   "play.cubecraft.net", 5 },
    { "Minehut",     "minehut.com",       10 },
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

      if (cap->ext_server_icons_dir != NULL)
        {
          g_autofree char *real_icon =
            g_strdup_printf ("%s/%s.png", cap->ext_server_icons_dir, servers[i].ip);
          if (g_file_get_contents (real_icon, &raw, &raw_len, NULL))
            b64 = g_base64_encode ((const guchar *) raw, raw_len);
        }

      if (b64 == NULL)
        {
          g_autofree char *tmp_icon =
            g_strdup_printf ("%s/.server-icon-%zu.png", instance_dir, i);
          write_world_or_server_icon_png (tmp_icon, servers[i].fallback_style);
          g_clear_pointer (&raw, g_free);
          if (g_file_get_contents (tmp_icon, &raw, &raw_len, NULL))
            b64 = g_base64_encode ((const guchar *) raw, raw_len);
          g_unlink (tmp_icon);
        }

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
  g_autofree char *servers_dat = g_build_filename (instance_dir, "servers.dat", NULL);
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

  const char *lines[] = {
    "[20:14:01] [NuvashaLauncher/INFO]: Launching instance \"Survival\" (Minecraft 1.21.4 · Fabric 0.16.10)",
    "[20:14:01] [NuvashaLauncher/INFO]: Java runtime: Eclipse Temurin 21.0.5 (4096 MiB max heap, GameMode active)",
    "[20:14:02] [NuvashaLauncher/INFO]: Verified 1,428 assets and 42 mods (cache hit 100%, 0 downloads needed)",
    "[20:14:02] [main/INFO]: Loading Minecraft 1.21.4 with Fabric Loader 0.16.10",
    "[20:14:03] [main/INFO]: Loading 42 mods: fabric-api 0.114.0, sodium 0.6.5, iris 1.8.1, lithium 0.14.7, ferritecore 7.1.1",
    "[20:14:04] [Render thread/INFO]: Environment: Environment[sessionHost=https://sessionserver.mojang.com]",
    "[20:14:05] [Render thread/INFO]: Setting user: NuvashaPlayer",
    "[20:14:06] [Render thread/INFO]: Backend library: LWJGL version 3.3.3+5 (Wayland / GNOME)",
    "[20:14:07] [Render thread/INFO]: Reloading ResourceManager: vanilla, fabric, sodium, iris, nuvasha-ui",
    "[20:14:08] [Render thread/INFO]: OpenAL initialized on device PipeWire Default Sink",
    "[20:14:09] [Render thread/INFO]: Created: 1024x512x4 minecraft:textures/atlas/blocks.png-atlas",
    "[20:14:10] [Server thread/INFO]: Starting integrated minecraft server version 1.21.4",
    "[20:14:11] [Server thread/INFO]: Loading world \"Nuvasha Valley\" (seed 282702026)",
    "[20:14:12] [Server thread/INFO]: Preparing start region for dimension minecraft:overworld (142 ms)",
    "[20:14:13] [Server thread/INFO]: NuvashaPlayer joined the game",
    "[20:14:14] [Render thread/WARN]: [Iris] Compiled shaderpack pipeline in 380 ms — 144 FPS steady",
  };

  for (gsize i = 0; i < G_N_ELEMENTS (lines); i++)
    log_line_raw (launcher, "game", lines[i]);
  flush_log_batch (launcher);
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

  g_setenv ("XDG_DATA_HOME", data, TRUE);
  g_setenv ("XDG_CONFIG_HOME", config, TRUE);
  g_setenv ("XDG_CACHE_HOME", cache, TRUE);
  g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);

  /* Copy real downloaded skins if provided by capture-media.sh, otherwise
   * generate local fallback skins. All files use SHA-256 hex filenames matching
   * how Nuvasha Launcher stores cached skins. */
  if (cap->ext_skins_dir != NULL && g_file_test (cap->ext_skins_dir, G_FILE_TEST_IS_DIR))
    {
      g_autoptr (GDir) dir = g_dir_open (cap->ext_skins_dir, 0, NULL);
      const char *entry;
      while (dir != NULL && (entry = g_dir_read_name (dir)) != NULL)
        {
          if (!g_str_has_suffix (entry, ".png"))
            continue;
          g_autofree char *src = g_build_filename (cap->ext_skins_dir, entry, NULL);
          g_autofree char *dst = g_build_filename (skins_dir, entry, NULL);
          g_autofree char *bytes = NULL;
          gsize len = 0;
          if (g_file_get_contents (src, &bytes, &len, NULL))
            g_file_set_contents (dst, bytes, (gssize) len, NULL);
        }
      if (cap->ext_steve_path != NULL && g_file_test (cap->ext_steve_path, G_FILE_TEST_EXISTS))
        cap->steve_skin_path = g_strdup (cap->ext_steve_path);
    }
  else
    {
      const char *skin_seeds[] = {
        "nuvasha-demo-steve",
        "nuvasha-demo-alex",
        "nuvasha-demo-enderman",
        "nuvasha-demo-diamond-knight",
        "nuvasha-demo-creeper-hoodie",
      };
      for (gsize i = 0; i < G_N_ELEMENTS (skin_seeds); i++)
        {
          g_autofree char *hash =
            g_compute_checksum_for_string (G_CHECKSUM_SHA256, skin_seeds[i], -1);
          g_autofree char *filename = g_strconcat (hash, ".png", NULL);
          g_autofree char *path = g_build_filename (skins_dir, filename, NULL);
          write_demo_skin_png (path, (int) i);
          if (i == 0)
            cap->steve_skin_path = g_strdup (path);
        }
    }

  if (cap->ext_cape_path != NULL && g_file_test (cap->ext_cape_path, G_FILE_TEST_EXISTS))
    {
      cap->builders_cape_path = g_strdup (cap->ext_cape_path);
    }
  else
    {
      cap->builders_cape_path = g_build_filename (cap->tmp_root, "builders-cape.png", NULL);
      write_builders_cape_png (cap->builders_cape_path);
    }
}

static void
seed_instances_and_account (CaptureApp *cap)
{
  NuvashaLauncherInstanceManager *manager = cap->win->model->manager;
  g_autofree char *instances_root =
    g_build_filename (cap->tmp_root, "data", "nuvashalauncher", "instances", NULL);
  g_mkdir_with_parents (instances_root, 0755);

  g_autofree char *icons_dir =
    g_build_filename (cap->tmp_root, "data", "nuvashalauncher", "demo-icons", NULL);
  g_mkdir_with_parents (icons_dir, 0755);

  struct {
    const char *name;
    const char *dir;
    const char *mc;
    NuvashaLauncherLoader loader;
    const char *loader_ver;
    gint64 playtime;
    guint launches;
  } demos[] = {
    { "Survival",        "survival",       "1.21.4", NUVASHALAUNCHER_LOADER_FABRIC,   "0.16.10",  98880, 42 },
    { "Vanilla 1.21.4",  "vanilla-1-21",   "1.21.4", NUVASHALAUNCHER_LOADER_VANILLA,  NULL,       11700,  9 },
    { "NeoForge Tech",   "neoforge-tech",  "1.21.1", NUVASHALAUNCHER_LOADER_NEOFORGE, "21.1.119", 24000, 14 },
    { "Quilt Shaders",   "quilt-shaders",  "1.21.1", NUVASHALAUNCHER_LOADER_QUILT,    "0.28.1",    3900,  4 },
    { "Creative Builds", "creative-builds","1.21.4", NUVASHALAUNCHER_LOADER_FABRIC,   "0.16.10",  18400, 12 },
    { "Skyblock",        "skyblock",       "1.20.4", NUVASHALAUNCHER_LOADER_FORGE,    "49.1.0",    8640,  7 },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (demos); i++)
    {
      g_autoptr (GError) error = NULL;
      g_autofree char *dir = g_build_filename (instances_root, demos[i].dir, NULL);
      g_autofree char *icon_path =
        g_strdup_printf ("%s/icon-%zu.png", icons_dir, i);
      g_mkdir_with_parents (dir, 0755);
      write_instance_icon_png (icon_path, (int) i);

      g_autoptr (NuvashaLauncherInstance) inst = nuvashalauncher_instance_manager_create (
        manager, demos[i].name, dir, demos[i].mc, demos[i].loader, demos[i].loader_ver, &error);
      if (inst == NULL)
        continue;

      g_object_set (inst,
                    "icon", icon_path,
                    "play-seconds", (guint64) demos[i].playtime,
                    "launch-count", demos[i].launches,
                    NULL);
      nuvashalauncher_instance_manager_save (manager, NULL);

      if (i == 0)
        {
          /* Seed realistic worlds, servers, mods dir, and logs inside Survival. */
          g_autofree char *mods_dir = g_build_filename (dir, "mods", NULL);
          g_mkdir_with_parents (mods_dir, 0755);
          seed_survival_worlds_and_servers (cap, dir);
          cap->survival = g_object_ref (inst);
        }
    }

  /* Add a demo offline account for the header + skin menu. */
  g_autoptr (GError) acc_err = NULL;
  NuvashaLauncherAccount *acc = nuvashalauncher_account_new_offline ("NuvashaPlayer", &acc_err);
  if (acc != NULL)
    {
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
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create (surface);

  cairo_pattern_t *bg = cairo_pattern_create_linear (0, 0, w, h);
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
  cairo_pattern_destroy (bg);

  /* Soft ambient glow circles */
  cairo_pattern_t *glow1 = cairo_pattern_create_radial (w * 0.22, h * 0.25, 10,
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
  cairo_pattern_destroy (glow1);

  cairo_pattern_t *glow2 = cairo_pattern_create_radial (w * 0.80, h * 0.78, 10,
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
  cairo_pattern_destroy (glow2);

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

      cairo_pattern_t *wave = cairo_pattern_create_linear (0, y_base - h * 0.1, w, h);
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
      cairo_pattern_destroy (wave);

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

  cairo_destroy (cr);
  return surface;
}

static gboolean
write_surface_ppm (cairo_surface_t *surface, const char *path)
{
  FILE *f = fopen (path, "wb");
  if (f == NULL)
    return FALSE;

  int w = cairo_image_surface_get_width (surface);
  int h = cairo_image_surface_get_height (surface);
  int stride = cairo_image_surface_get_stride (surface);
  const unsigned char *data = cairo_image_surface_get_data (surface);
  g_autofree unsigned char *row = g_malloc ((gsize) w * 3);

  fprintf (f, "P6\n%d %d\n255\n", w, h);
  for (int y = 0; y < h; y++)
    {
      const unsigned char *src = data + (gsize) y * (gsize) stride;
      unsigned char *dst = row;
      for (int x = 0; x < w; x++)
        {
          /* CAIRO_FORMAT_ARGB32 is little-endian BGRA */
          dst[0] = src[2];
          dst[1] = src[1];
          dst[2] = src[0];
          src += 4;
          dst += 3;
        }
      fwrite (row, 3, (size_t) w, f);
    }

  return fclose (f) == 0;
}

static gboolean
capture_window_png (CaptureApp *cap, const char *path, gboolean with_wallpaper)
{
  GtkWidget *widget = GTK_WIDGET (cap->win);
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (widget);
  g_autoptr (GskRenderNode) node = NULL;
  int width = 0, height = 0;

  for (int attempt = 0; attempt < 40; attempt++)
    {
      gtk_widget_queue_draw (widget);
      drain_events ();

      width = gtk_widget_get_width (widget);
      height = gtk_widget_get_height (widget);
      if (width > 0 && height > 0)
        {
          g_autoptr (GtkSnapshot) snapshot = gtk_snapshot_new ();
          gdk_paintable_snapshot (paintable, snapshot, width, height);
          node = gtk_snapshot_free_to_node (g_steal_pointer (&snapshot));
          if (node != NULL)
            break;
        }
      wait_ms (50);
    }

  if (node == NULL)
    {
      g_printerr ("capture-media: empty render node (%dx%d) for %s\n", width, height, path);
      return FALSE;
    }

  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, (float) width, (float) height);
  g_autoptr (GdkTexture) texture =
    gsk_renderer_render_texture (cap->renderer, node, &bounds);
  if (texture == NULL)
    {
      g_printerr ("capture-media: failed to render texture for %s\n", path);
      return FALSE;
    }

  if (!with_wallpaper)
    return gdk_texture_save_to_png (texture, path);

  const int pad = 80;
  const int out_w = width + pad * 2;
  const int out_h = height + pad * 2;

  cairo_surface_t *win_surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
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

  cairo_surface_t *bg = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, out_w, out_h);
  cairo_t *cr = cairo_create (bg);
  cairo_set_source_surface (cr, cap->wallpaper, 0, 0);
  cairo_paint (cr);

  /* Soft drop shadow behind the window */
  for (int i = 18; i >= 1; i -= 3)
    {
      double alpha = 0.025 * (19 - i) / 18.0;
      cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, alpha);
      cairo_rectangle (cr, pad - i * 0.5, pad - i * 0.2 + 6, width + i, height + i);
      cairo_fill (cr);
    }

  /* Clip to Adwaita's 12px rounded window corners so corner pixels show the wallpaper */
  const double r = 12.0;
  cairo_save (cr);
  cairo_new_sub_path (cr);
  cairo_arc (cr, pad + width - r, pad + r, r, -G_PI_2, 0);
  cairo_arc (cr, pad + width - r, pad + height - r, r, 0, G_PI_2);
  cairo_arc (cr, pad + r, pad + height - r, r, G_PI_2, G_PI);
  cairo_arc (cr, pad + r, pad + r, r, G_PI, 3 * G_PI_2);
  cairo_close_path (cr);
  cairo_clip (cr);

  cairo_set_source_surface (cr, win_surf, pad, pad);
  cairo_paint (cr);
  cairo_restore (cr);

  cairo_destroy (cr);
  cairo_surface_destroy (win_surf);

  gboolean ok = g_str_has_suffix (path, ".ppm")
                  ? write_surface_ppm (bg, path)
                  : (cairo_surface_write_to_png (bg, path) == CAIRO_STATUS_SUCCESS);
  cairo_surface_destroy (bg);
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
select_instance_section (NuvashaLauncherInstancePage *page, const char *section_name)
{
  if (page == NULL)
    return;

  if (g_strcmp0 (section_name, "stats") == 0)
    {
      GtkListBoxRow *row = gtk_list_box_get_row_at_index (page->stats_list, 0);
      if (row != NULL)
        gtk_list_box_select_row (page->stats_list, row);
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
}

static void
record_hold (CaptureApp *cap, double seconds)
{
  int count = (int) (seconds * cap->fps + 0.5);
  if (count < 1)
    count = 1;

  cap->frame_index++;
  g_autofree char *first = g_strdup_printf ("%s/frame-%06u.ppm", cap->out_dir, cap->frame_index);
  if (!capture_window_png (cap, first, TRUE))
    cap->exit_code = 1;

  if (cap->frame_index == 1)
    {
      g_autofree char *poster = g_build_filename (cap->out_dir, "poster.png", NULL);
      g_unlink (poster);
      if (link (first, poster) != 0)
        capture_window_png (cap, poster, TRUE);
    }

  for (int i = 1; i < count; i++)
    {
      cap->frame_index++;
      g_autofree char *dup = g_strdup_printf ("%s/frame-%06u.ppm", cap->out_dir, cap->frame_index);
      g_unlink (dup);
      if (link (first, dup) != 0)
        capture_window_png (cap, dup, TRUE);
    }
}

static void
record_live (CaptureApp *cap, double seconds)
{
  int count = (int) (seconds * cap->fps + 0.5);
  guint step_ms = (guint) (1000 / MAX (cap->fps, 1));

  for (int i = 0; i < count; i++)
    {
      cap->frame_index++;
      g_autofree char *path = g_strdup_printf ("%s/frame-%06u.ppm", cap->out_dir, cap->frame_index);
      if (!capture_window_png (cap, path, TRUE))
        cap->exit_code = 1;
      wait_ms (step_ms);
    }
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

  /* Select Steve's row in the skin list if present. */
  GtkWidget *lv_w = find_widget_by_type (child, GTK_TYPE_LIST_VIEW);
  if (lv_w != NULL && cap->steve_skin_path != NULL)
    {
      g_autofree char *steve_base = g_path_get_basename (cap->steve_skin_path);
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
                  if (si_url != NULL && g_str_has_suffix (si_url, steve_base))
                    {
                      gtk_single_selection_set_selected (GTK_SINGLE_SELECTION (sel), i);
                      break;
                    }
                }
            }
        }
    }

  GtkWidget *view_w = find_widget_by_type (child, NUVASHALAUNCHER_TYPE_SKIN_VIEW);
  if (view_w != NULL)
    {
      NuvashaLauncherSkinView *view = NUVASHALAUNCHER_SKIN_VIEW (view_w);
      nuvashalauncher_skin_view_set_slim (view, FALSE);
      nuvashalauncher_skin_view_set_cape (view, NULL);
      if (cap->steve_skin_path != NULL)
        {
          g_autoptr (GdkTexture) skin_tex =
            gdk_texture_new_from_filename (cap->steve_skin_path, NULL);
          if (skin_tex != NULL)
            nuvashalauncher_skin_view_set_skin (view, skin_tex);
        }
      gtk_widget_queue_draw (GTK_WIDGET (view));
    }

  wait_ms (200);
}

static void
run_screenshots (CaptureApp *cap)
{
  const char *suffix = cap->dark ? "dark" : "light";

  /* 1. Hero (1562x874) */
  resize_window (cap, 880, 560);
  {
    g_autofree char *path = g_strdup_printf ("%s/hero-%s.png", cap->out_dir, suffix);
    if (!capture_window_png (cap, path, TRUE))
      cap->exit_code = 1;
  }

  /* 2. Explorer: Main menu (1010x674) */
  resize_window (cap, 1010, 674);
  {
    g_autofree char *path = g_strdup_printf ("%s/main-menu-%s.png", cap->out_dir, suffix);
    if (!capture_window_png (cap, path, FALSE))
      cap->exit_code = 1;
  }

  /* 3. Explorer: Instance settings (1010x674) */
  if (cap->survival != NULL)
    {
      open_instance_dialog (cap->win, cap->survival);
      AdwDialog *dlg = adw_application_window_get_visible_dialog (
        ADW_APPLICATION_WINDOW (cap->win));
      wait_for_dialog_ready (cap, dlg);
      g_autofree char *path = g_strdup_printf ("%s/instance-settings-%s.png", cap->out_dir, suffix);
      if (!capture_window_png (cap, path, FALSE))
        cap->exit_code = 1;
      close_visible_dialog (cap);
    }

  /* 4. Explorer: Modpack downloader (1010x674) */
  g_action_group_activate_action (G_ACTION_GROUP (cap->win), "download-modpack", NULL);
  wait_for_dialog_ready (cap, adw_application_window_get_visible_dialog (
    ADW_APPLICATION_WINDOW (cap->win)));
  wait_ms (1500);
  {
    g_autofree char *path = g_strdup_printf ("%s/modpack-downloader-%s.png", cap->out_dir, suffix);
    if (!capture_window_png (cap, path, FALSE))
      cap->exit_code = 1;
  }
  close_visible_dialog (cap);

  /* 5. Explorer: Skin menu (1010x674) */
  if (cap->account != NULL)
    {
      AdwDialog *skin_dlg =
        nuvashalauncher_users_skin_menu_new (cap->users_popover, cap->skin_avatar, cap->account);
      adw_dialog_set_presentation_mode (skin_dlg, ADW_DIALOG_FLOATING);
      adw_dialog_present (skin_dlg, GTK_WIDGET (cap->win));
      wait_for_dialog_ready (cap, skin_dlg);
      configure_skin_dialog (cap, skin_dlg);
      g_autofree char *path = g_strdup_printf ("%s/skin-menu-%s.png", cap->out_dir, suffix);
      if (!capture_window_png (cap, path, FALSE))
        cap->exit_code = 1;
      close_visible_dialog (cap);
    }
}

static GtkScrolledWindow *
find_scrollable_with_overflow (GtkWidget *root)
{
  if (root == NULL)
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
record_smooth_scroll (CaptureApp *cap, GtkWidget *container, double duration_s)
{
  GtkScrolledWindow *scroller = find_scrollable_with_overflow (container);
  if (scroller == NULL)
    {
      record_hold (cap, duration_s);
      return;
    }

  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (scroller);
  double max_val = gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);
  if (max_val <= 10.0)
    {
      record_hold (cap, duration_s);
      return;
    }

  int steps = MAX (1, (int) (duration_s * cap->fps + 0.5));
  for (int i = 1; i <= steps; i++)
    {
      double t = (double) i / (double) steps;
      /* Smooth ease-in-out cubic */
      double eased = t < 0.5 ? 4.0 * t * t * t
                             : 1.0 - ((-2.0 * t + 2.0) * (-2.0 * t + 2.0) * (-2.0 * t + 2.0)) / 2.0;
      gtk_adjustment_set_value (adj, eased * max_val);
      drain_events ();

      cap->frame_index++;
      g_autofree char *path = g_strdup_printf ("%s/frame-%06u.ppm", cap->out_dir, cap->frame_index);
      if (!capture_window_png (cap, path, TRUE))
        cap->exit_code = 1;
    }
}

static void
run_showcase (CaptureApp *cap)
{
  resize_window (cap, 880, 560);

  /* Scene 1: Main menu (2.2s) */
  record_hold (cap, 2.2);

  /* Scene 2: Create Instance dialog (2.5s) */
  g_action_group_activate_action (G_ACTION_GROUP (cap->win), "create-instance", NULL);
  wait_for_dialog_ready (cap, adw_application_window_get_visible_dialog (
    ADW_APPLICATION_WINDOW (cap->win)));
  {
    AdwDialog *dlg = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (cap->win));
    GtkWidget *entry = dlg != NULL ? find_widget_by_type (adw_dialog_get_child (dlg), ADW_TYPE_ENTRY_ROW) : NULL;
    if (entry != NULL)
      {
        const char *text = "Nuvasha Hardcore";
        GString *buf = g_string_new ("");
        for (const char *p = text; *p != '\0'; p++)
          {
            g_string_append_c (buf, *p);
            gtk_editable_set_text (GTK_EDITABLE (entry), buf->str);
            record_live (cap, 0.06);
          }
        g_string_free (buf, TRUE);
      }
  }
  record_hold (cap, 1.1);
  close_visible_dialog (cap);

  /* Scene 3: Instance Settings - General with smooth scroll (4.0s) */
  if (cap->survival != NULL)
    {
      open_instance_dialog (cap->win, cap->survival);
      AdwDialog *dlg = adw_application_window_get_visible_dialog (
        ADW_APPLICATION_WINDOW (cap->win));
      wait_for_dialog_ready (cap, dlg);
      record_hold (cap, 1.0);

      NuvashaLauncherInstancePage *page = dlg != NULL
        ? NUVASHALAUNCHER_INSTANCE_PAGE (
            find_widget_by_type (adw_dialog_get_child (dlg), NUVASHALAUNCHER_TYPE_INSTANCE_PAGE))
        : NULL;

      if (page != NULL)
        {
          GtkWidget *settings_view = adw_view_stack_get_visible_child (page->stack);
          record_smooth_scroll (cap, settings_view, 1.8);
          record_hold (cap, 1.0);
        }

      /* Scene 5: Mods (Installed -> Browse) (3.8s) */
      select_instance_section (page, "mods");
      wait_ms (250);
      record_hold (cap, 1.3);
      if (page != NULL)
        {
          GtkWidget *child = adw_view_stack_get_visible_child (page->stack);
          if (child != NULL && NUVASHALAUNCHER_IS_CONTENT_PAGE (child))
            {
              NuvashaLauncherContentPage *cp = NUVASHALAUNCHER_CONTENT_PAGE (child);
              if (cp->switcher_browse != NULL)
                gtk_toggle_button_set_active (cp->switcher_browse, TRUE);
              wait_ms (1100);
              record_hold (cap, 2.2);
            }
        }

      /* Scene 6: Worlds (6 mock worlds with icons) (2.2s) */
      select_instance_section (page, "worlds");
      wait_ms (450);
      record_hold (cap, 2.2);

      /* Scene 7: Servers (6 mock servers with icons) (2.2s) */
      select_instance_section (page, "servers");
      wait_ms (450);
      record_hold (cap, 2.2);

      /* Scene 8: Logs (mock Nuvasha game log) (2.2s) */
      select_instance_section (page, "logs");
      wait_ms (350);
      record_hold (cap, 2.2);

      /* Scene 9: Stats (27h 28m, 42 launches) (2.0s) */
      select_instance_section (page, "stats");
      wait_ms (350);
      record_hold (cap, 2.0);

      close_visible_dialog (cap);
    }

  /* Scene 10: Modpack Downloader (2.8s) */
  g_action_group_activate_action (G_ACTION_GROUP (cap->win), "download-modpack", NULL);
  wait_for_dialog_ready (cap, adw_application_window_get_visible_dialog (
    ADW_APPLICATION_WINDOW (cap->win)));
  wait_ms (1500);
  record_hold (cap, 2.8);
  close_visible_dialog (cap);

  /* Scene 11: Skin Menu (2.2s) -> Main Menu (1.0s) */
  if (cap->account != NULL)
    {
      AdwDialog *skin_dlg =
        nuvashalauncher_users_skin_menu_new (cap->users_popover, cap->skin_avatar, cap->account);
      adw_dialog_set_presentation_mode (skin_dlg, ADW_DIALOG_FLOATING);
      adw_dialog_present (skin_dlg, GTK_WIDGET (cap->win));
      wait_for_dialog_ready (cap, skin_dlg);
      configure_skin_dialog (cap, skin_dlg);
      record_hold (cap, 2.2);
      close_visible_dialog (cap);
    }

  /* Scene 11: Global Preferences with smooth scroll (3.8s) -> Main Menu (1.0s) */
  {
    AdwDialog *prefs = main_window_create_settings_dialog (cap->win);
    adw_dialog_set_presentation_mode (prefs, ADW_DIALOG_FLOATING);
    adw_dialog_present (prefs, GTK_WIDGET (cap->win));
    wait_for_dialog_ready (cap, prefs);
    record_hold (cap, 1.0);
    record_smooth_scroll (cap, GTK_WIDGET (prefs), 1.8);
    record_hold (cap, 1.0);
    close_visible_dialog (cap);
  }

  record_hold (cap, 1.0);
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
                "gtk-decoration-layout", ":close",
                NULL);
  load_application_css ();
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
    .fps = 30,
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
      else if (g_str_has_prefix (argv[i], "--skins-dir="))
        {
          g_free (cap.ext_skins_dir);
          cap.ext_skins_dir = g_strdup (argv[i] + 12);
        }
      else if (g_str_has_prefix (argv[i], "--steve="))
        {
          g_free (cap.ext_steve_path);
          cap.ext_steve_path = g_strdup (argv[i] + 8);
        }
      else if (g_str_has_prefix (argv[i], "--cape="))
        {
          g_free (cap.ext_cape_path);
          cap.ext_cape_path = g_strdup (argv[i] + 7);
        }
      else if (g_str_has_prefix (argv[i], "--server-icons-dir="))
        {
          g_free (cap.ext_server_icons_dir);
          cap.ext_server_icons_dir = g_strdup (argv[i] + 19);
        }
    }

  if (cap.out_dir == NULL || *cap.out_dir == '\0')
    {
      g_printerr ("Usage: %s --mode=screenshots|showcase --theme=light|dark --out=DIR [--fps=30]\n",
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
  g_clear_object (&cap.survival);
  g_clear_object (&cap.users_popover);
  g_clear_object (&cap.skin_avatar);
  g_clear_pointer (&cap.account, nuvashalauncher_account_free);
  g_clear_object (&cap.app);
  g_free (cap.steve_skin_path);
  g_free (cap.builders_cape_path);
  g_free (cap.ext_skins_dir);
  g_free (cap.ext_steve_path);
  g_free (cap.ext_cape_path);
  g_free (cap.ext_server_icons_dir);
  g_free (cap.out_dir);
  g_free (cap.tmp_root);

  return cap.exit_code;
}
