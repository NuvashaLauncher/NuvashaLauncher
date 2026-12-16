/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_SKIN_VIEW_PRIVATE_H
#define NUVASHALAUNCHER_SKIN_VIEW_PRIVATE_H

#include "skin-view.h"
#include <epoxy/gl.h>

G_BEGIN_DECLS

typedef struct
{
  float x, y, z, u, v;
} NuvashaLauncherSkinVertex;

struct _NuvashaLauncherSkinView
{
  GtkGLArea parent_instance;
  GdkTexture *skin;
  GdkTexture *cape;
  GLuint skin_texture;
  GLuint cape_texture;
  GLuint vertex_buffer;
  GLuint vertex_array;
  GLuint program;
  GLint mvp_uniform;
  GLint tex_uniform;
  gboolean slim;
  gboolean slim_texture;
  gboolean ready;
  gboolean software_fallback;
  int viewport_width;
  int viewport_height;
  guchar *sw_skin_pixels;
  int sw_skin_w;
  int sw_skin_h;
  guchar *sw_cape_pixels;
  int sw_cape_w;
  int sw_cape_h;
  double yaw;
  double pitch;
  double drag_x;
  double drag_y;
  gboolean geometry_dirty;
  guint skin_vertex_count;
  guint cape_vertex_count;
  GArray *cached_skin_verts;
  GArray *cached_cape_verts;
  guchar *sw_color_buf;
  float *sw_depth_buf;
  gsize sw_buf_pixels;
  gboolean dragging;
  GdkTexture *sw_cached_texture;
  int sw_cached_w;
  int sw_cached_h;
  gboolean sw_texture_dirty;
};

/* skin-view-mesh.c */
guchar *nuvashalauncher_skin_view_prepare_texture_pixels (
  NuvashaLauncherSkinView *self,
  GdkTexture              *texture,
  gboolean                 skin,
  int                     *out_width,
  int                     *out_height);

void nuvashalauncher_skin_view_ensure_cached_geometry (
  NuvashaLauncherSkinView *self,
  gboolean                 include_cape);

void nuvashalauncher_skin_view_compute_mvp_matrix (
  NuvashaLauncherSkinView *self,
  float                    mvp[16]);

/* skin-view-software.c */
void nuvashalauncher_skin_view_update_software_texture (
  NuvashaLauncherSkinView *self,
  GdkTexture              *texture,
  gboolean                 skin);

GdkTexture *nuvashalauncher_skin_view_render_software (
  NuvashaLauncherSkinView *self,
  int                      width,
  int                      height);

G_END_DECLS

#endif /* NUVASHALAUNCHER_SKIN_VIEW_PRIVATE_H */
