/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "skin-view.h"

#include <epoxy/gl.h>
#include <math.h>

typedef struct { float x, y, z, u, v; } Vertex;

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
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinView, nuvashalauncher_skin_view, GTK_TYPE_GL_AREA)

static const char *vertex_shader =
  "#version 330 core\n"
  "in vec3 position; in vec2 texcoord; out vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader =
  "#version 330 core\n"
  "in vec2 uv; uniform sampler2D texture0; out vec4 color;\n"
  "void main() { color = texture(texture0, uv); if (color.a < 0.1) discard; }\n";

static const char *vertex_shader_legacy =
  "#version 120\n"
  "attribute vec3 position; attribute vec2 texcoord; varying vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader_legacy =
  "#version 120\n"
  "varying vec2 uv; uniform sampler2D texture0;\n"
  "void main() { gl_FragColor = texture2D(texture0, uv); if (gl_FragColor.a < 0.1) discard; }\n";

static const char *vertex_shader_es =
  "precision mediump float; attribute vec3 position; attribute vec2 texcoord; varying vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader_es =
  "precision mediump float; varying vec2 uv; uniform sampler2D texture0;\n"
  "void main() { gl_FragColor = texture2D(texture0, uv); if (gl_FragColor.a < 0.1) discard; }\n";

static GLuint
compile_shader (GLenum type, const char *source)
{
  GLint compiled = GL_FALSE;
  char log[1024] = { 0 };
  GLuint shader = glCreateShader (type);
  glShaderSource (shader, 1, &source, NULL);
  glCompileShader (shader);
  glGetShaderiv (shader, GL_COMPILE_STATUS, &compiled);
  if (!compiled)
    {
      glGetShaderInfoLog (shader, sizeof log - 1, NULL, log);
      g_warning ("Skin preview shader compilation failed: %s", log);
      glDeleteShader (shader);
      return 0;
    }
  return shader;
}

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

static guchar *
prepare_texture_pixels (NuvashaLauncherSkinView *self, GdkTexture *texture,
                        gboolean skin, int *out_width, int *out_height)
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

static void
upload_texture (NuvashaLauncherSkinView *self, GdkTexture *texture, GLuint *handle,
                gboolean skin)
{
  int width = 0, height = 0;
  g_autofree guchar *pixels = prepare_texture_pixels (self, texture, skin, &width, &height);

  if (pixels == NULL)
    {
      if (*handle != 0)
        glDeleteTextures (1, handle);
      *handle = 0;
      return;
    }

  if (*handle == 0)
    glGenTextures (1, handle);
  glBindTexture (GL_TEXTURE_2D, *handle);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, pixels);
  glBindTexture (GL_TEXTURE_2D, 0);
}

static void
update_software_texture (NuvashaLauncherSkinView *self, GdkTexture *texture,
                         gboolean skin)
{
  int width = 0, height = 0;
  guchar *pixels = prepare_texture_pixels (self, texture, skin, &width, &height);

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
  Vertex q[4];
  /* Use a triangle-strip order: bottom-left, bottom-right, top-left,
   * top-right. */
  switch (face)
    {
    case 0: q[0]=(Vertex){x0,y0,z1,u0,v0}; q[1]=(Vertex){x1,y0,z1,u1,v0}; q[2]=(Vertex){x0,y1,z1,u0,v1}; q[3]=(Vertex){x1,y1,z1,u1,v1}; break;
    case 1: q[0]=(Vertex){x1,y0,z1,u0,v0}; q[1]=(Vertex){x1,y0,z0,u1,v0}; q[2]=(Vertex){x1,y1,z1,u0,v1}; q[3]=(Vertex){x1,y1,z0,u1,v1}; break;
    case 2: q[0]=(Vertex){x1,y0,z0,u0,v0}; q[1]=(Vertex){x0,y0,z0,u1,v0}; q[2]=(Vertex){x1,y1,z0,u0,v1}; q[3]=(Vertex){x0,y1,z0,u1,v1}; break;
    case 3: q[0]=(Vertex){x0,y0,z0,u0,v0}; q[1]=(Vertex){x0,y0,z1,u1,v0}; q[2]=(Vertex){x0,y1,z0,u0,v1}; q[3]=(Vertex){x0,y1,z1,u1,v1}; break;
    case 4: q[0]=(Vertex){x0,y0,z0,u0,v1}; q[1]=(Vertex){x1,y0,z0,u1,v1}; q[2]=(Vertex){x0,y0,z1,u0,v0}; q[3]=(Vertex){x1,y0,z1,u1,v0}; break;
    default:q[0]=(Vertex){x0,y1,z1,u0,v0}; q[1]=(Vertex){x1,y1,z1,u1,v0}; q[2]=(Vertex){x0,y1,z0,u0,v1}; q[3]=(Vertex){x1,y1,z0,u1,v1}; break;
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
      Vertex *vertex = &g_array_index (vertices, Vertex, i);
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

static void
compute_mvp_matrix (NuvashaLauncherSkinView *self, float mvp[16])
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

static void
ensure_cached_geometry (NuvashaLauncherSkinView *self, gboolean include_cape)
{
  if (self->cached_skin_verts == NULL)
    self->cached_skin_verts = g_array_new (FALSE, FALSE, sizeof (Vertex));
  if (self->cached_cape_verts == NULL)
    self->cached_cape_verts = g_array_new (FALSE, FALSE, sizeof (Vertex));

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

static void
draw_model (NuvashaLauncherSkinView *self)
{
  float mvp[16];

  if (self->skin == NULL || self->skin_texture == 0 || self->program == 0)
    return;

  if (self->geometry_dirty)
    {
      ensure_cached_geometry (self, self->cape_texture != 0);

      g_autoptr (GArray) combined = g_array_sized_new (
        FALSE, FALSE, sizeof (Vertex),
        self->skin_vertex_count + self->cape_vertex_count);
      if (self->skin_vertex_count > 0)
        g_array_append_vals (combined, self->cached_skin_verts->data,
                             self->skin_vertex_count);
      if (self->cape_vertex_count > 0)
        g_array_append_vals (combined, self->cached_cape_verts->data,
                             self->cape_vertex_count);

      if (self->vertex_array != 0)
        glBindVertexArray (self->vertex_array);
      glBindBuffer (GL_ARRAY_BUFFER, self->vertex_buffer);
      glBufferData (GL_ARRAY_BUFFER,
                    (GLsizeiptr) (combined->len * sizeof (Vertex)),
                    combined->data, GL_STATIC_DRAW);
      if (self->vertex_array != 0)
        {
          glEnableVertexAttribArray (0);
          glEnableVertexAttribArray (1);
          glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof (Vertex), (void *) 0);
          glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, sizeof (Vertex),
                                 (void *) (3 * sizeof (float)));
        }
    }

  compute_mvp_matrix (self, mvp);
  glUseProgram (self->program);
  glUniformMatrix4fv (self->mvp_uniform, 1, GL_FALSE, mvp);
  glActiveTexture (GL_TEXTURE0);
  glUniform1i (self->tex_uniform, 0);

  if (self->vertex_array != 0)
    {
      glBindVertexArray (self->vertex_array);
    }
  else
    {
      glBindBuffer (GL_ARRAY_BUFFER, self->vertex_buffer);
      glEnableVertexAttribArray (0);
      glEnableVertexAttribArray (1);
      glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof (Vertex), (void *) 0);
      glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, sizeof (Vertex),
                             (void *) (3 * sizeof (float)));
    }

  glBindTexture (GL_TEXTURE_2D, self->skin_texture);
  glDrawArrays (GL_TRIANGLES, 0, (GLsizei) self->skin_vertex_count);
  if (self->cape_vertex_count > 0 && self->cape_texture != 0)
    {
      glBindTexture (GL_TEXTURE_2D, self->cape_texture);
      glDrawArrays (GL_TRIANGLES, (GLint) self->skin_vertex_count,
                    (GLsizei) self->cape_vertex_count);
    }

  if (self->vertex_array != 0)
    {
      glBindVertexArray (0);
    }
  else
    {
      glDisableVertexAttribArray (0);
      glDisableVertexAttribArray (1);
    }
  glBindBuffer (GL_ARRAY_BUFFER, 0);
  glBindTexture (GL_TEXTURE_2D, 0);
  glUseProgram (0);
}

static void
on_realize (GtkGLArea *area)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (area);
  const char *vs_source;
  const char *fs_source;
  GLint linked = GL_FALSE;
  char log[1024] = { 0 };
  int major = 0, minor = 0;
  gtk_gl_area_make_current (area);
  if (gtk_gl_area_get_error (area) != NULL)
    {
      self->software_fallback = TRUE;
      update_software_texture (self, self->skin, TRUE);
      update_software_texture (self, self->cape, FALSE);
      return;
    }
  gdk_gl_context_get_version (gtk_gl_area_get_context (area), &major, &minor);
  if (gdk_gl_context_get_use_es (gtk_gl_area_get_context (area)))
    {
      vs_source = vertex_shader_es;
      fs_source = fragment_shader_es;
    }
  else if (major > 3 || (major == 3 && minor >= 3))
    {
      vs_source = vertex_shader;
      fs_source = fragment_shader;
    }
  else
    {
      vs_source = vertex_shader_legacy;
      fs_source = fragment_shader_legacy;
    }
  GLuint vs = compile_shader (GL_VERTEX_SHADER, vs_source);
  GLuint fs = compile_shader (GL_FRAGMENT_SHADER, fs_source);
  if (vs == 0 || fs == 0)
    {
      if (vs != 0)
        glDeleteShader (vs);
      if (fs != 0)
        glDeleteShader (fs);
      GError *err = g_error_new_literal (GDK_GL_ERROR, GDK_GL_ERROR_COMPILATION_FAILED,
                                         "Skin preview shader compilation failed");
      gtk_gl_area_set_error (area, err);
      g_error_free (err);
      self->software_fallback = TRUE;
      update_software_texture (self, self->skin, TRUE);
      update_software_texture (self, self->cape, FALSE);
      return;
    }
  self->program = glCreateProgram (); glAttachShader (self->program, vs); glAttachShader (self->program, fs);
  glBindAttribLocation (self->program, 0, "position"); glBindAttribLocation (self->program, 1, "texcoord");
  glLinkProgram (self->program);
  glGetProgramiv (self->program, GL_LINK_STATUS, &linked);
  if (!linked)
    {
      glGetProgramInfoLog (self->program, sizeof log - 1, NULL, log);
      g_warning ("Skin preview shader link failed: %s", log);
      GError *err = g_error_new_literal (GDK_GL_ERROR, GDK_GL_ERROR_LINK_FAILED, log);
      gtk_gl_area_set_error (area, err);
      g_error_free (err);
      glDeleteShader (vs); glDeleteShader (fs);
      glDeleteProgram (self->program); self->program = 0;
      self->software_fallback = TRUE;
      update_software_texture (self, self->skin, TRUE);
      update_software_texture (self, self->cape, FALSE);
      return;
    }
  glDeleteShader (vs); glDeleteShader (fs);
  self->mvp_uniform = glGetUniformLocation (self->program, "mvp");
  self->tex_uniform = glGetUniformLocation (self->program, "texture0");
  self->ready = TRUE;
  self->geometry_dirty = TRUE;
  glGenBuffers (1, &self->vertex_buffer);
  if (major >= 3)
    glGenVertexArrays (1, &self->vertex_array);
  upload_texture (self, self->skin, &self->skin_texture, TRUE);
  upload_texture (self, self->cape, &self->cape_texture, FALSE);
}

static void
on_unrealize (GtkGLArea *area)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (area);
  if (gtk_gl_area_get_context (area) == NULL)
    return;
  gtk_gl_area_make_current (area);
  if (gtk_gl_area_get_error (area) != NULL)
    return;
  if (self->skin_texture) glDeleteTextures (1, &self->skin_texture);
  if (self->cape_texture) glDeleteTextures (1, &self->cape_texture);
  if (self->vertex_buffer) glDeleteBuffers (1, &self->vertex_buffer);
  if (self->vertex_array) glDeleteVertexArrays (1, &self->vertex_array);
  if (self->program) glDeleteProgram (self->program);
  self->skin_texture = self->cape_texture = self->program = self->vertex_buffer = self->vertex_array = 0;
  self->skin_vertex_count = 0;
  self->cape_vertex_count = 0;
  self->geometry_dirty = TRUE;
  self->ready = FALSE;
  gdk_gl_context_clear_current ();
}

static gboolean
on_render (GtkGLArea *area, GdkGLContext *context G_GNUC_UNUSED)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (area);
  int scale = gtk_widget_get_scale_factor (GTK_WIDGET (area));
  int width = gtk_widget_get_width (GTK_WIDGET (area)) * scale;
  int height = gtk_widget_get_height (GTK_WIDGET (area)) * scale;

  if (width <= 0 || height <= 0)
    return TRUE;

  glViewport (0, 0, width, height);
  glClearColor (0.f, 0.f, 0.f, 0.f);
  glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable (GL_DEPTH_TEST); glEnable (GL_BLEND); glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  if (self->ready && self->program != 0) draw_model (self);
  return TRUE;
}

static void
on_drag_begin (GtkGestureDrag *gesture G_GNUC_UNUSED, double start_x G_GNUC_UNUSED,
               double start_y G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSkinView *self = user_data;
  self->drag_x = self->drag_y = 0;
  self->dragging = TRUE;
}

static void
on_drag_end (GtkGestureDrag *gesture G_GNUC_UNUSED, double offset_x G_GNUC_UNUSED,
             double offset_y G_GNUC_UNUSED, gpointer user_data)
{
  NuvashaLauncherSkinView *self = user_data;

  if (self->dragging)
    {
      self->dragging = FALSE;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

static void
on_drag_cancel (GtkGesture *gesture G_GNUC_UNUSED, GdkEventSequence *sequence G_GNUC_UNUSED,
                gpointer user_data)
{
  NuvashaLauncherSkinView *self = user_data;

  if (self->dragging)
    {
      self->dragging = FALSE;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

static void
on_drag_update (GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data)
{
  NuvashaLauncherSkinView *self = user_data;
  self->yaw += (offset_x - self->drag_x) * .01;
  self->pitch += (offset_y - self->drag_y) * .01;
  self->drag_x = offset_x;
  self->drag_y = offset_y;
  if (self->pitch > 1.2) self->pitch = 1.2;
  if (self->pitch < -1.2) self->pitch = -1.2;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
rasterize_triangles (const Vertex *verts, guint count, const float mvp[16],
                     const guchar *tex, int tex_w, int tex_h,
                     guchar *color_buf, float *depth_buf, int width, int height)
{
  if (tex == NULL || tex_w <= 0 || tex_h <= 0)
    return;

  for (guint i = 0; i + 2 < count; i += 3)
    {
      float sx[3], sy[3], sz[3], su[3], sv[3];

      for (int k = 0; k < 3; k++)
        {
          const Vertex *vt = &verts[i + k];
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

static GdkTexture *
render_software_texture (NuvashaLauncherSkinView *self, int width, int height)
{
  if (self->sw_skin_pixels == NULL || width <= 0 || height <= 0)
    return NULL;

  gsize pixel_count = (gsize) width * (gsize) height;
  if (pixel_count > self->sw_buf_pixels)
    {
      self->sw_color_buf = g_realloc (self->sw_color_buf, pixel_count * 4);
      self->sw_depth_buf = g_renew (float, self->sw_depth_buf, pixel_count);
      self->sw_buf_pixels = pixel_count;
    }

  memset (self->sw_color_buf, 0, pixel_count * 4);
  for (gsize i = 0; i < pixel_count; i++)
    self->sw_depth_buf[i] = 2.0f;

  float mvp[16];
  ensure_cached_geometry (self, self->sw_cape_pixels != NULL);
  compute_mvp_matrix (self, mvp);

  rasterize_triangles ((const Vertex *) self->cached_skin_verts->data,
                       self->skin_vertex_count, mvp,
                       self->sw_skin_pixels, self->sw_skin_w, self->sw_skin_h,
                       self->sw_color_buf, self->sw_depth_buf, width, height);
  if (self->cape_vertex_count > 0 && self->sw_cape_pixels != NULL)
    rasterize_triangles ((const Vertex *) self->cached_cape_verts->data,
                         self->cape_vertex_count, mvp,
                         self->sw_cape_pixels, self->sw_cape_w, self->sw_cape_h,
                         self->sw_color_buf, self->sw_depth_buf, width, height);

  g_autoptr (GBytes) bytes = g_bytes_new (self->sw_color_buf, pixel_count * 4);
  return gdk_memory_texture_new (width, height, GDK_MEMORY_R8G8B8A8, bytes,
                                 (gsize) width * 4);
}

static void
nuvashalauncher_skin_view_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (widget);

  if (!self->software_fallback && gtk_gl_area_get_error (GTK_GL_AREA (widget)) == NULL)
    {
      GTK_WIDGET_CLASS (nuvashalauncher_skin_view_parent_class)->snapshot (widget, snapshot);
      return;
    }

  if (!self->software_fallback)
    {
      self->software_fallback = TRUE;
      if (self->skin != NULL && self->sw_skin_pixels == NULL)
        update_software_texture (self, self->skin, TRUE);
      if (self->cape != NULL && self->sw_cape_pixels == NULL)
        update_software_texture (self, self->cape, FALSE);
    }

  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  if (w <= 0 || h <= 0)
    return;
  int scale = gtk_widget_get_scale_factor (widget);
  int rw = self->dragging ? MAX (1, (w * scale) / 2) : w * scale;
  int rh = self->dragging ? MAX (1, (h * scale) / 2) : h * scale;
  g_autoptr (GdkTexture) tex = render_software_texture (self, rw, rh);
  if (tex != NULL)
    gtk_snapshot_append_texture (snapshot, tex, &GRAPHENE_RECT_INIT (0, 0, (float) w, (float) h));
}

static void
nuvashalauncher_skin_view_dispose (GObject *object)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (object);
  g_clear_object (&self->skin); g_clear_object (&self->cape);
  g_clear_pointer (&self->sw_skin_pixels, g_free);
  g_clear_pointer (&self->sw_cape_pixels, g_free);
  g_clear_pointer (&self->sw_color_buf, g_free);
  g_clear_pointer (&self->sw_depth_buf, g_free);
  self->sw_buf_pixels = 0;
  g_clear_pointer (&self->cached_skin_verts, g_array_unref);
  g_clear_pointer (&self->cached_cape_verts, g_array_unref);
  G_OBJECT_CLASS (nuvashalauncher_skin_view_parent_class)->dispose (object);
}

static void
nuvashalauncher_skin_view_realize (GtkWidget *widget)
{
  GTK_WIDGET_CLASS (nuvashalauncher_skin_view_parent_class)->realize (widget);
  on_realize (GTK_GL_AREA (widget));
}

static void
nuvashalauncher_skin_view_unrealize (GtkWidget *widget)
{
  on_unrealize (GTK_GL_AREA (widget));
  GTK_WIDGET_CLASS (nuvashalauncher_skin_view_parent_class)->unrealize (widget);
}

static void
nuvashalauncher_skin_view_class_init (NuvashaLauncherSkinViewClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);
  GtkGLAreaClass *gl_class = GTK_GL_AREA_CLASS (klass);

  object_class->dispose = nuvashalauncher_skin_view_dispose;
  widget_class->realize = nuvashalauncher_skin_view_realize;
  widget_class->unrealize = nuvashalauncher_skin_view_unrealize;
  widget_class->snapshot = nuvashalauncher_skin_view_snapshot;
  gl_class->render = on_render;
}

static void
nuvashalauncher_skin_view_init (NuvashaLauncherSkinView *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();
  gtk_gl_area_set_has_depth_buffer (GTK_GL_AREA (self), TRUE);
  gtk_gl_area_set_auto_render (GTK_GL_AREA (self), TRUE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_drag_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  /* The atlas front is on the opposite side of the initial model view. */
  self->yaw = G_PI; self->pitch = 0;
  self->geometry_dirty = TRUE;
}

void
nuvashalauncher_skin_view_set_skin (NuvashaLauncherSkinView *self, GdkTexture *texture)
{
  g_set_object (&self->skin, texture);
  self->geometry_dirty = TRUE;
  if (self->software_fallback)
    update_software_texture (self, texture, TRUE);
  else if (self->ready)
    {
      gtk_gl_area_make_current (GTK_GL_AREA (self));
      if (gtk_gl_area_get_error (GTK_GL_AREA (self)) == NULL)
        upload_texture (self, texture, &self->skin_texture, TRUE);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
nuvashalauncher_skin_view_set_cape (NuvashaLauncherSkinView *self, GdkTexture *texture)
{
  g_set_object (&self->cape, texture);
  self->geometry_dirty = TRUE;
  if (self->software_fallback)
    update_software_texture (self, texture, FALSE);
  else if (self->ready)
    {
      gtk_gl_area_make_current (GTK_GL_AREA (self));
      if (gtk_gl_area_get_error (GTK_GL_AREA (self)) == NULL)
        upload_texture (self, texture, &self->cape_texture, FALSE);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
nuvashalauncher_skin_view_set_slim (NuvashaLauncherSkinView *self, gboolean slim)
{
  self->slim = slim;
  self->geometry_dirty = TRUE;
  if (self->software_fallback)
    update_software_texture (self, self->skin, TRUE);
  else if (self->ready)
    {
      gtk_gl_area_make_current (GTK_GL_AREA (self));
      if (gtk_gl_area_get_error (GTK_GL_AREA (self)) == NULL)
        upload_texture (self, self->skin, &self->skin_texture, TRUE);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
