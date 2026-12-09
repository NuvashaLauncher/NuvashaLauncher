/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Skin atlas normalization, 3D player mesh geometry, and MVP matrix math. */
#include "skin-view-private.h"

#include <math.h>
#include <string.h>

static gboolean
pixel_is_black_or_transparent (const guchar *px)
{
  return px[3] < 128 || (px[0] == 0 && px[1] == 0 && px[2] == 0);
}

static gboolean
is_slim_atlas (const guchar *source,
               int           width,
               int           height,
               gsize         stride)
{
  if (width < 56 || height <= 20)
    return FALSE;

  const guchar *p40_20 = source + (gsize) 20 * stride + 40 * 4;
  const guchar *p55_20 = source + (gsize) 20 * stride + 55 * 4;
  if (p55_20[3] < 128 && p40_20[3] >= 128)
    return TRUE;

  if (height < 32)
    return FALSE;

  /* Some editors/converters pad unused slim columns with opaque black
   * instead of alpha=0. Require every pixel in the unused slim columns
   * (54..55, 20..31) and (50..51, 16..19) to be black or transparent, while
   * adjacent slim arm pixels at (53, 20..31) and (49, 16..19) contain
   * non-black pixels. */
  gboolean has_adjacent_side = FALSE;
  for (int y = 20; y < 32; y++)
    {
      if (!pixel_is_black_or_transparent (source + (gsize) y * stride + 54 * 4) ||
          !pixel_is_black_or_transparent (source + (gsize) y * stride + 55 * 4))
        return FALSE;
      if (!pixel_is_black_or_transparent (source + (gsize) y * stride + 53 * 4))
        has_adjacent_side = TRUE;
    }

  gboolean has_adjacent_cap = FALSE;
  for (int y = 16; y < 20; y++)
    {
      if (!pixel_is_black_or_transparent (source + (gsize) y * stride + 50 * 4) ||
          !pixel_is_black_or_transparent (source + (gsize) y * stride + 51 * 4))
        return FALSE;
      if (!pixel_is_black_or_transparent (source + (gsize) y * stride + 49 * 4))
        has_adjacent_cap = TRUE;
    }

  return has_adjacent_side && has_adjacent_cap;
}

static void
expand_slim_arm_region (guchar       *dst,
                        const guchar *src,
                        gsize         stride,
                        int           base_x,
                        int           base_y)
{
  for (int y = base_y; y < base_y + 4; y++)
    {
      guchar *row_dst = dst + (gsize) y * stride + (gsize) base_x * 4;
      const guchar *row_src = src + (gsize) y * stride + (gsize) base_x * 4;

      memcpy (row_dst + 7 * 4, row_src + 6 * 4, 4);
      memcpy (row_dst + 8 * 4, row_src + 7 * 4, 3 * 4);
      memcpy (row_dst + 11 * 4, row_src + 9 * 4, 4);
    }

  for (int y = base_y + 4; y < base_y + 16; y++)
    {
      guchar *row_dst = dst + (gsize) y * stride + (gsize) base_x * 4;
      const guchar *row_src = src + (gsize) y * stride + (gsize) base_x * 4;

      memcpy (row_dst + 7 * 4, row_src + 6 * 4, 4);
      memcpy (row_dst + 8 * 4, row_src + 7 * 4, 4 * 4);
      memcpy (row_dst + 12 * 4, row_src + 11 * 4, 3 * 4);
      memcpy (row_dst + 15 * 4, row_src + 13 * 4, 4);
    }
}

guchar *
nuvashalauncher_skin_view_prepare_texture_pixels (NuvashaLauncherSkinView *self,
                                                  GdkTexture              *texture,
                                                  gboolean                 skin,
                                                  int                     *out_width,
                                                  int                     *out_height)
{
  int width, height;
  gsize stride;
  g_autofree guchar *source = NULL;
  guchar *pixels = NULL;
  g_autofree guchar *normalized = NULL;

  if (texture == NULL)
    {
      if (out_width != NULL) *out_width = 0;
      if (out_height != NULL) *out_height = 0;
      return NULL;
    }

  width = gdk_texture_get_width (texture);
  height = gdk_texture_get_height (texture);
  stride = (gsize) width * 4;
  source = g_malloc (stride * height);
  gdk_texture_download (texture, source, stride);

  /* Slim atlases reserve transparent columns between the three-pixel arm
   * faces. If the user asks to display that atlas with classic four-pixel
   * geometry, those columns must not be sampled as part of the arm. */
  if (skin)
    self->slim_texture = is_slim_atlas (source, width, height, stride);

  /* The legacy skin compatibility path expands a slim atlas to
   * the classic arm layout before drawing it. Without these copied columns,
   * the classic back-arm and bottom-arm UVs land on the unused slim columns
   * (often transparent or black). Keep the source image intact; this only
   * changes the preview. */
  if (skin && !self->slim && self->slim_texture && width == 64 && height == 64)
    {
      g_autofree guchar *expanded = g_memdup2 (source, stride * height);

      expand_slim_arm_region (expanded, source, stride, 40, 16);
      expand_slim_arm_region (expanded, source, stride, 40, 32);
      expand_slim_arm_region (expanded, source, stride, 32, 48);
      expand_slim_arm_region (expanded, source, stride, 48, 48);

      g_free (source);
      source = g_steal_pointer (&expanded);
    }

  /* Expand legacy 64x32 skins to the modern 64x64 atlas. */
  if (skin && width == 64 && height == 32)
    {
      static const int legacy_faces[][6] = {
        { 4, 16, 16, 32, 4, 4 }, { 8, 16, 16, 32, 4, 4 },
        { 0, 20, 24, 32, 4, 12 }, { 4, 20, 16, 32, 4, 12 },
        { 8, 20, 8, 32, 4, 12 }, { 12, 20, 16, 32, 4, 12 },
        { 44, 16, -8, 32, 4, 4 }, { 48, 16, -8, 32, 4, 4 },
        { 40, 20, 0, 32, 4, 12 }, { 44, 20, -8, 32, 4, 12 },
        { 48, 20, -16, 32, 4, 12 }, { 52, 20, -8, 32, 4, 12 }
      };
      gsize old_stride = stride;

      normalized = g_malloc0 (64 * 64 * 4);
      for (int y = 0; y < 32; y++)
        memcpy (normalized + (gsize) y * 64 * 4,
                source + (gsize) y * old_stride, 64 * 4);

      for (guint i = 0; i < G_N_ELEMENTS (legacy_faces); i++)
        {
          int sx = legacy_faces[i][0], sy = legacy_faces[i][1];
          int dx = sx + legacy_faces[i][2], dy = sy + legacy_faces[i][3];
          int rw = legacy_faces[i][4], rh = legacy_faces[i][5];

          for (int y = 0; y < rh; y++)
            for (int x = 0; x < rw; x++)
              memcpy (normalized + (gsize) (dy + y) * 64 * 4 + (gsize) (dx + x) * 4,
                      source + (gsize) (sy + y) * old_stride +
                      (gsize) (sx + rw - 1 - x) * 4, 4);
        }

      g_free (source);
      source = g_steal_pointer (&normalized);
      width = height = 64;
      stride = 64 * 4;
    }

  pixels = g_malloc (stride * height);

  /* Normalize the alpha channel of skin files before giving them to OpenGL.
   * A number of otherwise valid Minecraft skins have
   * transparent pixels in the base-layer atlas regions (often caused by
   * image editors or old skin converters).  Those regions are not optional
   * layers: they are the head, body and limbs and must be opaque. */
  if (skin && width == 64 && (height == 64 || height == 32))
    {
      int opaque_height = MIN (height, 16);

      for (int y = 0; y < opaque_height; y++)
        for (int x = 0; x < MIN (width, 32); x++)
          source[(gsize) y * stride + (gsize) x * 4 + 3] = 255;

      for (int y = 16; y < MIN (height, 32); y++)
        for (int x = 0; x < width; x++)
          source[(gsize) y * stride + (gsize) x * 4 + 3] = 255;

      if (height == 64)
        for (int y = 48; y < 64; y++)
          for (int x = 16; x < 48; x++)
            source[(gsize) y * stride + (gsize) x * 4 + 3] = 255;
    }

  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++)
      {
        guchar *from = source + (gsize) y * stride + (gsize) x * 4;
        guchar *to = pixels + (gsize) y * stride + (gsize) x * 4;
        guchar a = from[3];
        if (a == 0)
          {
            to[0] = 0; to[1] = 0; to[2] = 0; to[3] = 0;
          }
        else if (a == 255)
          {
            to[0] = from[2]; to[1] = from[1]; to[2] = from[0]; to[3] = 255;
          }
        else
          {
            to[0] = (guchar) MIN (255, ((guint) from[2] * 255 + a / 2) / a);
            to[1] = (guchar) MIN (255, ((guint) from[1] * 255 + a / 2) / a);
            to[2] = (guchar) MIN (255, ((guint) from[0] * 255 + a / 2) / a);
            to[3] = a;
          }
      }

  if (out_width != NULL) *out_width = width;
  if (out_height != NULL) *out_height = height;
  return pixels;
}

GBytes *
nuvashalauncher_skin_prepare_classic_upload (GBytes *skin)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = NULL;
  g_autoptr (GBytes) pixels_bytes = NULL;
  g_autoptr (GBytes) result = NULL;
  g_autofree guchar *pixels = NULL;
  g_autofree guchar *source = NULL;
  int width, height;
  gsize stride;
  gboolean slim;

  g_return_val_if_fail (skin != NULL, NULL);

  texture = gdk_texture_new_from_bytes (skin, &error);
  if (texture == NULL)
    return g_bytes_ref (skin);
  width = gdk_texture_get_width (texture);
  height = gdk_texture_get_height (texture);
  if (width != 64 || height != 64)
    return g_bytes_ref (skin);

  stride = (gsize) width * 4;
  pixels = g_malloc (stride * height);
  gdk_texture_download (texture, pixels, stride);
  slim = is_slim_atlas (pixels, width, height, stride);
  if (!slim)
    return g_bytes_ref (skin);
  source = g_memdup2 (pixels, stride * height);

  /* This is the same atlas expansion used by the classic preview above. */
  expand_slim_arm_region (pixels, source, stride, 40, 16);
  expand_slim_arm_region (pixels, source, stride, 40, 32);
  expand_slim_arm_region (pixels, source, stride, 32, 48);
  expand_slim_arm_region (pixels, source, stride, 48, 48);

  /* Match the preview's base-layer alpha normalization as well. */
  for (int y = 0; y < 16; y++)
    for (int x = 0; x < 32; x++)
      pixels[(gsize) y * stride + (gsize) x * 4 + 3] = 255;
  for (int y = 16; y < 32; y++)
    for (int x = 0; x < 64; x++)
      pixels[(gsize) y * stride + (gsize) x * 4 + 3] = 255;
  for (int y = 48; y < 64; y++)
    for (int x = 16; x < 48; x++)
      pixels[(gsize) y * stride + (gsize) x * 4 + 3] = 255;

  pixels_bytes = g_bytes_new_take (g_steal_pointer (&pixels), stride * height);
  g_clear_object (&texture);
  texture = gdk_memory_texture_new (width, height, GDK_MEMORY_DEFAULT,
                                    pixels_bytes, stride);
  result = gdk_texture_save_to_png_bytes (texture);
  return g_steal_pointer (&result);
}

static void
matrix_identity (float *m)
{
  memset (m, 0, sizeof (float) * 16);
  m[0] = m[5] = m[10] = m[15] = 1.f;
}

static void
matrix_multiply (float *out, const float *a, const float *b)
{
  float result[16];
  for (int col = 0; col < 4; col++)
    for (int row = 0; row < 4; row++)
      result[col * 4 + row] =
        a[0 * 4 + row] * b[col * 4 + 0] +
        a[1 * 4 + row] * b[col * 4 + 1] +
        a[2 * 4 + row] * b[col * 4 + 2] +
        a[3 * 4 + row] * b[col * 4 + 3];
  memcpy (out, result, sizeof result);
}

static void
matrix_rotate (float *m, float radians, float x, float y, float z)
{
  float r[16];
  float c = cosf (radians), s = sinf (radians), one = 1.f - c;
  matrix_identity (r);
  r[0] = x * x * one + c; r[4] = x * y * one - z * s; r[8] = x * z * one + y * s;
  r[1] = y * x * one + z * s; r[5] = y * y * one + c; r[9] = y * z * one - x * s;
  r[2] = z * x * one - y * s; r[6] = z * y * one + x * s; r[10] = z * z * one + c;
  matrix_multiply (m, m, r);
}

static void
add_face (GArray *vertices, float x, float y, float z, float w, float h, float d,
          int face, int tx, int ty, int tw, int th, int texture_height)
{
  float x0 = x, x1 = x + w, y0 = y, y1 = y + h, z0 = z, z1 = z + d;
  float u0 = (float) tx / 64.f, u1 = (float) (tx + tw) / 64.f;
  /* GdkTexture downloads rows top-to-bottom and upload_texture keeps that
   * order, so these UVs address the unmirrored atlas directly. */
  float v0 = (float) (ty + th) / texture_height;
  float v1 = (float) ty / texture_height;
  NuvashaLauncherSkinVertex q[4];
  /* Use a triangle-strip order: bottom-left, bottom-right, top-left,
   * top-right. */
  switch (face)
    {
    case 0: q[0]=(NuvashaLauncherSkinVertex){x0,y0,z1,u0,v0}; q[1]=(NuvashaLauncherSkinVertex){x1,y0,z1,u1,v0}; q[2]=(NuvashaLauncherSkinVertex){x0,y1,z1,u0,v1}; q[3]=(NuvashaLauncherSkinVertex){x1,y1,z1,u1,v1}; break;
    case 1: q[0]=(NuvashaLauncherSkinVertex){x1,y0,z1,u0,v0}; q[1]=(NuvashaLauncherSkinVertex){x1,y0,z0,u1,v0}; q[2]=(NuvashaLauncherSkinVertex){x1,y1,z1,u0,v1}; q[3]=(NuvashaLauncherSkinVertex){x1,y1,z0,u1,v1}; break;
    case 2: q[0]=(NuvashaLauncherSkinVertex){x1,y0,z0,u0,v0}; q[1]=(NuvashaLauncherSkinVertex){x0,y0,z0,u1,v0}; q[2]=(NuvashaLauncherSkinVertex){x1,y1,z0,u0,v1}; q[3]=(NuvashaLauncherSkinVertex){x0,y1,z0,u1,v1}; break;
    case 3: q[0]=(NuvashaLauncherSkinVertex){x0,y0,z0,u0,v0}; q[1]=(NuvashaLauncherSkinVertex){x0,y0,z1,u1,v0}; q[2]=(NuvashaLauncherSkinVertex){x0,y1,z0,u0,v1}; q[3]=(NuvashaLauncherSkinVertex){x0,y1,z1,u1,v1}; break;
    case 4: q[0]=(NuvashaLauncherSkinVertex){x0,y0,z0,u0,v1}; q[1]=(NuvashaLauncherSkinVertex){x1,y0,z0,u1,v1}; q[2]=(NuvashaLauncherSkinVertex){x0,y0,z1,u0,v0}; q[3]=(NuvashaLauncherSkinVertex){x1,y0,z1,u1,v0}; break;
    default:q[0]=(NuvashaLauncherSkinVertex){x0,y1,z1,u0,v0}; q[1]=(NuvashaLauncherSkinVertex){x1,y1,z1,u1,v0}; q[2]=(NuvashaLauncherSkinVertex){x0,y1,z0,u0,v1}; q[3]=(NuvashaLauncherSkinVertex){x1,y1,z0,u1,v1}; break;
    }
  guint indices[] = { 0, 1, 2, 1, 2, 3 };
  for (int i = 0; i < 6; i++) g_array_append_val (vertices, q[indices[i]]);
}

static void
add_box (GArray *v, float x, float y, float z, float w, float h, float d,
         int tx, int ty, int texture_w, int texture_h, int texture_d,
         int texture_height)
{
  /* Minecraft's atlas lays a cuboid out as right/front/left/back on the
   * side strip, with top and bottom immediately above it. */
  add_face (v, x, y, z, w, h, d, 0, tx + texture_d, ty + texture_d,
            texture_w, texture_h, texture_height);
  add_face (v, x, y, z, w, h, d, 1, tx + texture_d + texture_w, ty + texture_d,
            texture_d, texture_h, texture_height);
  add_face (v, x, y, z, w, h, d, 2, tx + 2 * texture_d + texture_w, ty + texture_d,
            texture_w, texture_h, texture_height);
  add_face (v, x, y, z, w, h, d, 3, tx, ty + texture_d,
            texture_d, texture_h, texture_height);
  add_face (v, x, y, z, w, h, d, 4, tx + texture_d + texture_w, ty,
            texture_w, texture_d, texture_height);
  add_face (v, x, y, z, w, h, d, 5, tx + texture_d, ty,
            texture_w, texture_d, texture_height);
}

static void
rotate_cape (GArray *vertices)
{
  float radians = 10.8f * (float) G_PI / 180.f;
  float c = cosf (radians), s = sinf (radians);
  for (guint i = 0; i < vertices->len; i++)
    {
      NuvashaLauncherSkinVertex *vertex =
        &g_array_index (vertices, NuvashaLauncherSkinVertex, i);
      float y;

      /* Turn the cape around its Y axis first, putting it behind the player,
       * then let it hang back slightly around X. */
      vertex->x = -vertex->x;
      vertex->z = -vertex->z;
      y = vertex->y;
      vertex->y = y * c - vertex->z * s;
      vertex->z = y * s + vertex->z * c;
    }
}

static void
build_model_vertices (NuvashaLauncherSkinView *self, GArray *v, GArray *cape_v,
                      gboolean include_cape)
{
  int arm_width = self->slim ? 3 : 4;
  int arm_x = 40;

  add_box (v, -4, 0, -4, 8, 8, 8, 0, 0, 8, 8, 8, 64);
  add_box (v, -4, -12, -2, 8, 12, 4, 16, 16, 8, 12, 4, 64);
  add_box (v, -3.9f, -24, -2, 4, 12, 4, 0, 16, 4, 12, 4, 64);
  add_box (v, -.1f, -24, -2, 4, 12, 4, 16, 48, 4, 12, 4, 64);
  add_box (v, -4 - arm_width, -12, -2, arm_width, 12, 4, arm_x, 16, arm_width, 12, 4, 64);
  add_box (v, 4, -12, -2, arm_width, 12, 4, 32, 48, arm_width, 12, 4, 64);
  /* The second layer is slightly larger because it is the hat,
   * jacket, sleeves and trousers layer of the Minecraft skin format. */
  add_box (v, -4.5f, -.5f, -4.5f, 9, 9, 9, 32, 0, 8, 8, 8, 64);
  add_box (v, -4.25f, -12.25f, -2.25f, 8.5f, 12.5f, 4.5f, 16, 32, 8, 12, 4, 64);
  add_box (v, -4.15f, -24.25f, -2.25f, 4.5f, 12.5f, 4.5f, 0, 32, 4, 12, 4, 64);
  add_box (v, -.35f, -24.25f, -2.25f, 4.5f, 12.5f, 4.5f, 0, 48, 4, 12, 4, 64);
  add_box (v, -6 - (arm_width + .5f) / 2.f, -12.25f, -2.25f,
           arm_width + .5f, 12.5f, 4.5f, 40, 32, arm_width, 12, 4, 64);
  add_box (v, 6 - (arm_width + .5f) / 2.f, -12.25f, -2.25f,
           arm_width + .5f, 12.5f, 4.5f, 48, 48, arm_width, 12, 4, 64);

  if (include_cape)
    {
      add_box (cape_v, -5, -16, 2, 10, 16, 1, 0, 0, 10, 16, 1, 32);
      rotate_cape (cape_v);
    }
}

void
nuvashalauncher_skin_view_compute_mvp_matrix (NuvashaLauncherSkinView *self,
                                              float                    mvp[16])
{
  float model[16], rotation[16], projection[16];
  int width = gtk_widget_get_width (GTK_WIDGET (self));
  int height = gtk_widget_get_height (GTK_WIDGET (self));
  float aspect = height > 0 ? (float) width / height : 1.f;

  matrix_identity (rotation);
  matrix_rotate (rotation, (float) self->yaw, 0, 1, 0);
  matrix_rotate (rotation, (float) self->pitch, 1, 0, 0);
  matrix_identity (model);
  model[0] = model[5] = model[10] = .04f;
  model[13] = .30f;
  matrix_multiply (model, rotation, model);
  matrix_identity (projection);
  projection[0] = 1.55f / aspect; projection[5] = 1.55f;
  matrix_multiply (mvp, projection, model);
}

void
nuvashalauncher_skin_view_ensure_cached_geometry (NuvashaLauncherSkinView *self,
                                                  gboolean                 include_cape)
{
  if (self->cached_skin_verts == NULL)
    self->cached_skin_verts = g_array_new (FALSE, FALSE, sizeof (NuvashaLauncherSkinVertex));
  if (self->cached_cape_verts == NULL)
    self->cached_cape_verts = g_array_new (FALSE, FALSE, sizeof (NuvashaLauncherSkinVertex));

  if (!self->geometry_dirty)
    return;

  g_array_set_size (self->cached_skin_verts, 0);
  g_array_set_size (self->cached_cape_verts, 0);
  build_model_vertices (self, self->cached_skin_verts, self->cached_cape_verts,
                        include_cape);
  self->skin_vertex_count = self->cached_skin_verts->len;
  self->cape_vertex_count = self->cached_cape_verts->len;
  self->geometry_dirty = FALSE;
}
