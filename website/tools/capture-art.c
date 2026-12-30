/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "capture-art.h"

#include <cairo.h>
#include <math.h>

G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_surface_t, cairo_surface_destroy)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_t, cairo_destroy)
G_DEFINE_AUTOPTR_CLEANUP_FUNC (cairo_pattern_t, cairo_pattern_destroy)

static void
rect (cairo_t *cr, guint rgb, int x, int y, int w, int h)
{
  cairo_set_source_rgb (cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
  cairo_rectangle (cr, x, y, w, h);
  cairo_fill (cr);
}

static void
save (cairo_surface_t *surface, const char *path)
{
  cairo_status_t status = cairo_surface_write_to_png (surface, path);
  if (status != CAIRO_STATUS_SUCCESS)
    g_error ("Cannot write %s: %s", path, cairo_status_to_string (status));
}

static void
sprite (cairo_t *cr, int x, int y, const char * const *rows, const guint *colors)
{
  for (int j = 0; rows[j]; j++)
    for (int i = 0; rows[j][i]; i++)
      if (rows[j][i] != '.')
        rect (cr, colors[rows[j][i] - '0'], x + i, y + j, 1, 1);
}

/* Skin faces use the same eight pixels for the library thumbnail and the
 * front of the head. Keep the second layer transparent except at the trim. */
void
capture_write_skin (const char *path, guint variant)
{
  static const struct {
    guint ink, hair, highlight, skin, cheek, coat, seam, trim, scarf;
    const char *face[9];
  } looks[] = {
    { 0x222035, 0x592d34, 0x984936, 0xffc092, 0xea8269, 0x218797, 0x155269, 0xffd064, 0xe76130,
      { "11222211", "12221221", "11211321", "13313331", "13033031", "13733731", "14333341", "11344311" } },
    { 0x211933, 0x472a66, 0x9450ad, 0xb96c52, 0x914838, 0x845ad0, 0x4f3d83, 0x94f3f7, 0xf09cbd,
      { "21221122", "12212111", "21311332", "13313331", "13733731", "13033031", "14333341", "21344312" } },
    { 0x183442, 0x346647, 0x75ac49, 0xffcf93, 0xeb8864, 0x669741, 0x365c43, 0xeafb86, 0xed8432,
      { "12222221", "20722702", "21111112", "12333321", "13033031", "13033031", "14333341", "21333312" } },
    { 0x31243d, 0xb64048, 0xf77a54, 0xffceaa, 0xf68574, 0xe55967, 0x883555, 0xffedb5, 0x4bdac1,
      { "12212221", "22221122", "12122112", "13321131", "13033031", "13033031", "14333341", "21344312" } },
    { 0x131932, 0x243359, 0x4463a8, 0x995944, 0x783f3a, 0x3975d5, 0x254982, 0x74ecff, 0xf4a237,
      { "11222211", "12211221", "00000000", "07700770", "07200720", "10000001", "14333341", "11344311" } },
  };
  g_autoptr (cairo_surface_t) surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 64);
  g_autoptr (cairo_t) cr = cairo_create (surface);
  const guint colors[] = { looks[variant].ink, looks[variant].hair, looks[variant].highlight,
                           looks[variant].skin, looks[variant].cheek, looks[variant].coat,
                           looks[variant].seam, looks[variant].trim, looks[variant].scarf };
  rect (cr, colors[1], 8, 0, 8, 8);
  rect (cr, colors[1], 16, 0, 8, 8);
  rect (cr, colors[3], 17, 4, 6, 4);
  rect (cr, colors[4], 18, 4, 4, 1);
  rect (cr, colors[1], 0, 8, 32, 8);
  for (int x = 0; x < 32; x++)
    rect (cr, colors[2], x, 8, 1, 1 + (x * 7 + variant) % 4);
  rect (cr, colors[3], 5, 12, 2, 2);
  rect (cr, colors[3], 17, 12, 2, 2);
  sprite (cr, 8, 8, looks[variant].face, colors);
  if (variant == 0 || variant == 4)
    {
      /* Ribbed beanie with a folded brim and small side label. */
      rect (cr, colors[8], 40, 0, 8, 8);
      rect (cr, colors[8], 32, 8, 32, 2);
      rect (cr, colors[1], 32, 10, 32, 1);
      for (int i = 33; i < 64; i += 3)
        rect (cr, colors[7], i, 8, 1, 1);
      rect (cr, colors[7], 46, 9, 1, 2);
    }
  else
    {
      rect (cr, colors[2], 40, 9, 2, 2);
      rect (cr, colors[7], 46, 9, 1, 2);
      rect (cr, colors[2], 47, 10, 1, 3);
    }

  /* Jacket, cross-body satchel, scarf and belt. */
  rect (cr, colors[8], 20, 16, 8, 4);
  rect (cr, colors[0], 28, 16, 8, 4);
  rect (cr, colors[6], 16, 20, 24, 12);
  const char *jacket[] = {
    "66888866", "55888855", "25577556", "12566556", "51265556", "55125556",
    "55612556", "65561256", "66000116", "11077111", "65566556", "06600660", NULL
  };
  sprite (cr, 20, 20, jacket, colors);
  rect (cr, colors[8], 16, 36, 24, 2);
  rect (cr, colors[7], 21, 36, 5, 1);
  rect (cr, colors[8], 25, 38, 2, 3);
  rect (cr, colors[1], 32, 39, 6, 6);
  rect (cr, colors[2], 32, 39, 6, 2);
  rect (cr, colors[7], 34, 40, 2, 1);
  for (int side = 0; side < 2; side++)
    {
      int arm = side ? 32 : 40, leg = side ? 16 : 0, y = side ? 52 : 20;
      /* Classic 64×64 atlas. Shoulder and palm occupy separate 4×4
       * faces above the right/front/left/back strip of each arm. */
      rect (cr, colors[5], arm + 4, y - 4, 4, 4);
      rect (cr, colors[3], arm + 8, y - 4, 4, 4);
      rect (cr, colors[4], arm + 8, y - 4, 4, 1);
      rect (cr, colors[5], arm, y, 16, 12);
      rect (cr, colors[6], arm, y + 3, 16, 2);
      rect (cr, colors[7], arm, y + 3, 16, 1);
      rect (cr, colors[6], arm, y + 8, 16, 1);
      rect (cr, colors[3], arm, y + 9, 16, 3);
      rect (cr, colors[4], arm, y + 11, 16, 1);
      for (int i = 0; i < 16; i += 4)
        rect (cr, colors[6], arm + i, y + 1, 1, 7);
      rect (cr, 0x354265, leg + 4, y - 4, 4, 4);
      rect (cr, colors[0], leg + 8, y - 4, 4, 4);
      rect (cr, colors[0], leg, y, 16, 12);
      rect (cr, 0x354265, leg + 4, y + 1, 4, 6);
      rect (cr, 0x4e6082, leg + (side ? 5 : 4), y + 5, 3, 2);
      rect (cr, colors[6], leg, y + 7, 16, 2);
      rect (cr, colors[7], leg + 5, y + 8, 2, 1);
      rect (cr, colors[1], leg, y + 9, 16, 2);
      rect (cr, colors[2], leg + 4, y + 10, 4, 1);
    }
  save (surface, path);
}

/* Standard 64x32 Minecraft cape atlas: outer back face at (1,1) 10x16,
 * inner lining at (12,1) 10x16, edges at x=0/11 and y=0. */
void
capture_write_cape (const char *path)
{
  const guint colors[] = {
    0x151930, /* 0: deep lining / shadow */
    0x1d2444, /* 1: dark indigo */
    0x27325c, /* 2: midnight indigo */
    0x334275, /* 3: indigo highlight */
    0xc94a24, /* 4: burnt ember */
    0xe76130, /* 5: warm orange */
    0xffd064, /* 6: gold trim */
    0xfff3c8, /* 7: bright gold glint */
  };
  g_autoptr (cairo_surface_t) surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 64, 32);
  g_autoptr (cairo_t) cr = cairo_create (surface);

  /* Top and bottom 10x1 edges, plus 1x16 side edges. */
  rect (cr, colors[6], 1, 0, 10, 1);
  rect (cr, colors[6], 11, 0, 10, 1);
  rect (cr, colors[1], 0, 1, 1, 16);
  rect (cr, colors[1], 11, 1, 1, 16);
  rect (cr, colors[6], 0, 15, 1, 2);
  rect (cr, colors[6], 11, 15, 1, 2);

  /* Inner lining facing the player's back (12..21, 1..16). */
  rect (cr, colors[0], 12, 1, 10, 16);
  rect (cr, colors[1], 13, 2, 8, 12);
  rect (cr, colors[4], 12, 15, 10, 1);
  rect (cr, colors[6], 12, 16, 10, 1);

  /* Outer back face (1..10, 1..16): midnight cloak with gold trim and compass star. */
  const char *back[] = {
    "6666666666",
    "6233333326",
    "6232222326",
    "6222662226",
    "6226556226",
    "6226776226",
    "6265775626",
    "6265775626",
    "6226556226",
    "6226446226",
    "6222662226",
    "6122222216",
    "6112222116",
    "6144444416",
    "6655665566",
    "6666666666",
    NULL,
  };
  sprite (cr, 1, 1, back, colors);
  save (surface, path);
}

void
capture_write_world (const char *path, guint variant)
{
  /* Sky, horizon, far ridge, near ridge, water, shoreline and pines. */
  static const guint palette[][7] = {
    { 0x689dec, 0xffe9b3, 0x8e93ba, 0x436993, 0x58bed6, 0x8bb447, 0x164c47 },
    { 0x764788, 0xffb665, 0xc46d79, 0x714567, 0xe5725a, 0x803452, 0x302548 },
    { 0x94def4, 0xf6ffff, 0x87b4d4, 0x4274a5, 0x6ab1cd, 0xe7f6ff, 0x233e60 },
    { 0xffb381, 0xffedda, 0xda93aa, 0xb16b85, 0xffb798, 0xe97486, 0x642a4c },
    { 0x2c286c, 0xb998f8, 0x734ab3, 0x492e87, 0x775cd5, 0x434283, 0x1d193e },
    { 0x31afcc, 0xffffb7, 0x53b3a4, 0x1e827b, 0x259cc4, 0xf5cc7c, 0x154b54 }
  };
  const guint *c = palette[variant];
  g_autoptr (cairo_surface_t) surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 96, 96);
  g_autoptr (cairo_t) cr = cairo_create (surface);
  cairo_scale (cr, 2, 2);
  int sun = variant % 2 ? 13 : 34;
  rect (cr, c[0], 0, 0, 48, 48);
  cairo_set_antialias (cr, CAIRO_ANTIALIAS_NONE);
  for (int y = 0; y < 28; y++)
    {
      cairo_set_source_rgba (cr, (c[1] >> 16) / 255., ((c[1] >> 8) & 255) / 255.,
                             (c[1] & 255) / 255., y / 27.);
      cairo_rectangle (cr, 0, y, 48, 1);
      cairo_fill (cr);
    }
  rect (cr, 0xfff3c8, sun - 4, 6, 8, 8);
  rect (cr, c[1], 2, 12, 15, 1);
  rect (cr, c[1], 29, 9, 12, 1);
  rect (cr, c[4], 0, 27, 48, 21);
  for (int x = 0; x < 48; x++)
    {
      int dist = ABS (x - (variant % 2 ? 31 : 16));
      int peak = 10 + dist + ((x + variant) / 3) % 3;
      int ridge = 20 + (int) (4 * sin (x * .19 + variant));
      rect (cr, c[2], x, MIN (peak, ridge), 1, 27 - MIN (peak, ridge));
      if (dist < 5)
        rect (cr, 0xfff6ec, x, peak, 1, 5 - dist + x % 3);
      int hill = 26 - ABS (x - 24) / 3 + (int) (2 * cos (x * .3 + variant));
      if (hill < 27)
        rect (cr, c[3], x, hill, 1, 27 - hill);
      int bank = 49 - ABS (x - 24) * 4 / 5 + x % 3;
      rect (cr, c[5], x, bank, 1, 48 - bank);
      if (x % 4 == 0)
        rect (cr, c[1], sun - 5 + (x * 7 % 10), 27 + x / 3, 2 + x % 3, 1);
    }
  for (int i = 0; i < 7; i++)
    {
      int x = i < 4 ? 2 + i * 4 : 37 + (i - 4) * 5;
      int y = 34 + MIN (x, 48 - x) / 2;
      int height = 9 + (i * 7 + variant * 5) % 14;
      rect (cr, c[6], x, y - height, 2, height + 1);
      for (int j = 0; j < height - 3; j++)
        {
          int radius = j / 4 + (j % 4) / 2;
          rect (cr, c[6], x - radius, y - height + j, 2 * radius + 1, 1);
        }
    }
  if (variant == 0 || variant == 1 || variant == 3)
    {
      rect (cr, c[6], 14, 27, 12, 7);
      rect (cr, 0xffdf8a, 16, 29, 2, 3);
      rect (cr, 0xffdf8a, 22, 29, 2, 3);
      rect (cr, c[6], 23, 22, 2, 6);
      for (int i = 0; i < 6; i++)
        rect (cr, 0x873d37, 12 + i, 27 - i, 16 - 2 * i, 1);
      rect (cr, c[5], 9, 34, 20, 2);
    }
  save (surface, path);
}
