/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CPU software rasterizer fallback when OpenGL is unavailable. */
#include "skin-view-private.h"

#include <math.h>
#include <string.h>

void
nuvashalauncher_skin_view_update_software_texture (NuvashaLauncherSkinView *self,
                                                   GdkTexture              *texture,
                                                   gboolean                 skin)
{
  int width = 0, height = 0;
  guchar *pixels = nuvashalauncher_skin_view_prepare_texture_pixels (
    self, texture, skin, &width, &height);

  if (skin)
    {
      g_free (self->sw_skin_pixels);
      self->sw_skin_pixels = pixels;
      self->sw_skin_w = width;
      self->sw_skin_h = height;
    }
  else
    {
      g_free (self->sw_cape_pixels);
      self->sw_cape_pixels = pixels;
      self->sw_cape_w = width;
      self->sw_cape_h = height;
    }
}

static void
rasterize_triangles (const NuvashaLauncherSkinVertex *verts,
                     guint                            count,
                     const float                      mvp[16],
                     const guchar                    *tex,
                     int                              tex_w,
                     int                              tex_h,
                     guchar                          *color_buf,
                     float                           *depth_buf,
                     int                              width,
                     int                              height)
{
  if (tex == NULL || tex_w <= 0 || tex_h <= 0)
    return;

  for (guint i = 0; i + 2 < count; i += 3)
    {
      float sx[3], sy[3], sz[3], su[3], sv[3];

      for (int k = 0; k < 3; k++)
        {
          const NuvashaLauncherSkinVertex *vt = &verts[i + k];
          float cx = mvp[0] * vt->x + mvp[4] * vt->y + mvp[8] * vt->z + mvp[12];
          float cy = mvp[1] * vt->x + mvp[5] * vt->y + mvp[9] * vt->z + mvp[13];
          float cz = mvp[2] * vt->x + mvp[6] * vt->y + mvp[10] * vt->z + mvp[14];
          sx[k] = (cx * 0.5f + 0.5f) * (float) width;
          sy[k] = (0.5f - cy * 0.5f) * (float) height;
          sz[k] = cz;
          su[k] = vt->u;
          sv[k] = vt->v;
        }

      float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
      if (fabsf (area) < 1e-6f)
        continue;

      int min_x = MAX (0, (int) floorf (fminf (sx[0], fminf (sx[1], sx[2]))));
      int max_x = MIN (width - 1, (int) ceilf (fmaxf (sx[0], fmaxf (sx[1], sx[2]))));
      int min_y = MAX (0, (int) floorf (fminf (sy[0], fminf (sy[1], sy[2]))));
      int max_y = MIN (height - 1, (int) ceilf (fmaxf (sy[0], fmaxf (sy[1], sy[2]))));
      float inv_area = 1.0f / area;

      for (int y = min_y; y <= max_y; y++)
        {
          float py = (float) y + 0.5f;
          for (int x = min_x; x <= max_x; x++)
            {
              float px = (float) x + 0.5f;
              float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) * inv_area;
              float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) * inv_area;
              float w2 = 1.0f - w0 - w1;
              if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
                continue;

              float z = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
              gsize idx = (gsize) y * (gsize) width + (gsize) x;
              if (z >= depth_buf[idx])
                continue;

              float u = w0 * su[0] + w1 * su[1] + w2 * su[2];
              float v = w0 * sv[0] + w1 * sv[1] + w2 * sv[2];
              int tx = CLAMP ((int) floorf (u * (float) tex_w), 0, tex_w - 1);
              int ty = CLAMP ((int) floorf (v * (float) tex_h), 0, tex_h - 1);
              const guchar *src = tex + ((gsize) ty * (gsize) tex_w + (gsize) tx) * 4;
              if (src[3] < 26)
                continue;

              depth_buf[idx] = z;
              guchar *dst = color_buf + idx * 4;
              if (src[3] == 255)
                {
                  dst[0] = src[0];
                  dst[1] = src[1];
                  dst[2] = src[2];
                  dst[3] = 255;
                }
              else
                {
                  float sa = (float) src[3] / 255.0f;
                  float da = (float) dst[3] / 255.0f;
                  float out_a = sa + da * (1.0f - sa);
                  if (out_a > 0.0f)
                    {
                      dst[0] = (guchar) CLAMP ((src[0] * sa + dst[0] * da * (1.0f - sa)) / out_a, 0.0f, 255.0f);
                      dst[1] = (guchar) CLAMP ((src[1] * sa + dst[1] * da * (1.0f - sa)) / out_a, 0.0f, 255.0f);
                      dst[2] = (guchar) CLAMP ((src[2] * sa + dst[2] * da * (1.0f - sa)) / out_a, 0.0f, 255.0f);
                      dst[3] = (guchar) CLAMP (out_a * 255.0f, 0.0f, 255.0f);
                    }
                }
            }
        }
    }
}

GdkTexture *
nuvashalauncher_skin_view_render_software (NuvashaLauncherSkinView *self,
                                           int                      width,
                                           int                      height)
{
  if (self->sw_skin_pixels == NULL || width <= 0 || height <= 0)
    return NULL;

  gsize pixel_count = (gsize) width * (gsize) height;
  if (pixel_count > self->sw_buf_pixels)
    {
      self->sw_color_buf = g_realloc_n (self->sw_color_buf, pixel_count, 4);
      self->sw_depth_buf = g_renew (float, self->sw_depth_buf, pixel_count);
      self->sw_buf_pixels = pixel_count;
    }

  memset (self->sw_color_buf, 0, pixel_count * 4);
  for (gsize i = 0; i < pixel_count; i++)
    self->sw_depth_buf[i] = 2.0f;

  float mvp[16];
  nuvashalauncher_skin_view_ensure_cached_geometry (self, self->sw_cape_pixels != NULL);
  nuvashalauncher_skin_view_compute_mvp_matrix (self, mvp);

  rasterize_triangles ((const NuvashaLauncherSkinVertex *) self->cached_skin_verts->data,
                       self->skin_vertex_count, mvp,
                       self->sw_skin_pixels, self->sw_skin_w, self->sw_skin_h,
                       self->sw_color_buf, self->sw_depth_buf, width, height);
  if (self->cape_vertex_count > 0 && self->sw_cape_pixels != NULL)
    rasterize_triangles ((const NuvashaLauncherSkinVertex *) self->cached_cape_verts->data,
                         self->cape_vertex_count, mvp,
                         self->sw_cape_pixels, self->sw_cape_w, self->sw_cape_h,
                         self->sw_color_buf, self->sw_depth_buf, width, height);

  g_autoptr (GBytes) bytes = g_bytes_new (self->sw_color_buf, pixel_count * 4);
  return gdk_memory_texture_new (width, height, GDK_MEMORY_R8G8B8A8, bytes,
                                 (gsize) width * 4);
}
