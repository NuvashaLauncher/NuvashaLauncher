/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Interactive 3D Minecraft skin preview widget (OpenGL with CPU fallback). */
#include "skin-view-private.h"

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinView, nuvashalauncher_skin_view, GTK_TYPE_GL_AREA)

static const char *vertex_shader =
  "#version 150 core\n"
  "in vec3 position; in vec2 texcoord; out vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader =
  "#version 150 core\n"
  "in vec2 uv; uniform sampler2D texture0; out vec4 color;\n"
  "void main() { vec4 c = texture(texture0, uv); if (c.a < 0.1) discard; color = vec4(c.rgb * c.a, c.a); }\n";

static const char *vertex_shader_legacy =
  "#version 120\n"
  "attribute vec3 position; attribute vec2 texcoord; varying vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader_legacy =
  "#version 120\n"
  "varying vec2 uv; uniform sampler2D texture0;\n"
  "void main() { vec4 c = texture2D(texture0, uv); if (c.a < 0.1) discard; gl_FragColor = vec4(c.rgb * c.a, c.a); }\n";

static const char *vertex_shader_es =
  "precision mediump float; attribute vec3 position; attribute vec2 texcoord; varying vec2 uv;\n"
  "uniform mat4 mvp;\n"
  "void main() { uv = texcoord; gl_Position = mvp * vec4(position, 1.0); }\n";

static const char *fragment_shader_es =
  "precision mediump float; varying vec2 uv; uniform sampler2D texture0;\n"
  "void main() { vec4 c = texture2D(texture0, uv); if (c.a < 0.1) discard; gl_FragColor = vec4(c.rgb * c.a, c.a); }\n";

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

static void
upload_texture (NuvashaLauncherSkinView *self, GdkTexture *texture, GLuint *handle,
                gboolean skin)
{
  int width = 0, height = 0;
  g_autofree guchar *pixels = nuvashalauncher_skin_view_prepare_texture_pixels (
    self, texture, skin, &width, &height);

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
draw_model (NuvashaLauncherSkinView *self)
{
  float mvp[16];

  if (self->skin == NULL || self->skin_texture == 0 || self->program == 0)
    return;

  if (self->geometry_dirty)
    {
      nuvashalauncher_skin_view_ensure_cached_geometry (self, self->cape_texture != 0);

      g_autoptr (GArray) combined = g_array_sized_new (
        FALSE, FALSE, sizeof (NuvashaLauncherSkinVertex),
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
                    (GLsizeiptr) (combined->len * sizeof (NuvashaLauncherSkinVertex)),
                    combined->data, GL_STATIC_DRAW);
      if (self->vertex_array != 0)
        {
          glEnableVertexAttribArray (0);
          glEnableVertexAttribArray (1);
          glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE,
                                 sizeof (NuvashaLauncherSkinVertex), (void *) 0);
          glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE,
                                 sizeof (NuvashaLauncherSkinVertex),
                                 (void *) (3 * sizeof (float)));
        }
    }

  nuvashalauncher_skin_view_compute_mvp_matrix (self, mvp);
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
      glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE,
                             sizeof (NuvashaLauncherSkinVertex), (void *) 0);
      glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE,
                             sizeof (NuvashaLauncherSkinVertex),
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
      nuvashalauncher_skin_view_update_software_texture (self, self->skin, TRUE);
      nuvashalauncher_skin_view_update_software_texture (self, self->cape, FALSE);
      return;
    }
  gdk_gl_context_get_version (gtk_gl_area_get_context (area), &major, &minor);
  if (gdk_gl_context_get_use_es (gtk_gl_area_get_context (area)))
    {
      vs_source = vertex_shader_es;
      fs_source = fragment_shader_es;
    }
  else if (major > 3 || (major == 3 && minor >= 2))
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
      nuvashalauncher_skin_view_update_software_texture (self, self->skin, TRUE);
      nuvashalauncher_skin_view_update_software_texture (self, self->cape, FALSE);
      return;
    }
  self->program = glCreateProgram ();
  glAttachShader (self->program, vs);
  glAttachShader (self->program, fs);
  glBindAttribLocation (self->program, 0, "position");
  glBindAttribLocation (self->program, 1, "texcoord");
  glLinkProgram (self->program);
  glGetProgramiv (self->program, GL_LINK_STATUS, &linked);
  if (!linked)
    {
      glGetProgramInfoLog (self->program, sizeof log - 1, NULL, log);
      g_warning ("Skin preview shader link failed: %s", log);
      GError *err = g_error_new_literal (GDK_GL_ERROR, GDK_GL_ERROR_LINK_FAILED, log);
      gtk_gl_area_set_error (area, err);
      g_error_free (err);
      glDeleteShader (vs);
      glDeleteShader (fs);
      glDeleteProgram (self->program);
      self->program = 0;
      self->software_fallback = TRUE;
      nuvashalauncher_skin_view_update_software_texture (self, self->skin, TRUE);
      nuvashalauncher_skin_view_update_software_texture (self, self->cape, FALSE);
      return;
    }
  glDeleteShader (vs);
  glDeleteShader (fs);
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
    {
      self->skin_texture = self->cape_texture = self->program =
        self->vertex_buffer = self->vertex_array = 0;
      self->skin_vertex_count = 0;
      self->cape_vertex_count = 0;
      self->geometry_dirty = TRUE;
      self->ready = FALSE;
      return;
    }
  if (self->skin_texture) glDeleteTextures (1, &self->skin_texture);
  if (self->cape_texture) glDeleteTextures (1, &self->cape_texture);
  if (self->vertex_buffer) glDeleteBuffers (1, &self->vertex_buffer);
  if (self->vertex_array) glDeleteVertexArrays (1, &self->vertex_array);
  if (self->program) glDeleteProgram (self->program);
  self->skin_texture = self->cape_texture = self->program =
    self->vertex_buffer = self->vertex_array = 0;
  self->skin_vertex_count = 0;
  self->cape_vertex_count = 0;
  self->geometry_dirty = TRUE;
  self->ready = FALSE;
  gdk_gl_context_clear_current ();
}

static void
on_resize (GtkGLArea *area, int width, int height)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (area);

  self->viewport_width = width;
  self->viewport_height = height;
}

static gboolean
on_render (GtkGLArea *area, GdkGLContext *context G_GNUC_UNUSED)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (area);
  int scale = gtk_widget_get_scale_factor (GTK_WIDGET (area));
  int width = self->viewport_width > 0
                ? self->viewport_width
                : gtk_widget_get_width (GTK_WIDGET (area)) * scale;
  int height = self->viewport_height > 0
                 ? self->viewport_height
                 : gtk_widget_get_height (GTK_WIDGET (area)) * scale;

  if (width <= 0 || height <= 0)
    return TRUE;

  glViewport (0, 0, width, height);
  glClearColor (0.f, 0.f, 0.f, 0.f);
  glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable (GL_DEPTH_TEST);
  glEnable (GL_BLEND);
  /* Fragment shaders output premultiplied RGBA for GtkGLArea's compositor. */
  glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  if (self->ready && self->program != 0)
    draw_model (self);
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
      self->sw_texture_dirty = TRUE;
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
      self->sw_texture_dirty = TRUE;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

void
nuvashalauncher_skin_view_set_rotation (NuvashaLauncherSkinView *self, double yaw, double pitch)
{
  self->yaw = yaw;
  self->pitch = CLAMP (pitch, -1.2, 1.2);
  self->sw_texture_dirty = TRUE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_drag_update (GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data)
{
  NuvashaLauncherSkinView *self = user_data;
  nuvashalauncher_skin_view_set_rotation (self,
    self->yaw + (offset_x - self->drag_x) * .01,
    self->pitch + (offset_y - self->drag_y) * .01);
  self->drag_x = offset_x;
  self->drag_y = offset_y;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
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
        nuvashalauncher_skin_view_update_software_texture (self, self->skin, TRUE);
      if (self->cape != NULL && self->sw_cape_pixels == NULL)
        nuvashalauncher_skin_view_update_software_texture (self, self->cape, FALSE);
    }

  int w = gtk_widget_get_width (widget);
  int h = gtk_widget_get_height (widget);
  if (w <= 0 || h <= 0)
    return;
  int scale = gtk_widget_get_scale_factor (widget);
  int rw = self->dragging ? MAX (1, (w * scale) / 2) : w * scale;
  int rh = self->dragging ? MAX (1, (h * scale) / 2) : h * scale;
  if (self->sw_cached_texture == NULL || self->sw_texture_dirty ||
      self->sw_cached_w != rw || self->sw_cached_h != rh)
    {
      g_clear_object (&self->sw_cached_texture);
      self->sw_cached_texture = nuvashalauncher_skin_view_render_software (self, rw, rh);
      self->sw_cached_w = rw;
      self->sw_cached_h = rh;
      self->sw_texture_dirty = FALSE;
    }
  if (self->sw_cached_texture != NULL)
    gtk_snapshot_append_texture (snapshot, self->sw_cached_texture,
                                 &GRAPHENE_RECT_INIT (0, 0, (float) w, (float) h));
}

static void
nuvashalauncher_skin_view_dispose (GObject *object)
{
  NuvashaLauncherSkinView *self = NUVASHALAUNCHER_SKIN_VIEW (object);
  g_clear_object (&self->skin);
  g_clear_object (&self->cape);
  g_clear_object (&self->sw_cached_texture);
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
  gl_class->resize = on_resize;
}

static void
nuvashalauncher_skin_view_init (NuvashaLauncherSkinView *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();
  gtk_gl_area_set_has_depth_buffer (GTK_GL_AREA (self), TRUE);
  gtk_gl_area_set_auto_render (GTK_GL_AREA (self), TRUE);
  g_signal_connect_object (drag, "drag-begin", G_CALLBACK (on_drag_begin), self, 0);
  g_signal_connect_object (drag, "drag-update", G_CALLBACK (on_drag_update), self, 0);
  g_signal_connect_object (drag, "drag-end", G_CALLBACK (on_drag_end), self, 0);
  g_signal_connect_object (drag, "cancel", G_CALLBACK (on_drag_cancel), self, 0);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  /* The atlas front is on the opposite side of the initial model view. */
  self->yaw = G_PI;
  self->pitch = 0;
  self->geometry_dirty = TRUE;
  self->sw_texture_dirty = TRUE;
}

void
nuvashalauncher_skin_view_set_skin (NuvashaLauncherSkinView *self, GdkTexture *texture)
{
  if (self->skin == texture)
    return;
  g_set_object (&self->skin, texture);
  self->geometry_dirty = TRUE;
  self->sw_texture_dirty = TRUE;
  if (self->software_fallback)
    nuvashalauncher_skin_view_update_software_texture (self, texture, TRUE);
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
  if (self->cape == texture)
    return;
  g_set_object (&self->cape, texture);
  self->geometry_dirty = TRUE;
  self->sw_texture_dirty = TRUE;
  if (self->software_fallback)
    nuvashalauncher_skin_view_update_software_texture (self, texture, FALSE);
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
  slim = !!slim;
  if (self->slim == slim)
    return;
  self->slim = slim;
  self->geometry_dirty = TRUE;
  self->sw_texture_dirty = TRUE;
  if (self->software_fallback)
    nuvashalauncher_skin_view_update_software_texture (self, self->skin, TRUE);
  else if (self->ready)
    {
      gtk_gl_area_make_current (GTK_GL_AREA (self));
      if (gtk_gl_area_get_error (GTK_GL_AREA (self)) == NULL)
        upload_texture (self, self->skin, &self->skin_texture, TRUE);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
