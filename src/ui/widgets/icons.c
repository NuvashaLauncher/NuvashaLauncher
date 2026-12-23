/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

#include "icons.h"
#include "icon-load-private.h"
#include "texture-lru.h"

#include "download/download.h"
#include "download/downloads.h"
#include "util/task-private.h"
#include "util/fs.h"
#include "util/errors.h"

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#define ICON_TEXTURE_LRU_MAX 256
#define ICON_DECODE_PIXEL_SIZE (NUVASHALAUNCHER_ICON_SIZE * 2)

static NuvashaLauncherAppTextureCache icon_texture_cache = {
  .max_entries = ICON_TEXTURE_LRU_MAX,
};

__attribute__ ((destructor)) static void
clear_cached_icon_lru (void)
{
  nuvashalauncher_app_texture_cache_dispose (&icon_texture_cache);
}

void
nuvashalauncher_icon_texture_cache_clear (void)
{
  nuvashalauncher_app_texture_cache_clear (&icon_texture_cache);
}

void
nuvashalauncher_icon_load_free (NuvashaLauncherIconLoad *load)
{
  g_clear_object (&load->icon);
  if (load->operation != NULL)
    nuvashalauncher_task_scope_unref (load->operation);
  g_free (load);
}

void
nuvashalauncher_icon_load_apply (NuvashaLauncherIconLoad *load, GAsyncResult *result)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *path = nuvashalauncher_icon_load_finish (result, &error);

  if (path == NULL)
    return;

  if (load->operation != NULL &&
      g_cancellable_is_cancelled (nuvashalauncher_task_scope_get_cancellable (load->operation)))
    return;

  if (load->icon == NULL || !GTK_IS_STACK (load->icon))
    return;

  GdkPixbuf *decoded = g_object_get_data (G_OBJECT (result), "nuvashalauncher-decoded-pixbuf");
  if (decoded != NULL)
    {
      g_autoptr (GdkTexture) texture = nuvashalauncher_texture_from_pixbuf (decoded);
      if (texture != NULL)
        {
          nuvashalauncher_app_texture_cache_insert (&icon_texture_cache, path, texture);
          nuvashalauncher_icon_widget_set_texture (load->icon, texture);
        }
      return;
    }

  {
    GdkTexture *cached = nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, path);
    if (cached != NULL)
      nuvashalauncher_icon_widget_set_texture (load->icon, cached);
  }
}

void
nuvashalauncher_icon_load_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  NuvashaLauncherIconLoad *load = user_data;
  nuvashalauncher_icon_load_apply (load, result);
  nuvashalauncher_icon_load_free (load);
}

static char *cache_path_for (const char *url, gboolean project_image);

NuvashaLauncherIconLoad *
nuvashalauncher_icon_load_start (GtkWidget *icon, const char *url)
{
  g_object_set_data_full (G_OBJECT (icon), "nuvashalauncher-icon-url", g_strdup (url),
                          g_free);

  if (icon != NULL && GTK_IS_STACK (icon) && url != NULL && *url != '\0')
    {
      g_autofree char *path = cache_path_for (url, FALSE);
      GdkTexture *cached = nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, path);

      if (cached != NULL)
        {
          nuvashalauncher_icon_widget_set_texture (icon, cached);
          return NULL;
        }
    }

  NuvashaLauncherIconLoad *load = g_new0 (NuvashaLauncherIconLoad, 1);

  load->icon = g_object_ref (icon);
  load->operation = nuvashalauncher_icon_load_async (url, nuvashalauncher_icon_load_ready, load);
  return load;
}

void
nuvashalauncher_icon_widget_clear (GtkWidget *widget)
{
  GtkWidget *icon = NULL;

  if (widget == NULL || !GTK_IS_STACK (widget))
    return;

  icon = gtk_stack_get_child_by_name (GTK_STACK (widget), "icon");
  if (icon != NULL && GTK_IS_IMAGE (icon))
    gtk_image_clear (GTK_IMAGE (icon));

  if (gtk_stack_get_child_by_name (GTK_STACK (widget), "placeholder") != NULL)
    gtk_stack_set_visible_child_name (GTK_STACK (widget), "placeholder");
}

void
nuvashalauncher_icon_widget_bind_url (GtkWidget *widget, const char *url,
                                      GCancellable *cancellable)
{
  nuvashalauncher_icon_widget_clear (widget);
  if (widget == NULL || url == NULL || *url == '\0')
    return;

  NuvashaLauncherIconLoad *load = nuvashalauncher_icon_load_start (widget, url);
  if (load != NULL && cancellable != NULL && load->operation != NULL)
    nuvashalauncher_task_scope_follow_cancellable (load->operation, cancellable);
}

static gboolean
file_has_gif_magic (const char *path)
{
  unsigned char header[6];
  int fd = -1;
  ssize_t n = 0;

  if (path == NULL)
    return FALSE;

  fd = open (path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return FALSE;

  n = read (fd, header, sizeof header);
  close (fd);

  return n == (ssize_t) sizeof header &&
         (memcmp (header, "GIF87a", 6) == 0 ||
          memcmp (header, "GIF89a", 6) == 0);
}

static GdkPixbuf *
scale_pixbuf_to_fit (GdkPixbuf *pixbuf, int max_width, int max_height)
{
  int width = 0;
  int height = 0;
  int target_width = 0;
  int target_height = 0;
  double scale = 1.0;

  if (pixbuf == NULL)
    return NULL;

  width = gdk_pixbuf_get_width (pixbuf);
  height = gdk_pixbuf_get_height (pixbuf);
  if (width <= 0 || height <= 0)
    return NULL;

  if (max_width <= 0 || max_height <= 0 ||
      (width <= max_width && height <= max_height))
    return g_object_ref (pixbuf);

  scale = MIN ((double) max_width / (double) width,
               (double) max_height / (double) height);
  target_width = MAX (1, (int) (width * scale + 0.5));
  target_height = MAX (1, (int) (height * scale + 0.5));

  return gdk_pixbuf_scale_simple (pixbuf, target_width, target_height,
                                  GDK_INTERP_BILINEAR);
}

static GdkPixbuf *
decode_image_file_at_scale (const char *path, int max_width, int max_height)
{
  g_autoptr (GError) error = NULL;
  GdkPixbuf *pixbuf = NULL;

  if (path == NULL)
    return NULL;

  if (file_has_gif_magic (path))
    {
      G_GNUC_BEGIN_IGNORE_DEPRECATIONS
      g_autoptr (GdkPixbufAnimation) anim =
        gdk_pixbuf_animation_new_from_file (path, &error);

      if (anim != NULL)
        {
          GdkPixbuf *frame = gdk_pixbuf_animation_get_static_image (anim);
          pixbuf = scale_pixbuf_to_fit (frame, max_width, max_height);
          if (pixbuf != NULL)
            return pixbuf;
        }
      else
        {
          g_debug ("GIF animation decode failed for \"%s\": %s",
                   path, nuvashalauncher_error_message (error));
          g_clear_error (&error);
        }
      G_GNUC_END_IGNORE_DEPRECATIONS
    }

  pixbuf = gdk_pixbuf_new_from_file_at_scale (path, max_width, max_height,
                                              TRUE, &error);
  if (pixbuf == NULL && error != NULL)
    g_debug ("image decode failed for \"%s\": %s",
             path, nuvashalauncher_error_message (error));

  return pixbuf;
}

static void
icon_file_decode_thread (GTask        *task,
                         gpointer      source_object G_GNUC_UNUSED,
                         gpointer      task_data,
                         GCancellable *cancellable)
{
  const char *path = task_data;
  GdkPixbuf *pixbuf = NULL;

  if (cancellable != NULL && g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_pointer (task, NULL, NULL);
      return;
    }

  pixbuf = decode_image_file_at_scale (path, ICON_DECODE_PIXEL_SIZE,
                                       ICON_DECODE_PIXEL_SIZE);
  if (pixbuf != NULL)
    g_task_return_pointer (task, pixbuf, g_object_unref);
  else
    g_task_return_pointer (task, NULL, NULL);
}

static void
on_icon_file_decode_ready (GObject      *source,
                           GAsyncResult *result,
                           gpointer      user_data G_GNUC_UNUSED)
{
  GCancellable *cancellable = g_task_get_cancellable (G_TASK (result));
  g_autoptr (GdkPixbuf) pixbuf =
    g_task_propagate_pointer (G_TASK (result), NULL);

  if (cancellable != NULL && g_cancellable_is_cancelled (cancellable))
    return;

  if (pixbuf != NULL && source != NULL && GTK_IS_STACK (source))
    {
      const char *path = g_task_get_task_data (G_TASK (result));
      g_autoptr (GdkTexture) texture = NULL;

      texture = nuvashalauncher_texture_from_pixbuf (pixbuf);
      if (texture != NULL)
        {
          nuvashalauncher_app_texture_cache_insert (&icon_texture_cache, path, texture);
          nuvashalauncher_icon_widget_set_texture (GTK_WIDGET (source), texture);
        }
    }
}

void
nuvashalauncher_icon_widget_bind_file (GtkWidget    *widget,
                                       const char   *path,
                                       GCancellable *cancellable)
{
  GdkTexture *cached = NULL;
  g_autoptr (GTask) task = NULL;

  nuvashalauncher_icon_widget_clear (widget);
  if (widget == NULL || !GTK_IS_STACK (widget) || path == NULL || *path == '\0')
    return;

  cached = nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, path);
  if (cached != NULL)
    {
      nuvashalauncher_icon_widget_set_texture (widget, cached);
      return;
    }

  task = g_task_new (widget, cancellable, on_icon_file_decode_ready, NULL);
  g_task_set_task_data (task, g_strdup (path), g_free);
  g_task_run_in_thread (task, icon_file_decode_thread);
}

/* How many icons are fetched at the same time.
 *
 * Icons go through the same download module as everything else, which
 * runs a handful of transfers at once and queues the rest. A list can ask
 * for twenty icons in one go, and twenty transfers of a few kilobytes
 * each would fill that queue and make the search that fills the list wait
 * behind artwork. A couple at a time is plenty for a list a user
 * scrolls. */
#define ICONS_AT_ONCE 8

char *
nuvashalauncher_icon_cache_directory (void)
{
  return g_build_filename (g_get_user_cache_dir (), "nuvashalauncher", "icons",
                           "external", NULL);
}

/* Row icons are normalized to small PNGs. Keep the original bytes for
 * description images separate even if the same URL appears in both. */
static char *
cache_path_for (const char *url, gboolean project_image)
{
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA256,
                                                         url, -1);
  g_autofree char *directory = nuvashalauncher_icon_cache_directory ();
  g_autofree char *leaf = g_strconcat (hash, project_image ? ".image" : ".png", NULL);

  return g_build_filename (directory, leaf, NULL);
}

typedef struct
{
  GTask *task;

  /* Borrowed from the operation the caller owns, except while the load
     waits in the queue: the caller's reference is what keeps it alive. */
  NuvashaLauncherTaskScope *scope;
  char *url;
  char *path;
  gboolean project_image;
} IconLoad;

static void icon_pump (void);

/* The loads that are waiting for their turn, and how many are running. */
static GQueue pending = G_QUEUE_INIT;
static guint active = 0;

static gboolean
save_icon_bytes (const gchar *buffer, gsize count, GError **error,
                 gpointer user_data)
{
  int fd = GPOINTER_TO_INT (user_data);
  gsize written = 0;

  while (written < count)
    {
      ssize_t result = write (fd, buffer + written, count - written);

      if (result < 0 && errno == EINTR)
        continue;

      if (result <= 0)
        {
          int saved_errno = errno;
          g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                       "cannot write scaled icon: %s", g_strerror (saved_errno));
          return FALSE;
        }

      written += (gsize) result;
    }

  return TRUE;
}

static void
icon_load_free (IconLoad *load)
{
  g_clear_pointer (&load->scope, nuvashalauncher_task_scope_unref);
  g_clear_object (&load->task);
  g_free (load->url);
  g_free (load->path);
  g_free (load);
}

typedef struct
{
  IconLoad *load;
  gboolean downloaded;
  GdkPixbuf *pixbuf;
} IconScaleRequest;

static void
icon_scale_request_free (gpointer data)
{
  IconScaleRequest *req = data;
  if (req == NULL)
    return;
  g_clear_object (&req->pixbuf);
  g_free (req);
}

static gboolean icon_scale_file_internal (const char *path, GdkPixbuf **out_pixbuf);

static void
icon_scale_worker_thread (GTask *task,
                          gpointer source_object G_GNUC_UNUSED,
                          gpointer task_data,
                          GCancellable *cancellable)
{
  IconScaleRequest *req = task_data;
  gboolean ok = FALSE;

  if (cancellable != NULL && g_cancellable_is_cancelled (cancellable))
    {
      g_task_return_boolean (task, FALSE);
      return;
    }

  if (!req->downloaded)
    {
      GStatBuf st;
      time_t now;

      if (g_lstat (req->load->path, &st) != 0 || !S_ISREG (st.st_mode))
        {
          g_task_return_boolean (task, FALSE);
          return;
        }

      now = (time_t) (g_get_real_time () / G_USEC_PER_SEC);
      if (st.st_mtime < now - 86400)
        {
          if (utimensat (AT_FDCWD, req->load->path, NULL, AT_SYMLINK_NOFOLLOW) != 0)
            {
              /* Best-effort LRU touch only. */
            }
        }
    }

  if (req->load->project_image)
    {
      /* Preserve small badges at their intrinsic size. */
      int width = 0, height = 0;
      const char *path = req->load->path;
      if (gdk_pixbuf_get_file_info (path, &width, &height) && width > 0 && height > 0)
        req->pixbuf = decode_image_file_at_scale (
          path, MIN (width, 1200), MIN (height, 900));
      else if (file_has_gif_magic (path))
        req->pixbuf = decode_image_file_at_scale (path, 1200, 900);
      ok = req->pixbuf != NULL;
    }
  else
    ok = icon_scale_file_internal (req->load->path, &req->pixbuf);
  if (!ok)
    nuvashalauncher_fs_unlink (req->load->path, NULL);

  g_task_return_boolean (task, ok);
}

static gboolean start_icon_download_enqueue (IconLoad *load);

static void
icon_scale_worker_done (GObject *source G_GNUC_UNUSED,
                        GAsyncResult *result,
                        gpointer user_data)
{
  IconScaleRequest *req = user_data;
  IconLoad *load = req->load;
  gboolean downloaded = req->downloaded;
  gboolean scaled = g_task_propagate_boolean (G_TASK (result), NULL);

  if (g_cancellable_is_cancelled (g_task_get_cancellable (load->task)))
    {
      nuvashalauncher_task_scope_return_error (
        load->scope,
        g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                             "the icon is no longer wanted"));
      icon_load_free (load);
      return;
    }

  if (scaled && load->project_image)
    {
      nuvashalauncher_task_scope_return_pointer (load->scope,
                                                g_steal_pointer (&req->pixbuf), g_object_unref);
      icon_load_free (load);
      return;
    }

  if (scaled)
    {
      if (req->pixbuf != NULL)
        g_object_set_data_full (
          G_OBJECT (nuvashalauncher_task_scope_task (load->scope)),
          "nuvashalauncher-decoded-pixbuf",
          g_steal_pointer (&req->pixbuf), g_object_unref);
      nuvashalauncher_task_scope_return_pointer (load->scope, g_strdup (load->path), g_free);
      icon_load_free (load);
      return;
    }

  if (!downloaded && start_icon_download_enqueue (load))
    return;

  if (downloaded)
    nuvashalauncher_task_scope_return_error (
      load->scope,
      g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "the downloaded icon could not be decoded"));
  icon_load_free (load);
}

static void
run_icon_scale_worker (IconLoad *load, gboolean downloaded)
{
  IconScaleRequest *req = g_new0 (IconScaleRequest, 1);
  GTask *worker = g_task_new (NULL, g_task_get_cancellable (load->task),
                              icon_scale_worker_done, req);

  req->load = load;
  req->downloaded = downloaded;
  g_task_set_task_data (worker, req, icon_scale_request_free);
  g_task_run_in_thread (worker, icon_scale_worker_thread);
  g_object_unref (worker);
}

static void
icon_downloaded (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                 gpointer user_data)
{
  IconLoad *load = user_data;
  g_autoptr (GError) error = NULL;

  active--;

  if (!nuvashalauncher_download_file_finish (result, &error))
    {
      g_debug ("the icon \"%s\" could not be fetched: %s", load->url,
               nuvashalauncher_error_message (error));
      nuvashalauncher_task_scope_return_error (load->scope, g_steal_pointer (&error));
      icon_load_free (load);
      icon_pump ();
      return;
    }

  icon_pump ();
  run_icon_scale_worker (load, TRUE);
}

/* Starts a queued load when there is room for it. */
static void
icon_pump (void)
{
  while (active < ICONS_AT_ONCE && !g_queue_is_empty (&pending))
    {
      IconLoad *load = g_queue_pop_head (&pending);
      GTask *task = load->task;

      /* A load whose row went away before its turn has nothing to draw
         into; its task is answered as cancelled and it is dropped. The
         one reference the task has is the one held here, so it is given
         back once, by icon_load_free(), and not by hand first. */
      if (g_cancellable_is_cancelled (g_task_get_cancellable (task)))
        {
          nuvashalauncher_task_scope_return_error (
            load->scope,
            g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                                 "the icon is no longer wanted"));
          icon_load_free (load);
          continue;
        }

      active++;
      nuvashalauncher_task_scope_release_when_done (
        nuvashalauncher_download_file_limited_async (
          nuvashalauncher_downloads_get_service (), load->url, load->path, NULL,
          G_CHECKSUM_SHA1, load->project_image ? 8 * 1024 * 1024 : -1,
          NULL, icon_downloaded, load),
        nuvashalauncher_task_scope_get_cancellable (load->scope));
    }
}

static gboolean
start_icon_download_enqueue (IconLoad *load)
{
  g_autofree char *directory = nuvashalauncher_icon_cache_directory ();

  if (!nuvashalauncher_fs_make_directory (directory, 0755, NULL))
    {
      int saved_errno = errno;
      nuvashalauncher_task_scope_return_error (
        load->scope,
        g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                     "cannot create \"%s\": %s", directory,
                     g_strerror (saved_errno)));
      return FALSE;
    }

  g_queue_push_tail (&pending, load);
  icon_pump ();
  return TRUE;
}

static NuvashaLauncherTaskScope *
load_cached_image (const char *url, gboolean project_image,
                   GAsyncReadyCallback callback, gpointer user_data)
{
  g_autoptr (NuvashaLauncherTaskScope) scope =
    nuvashalauncher_task_scope_new (NULL, NULL, callback, user_data);
  GTask *task = nuvashalauncher_task_scope_task (scope);
  IconLoad *load = NULL;

  g_task_set_check_cancellable (task, FALSE);

  if (url == NULL || *url == '\0')
    {
      /* A project with no icon is not an error: there is simply nothing
         to put in the row. */
      nuvashalauncher_task_scope_return_pointer_deferred (scope, NULL, NULL);
      return g_steal_pointer (&scope);
    }

  load = g_new0 (IconLoad, 1);
  load->task = g_object_ref (task);

  /* Held: keeps the scope alive until loading completes. */
  load->scope = nuvashalauncher_task_scope_ref (scope);
  load->url = g_strdup (url);
  load->project_image = project_image;
  load->path = cache_path_for (url, project_image);

  /* Fast path: texture already decoded in RAM LRU. */
  if (!project_image &&
      nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, load->path) != NULL)
    {
      nuvashalauncher_task_scope_return_pointer_deferred (scope, g_strdup (load->path),
                                              g_free);
      icon_load_free (load);
      return g_steal_pointer (&scope);
    }

  run_icon_scale_worker (load, FALSE);
  return g_steal_pointer (&scope);
}

NuvashaLauncherTaskScope *
nuvashalauncher_icon_load_async (const char *url, GAsyncReadyCallback callback,
                                 gpointer user_data)
{
  return load_cached_image (url, FALSE, callback, user_data);
}

NuvashaLauncherTaskScope *
nuvashalauncher_project_image_load_async (const char *url, GAsyncReadyCallback callback,
                                         gpointer user_data)
{
  return load_cached_image (url, TRUE, callback, user_data);
}

GdkPixbuf *
nuvashalauncher_project_image_load_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}

char *
nuvashalauncher_icon_load_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (nuvashalauncher_task_result_is_valid (result, "nuvashalauncher-task-scope"), NULL);

  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---------------------------------------------------------- *
 * The widget
 * ---------------------------------------------------------- */

GtkWidget *
nuvashalauncher_icon_widget_new_pack_placeholder (void)
{
  static const char *resource_path = "/io/github/nuvashalauncher/nuvashalauncher/fallback.png";
  static const char *cache_key = "resource:/io/github/nuvashalauncher/nuvashalauncher/fallback.png";
  GtkStack *stack = GTK_STACK (gtk_stack_new ());
  g_autoptr (GdkTexture) texture = NULL;
  GtkWidget *placeholder = NULL;

  {
    GdkTexture *cached = nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, cache_key);
    if (cached != NULL)
      texture = g_object_ref (cached);
  }

  if (texture == NULL)
    {
      texture = gdk_texture_new_from_resource (resource_path);
      if (texture != NULL)
        nuvashalauncher_app_texture_cache_insert (&icon_texture_cache, cache_key, texture);
    }

  gtk_widget_add_css_class (GTK_WIDGET (stack), "nuvashalauncher-content-icon");
  gtk_widget_set_overflow (GTK_WIDGET (stack), GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_size_request (GTK_WIDGET (stack), NUVASHALAUNCHER_ICON_SIZE,
                               NUVASHALAUNCHER_ICON_SIZE);

  placeholder = texture != NULL
                  ? gtk_image_new_from_paintable (GDK_PAINTABLE (texture))
                  : gtk_image_new ();
  gtk_image_set_pixel_size (GTK_IMAGE (placeholder), NUVASHALAUNCHER_ICON_SIZE);
  gtk_widget_set_size_request (placeholder, NUVASHALAUNCHER_ICON_SIZE,
                               NUVASHALAUNCHER_ICON_SIZE);
  gtk_widget_set_overflow (placeholder, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_halign (placeholder, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (placeholder, GTK_ALIGN_CENTER);

  gtk_stack_add_named (stack, placeholder, "placeholder");
  gtk_stack_set_visible_child_name (stack, "placeholder");

  return GTK_WIDGET (stack);
}

GtkWidget *
nuvashalauncher_icon_widget_new (const char *placeholder_icon_name)
{
  GtkStack *stack = GTK_STACK (gtk_stack_new ());
  GtkImage *placeholder = GTK_IMAGE (gtk_image_new_from_icon_name (
      placeholder_icon_name != NULL ? placeholder_icon_name
                                    : "image-x-generic-symbolic"));

  gtk_widget_add_css_class (GTK_WIDGET (stack), "nuvashalauncher-content-icon");
  gtk_widget_set_overflow (GTK_WIDGET (stack), GTK_OVERFLOW_HIDDEN);

  gtk_image_set_pixel_size (GTK_IMAGE (placeholder), 32);
  gtk_widget_set_size_request (GTK_WIDGET (placeholder), NUVASHALAUNCHER_ICON_SIZE, NUVASHALAUNCHER_ICON_SIZE);
  gtk_widget_set_halign (GTK_WIDGET (placeholder), GTK_ALIGN_CENTER);
  gtk_widget_set_valign (GTK_WIDGET (placeholder), GTK_ALIGN_CENTER);

  /* The same square for every row, whatever is in it. */
  gtk_widget_set_size_request (GTK_WIDGET (stack), NUVASHALAUNCHER_ICON_SIZE, NUVASHALAUNCHER_ICON_SIZE);

  gtk_stack_add_named (GTK_STACK (stack), GTK_WIDGET (placeholder), "placeholder");
  gtk_stack_set_visible_child_name (GTK_STACK (stack), "placeholder");

  return GTK_WIDGET (stack);
}

static gboolean
icon_scale_file_internal (const char *path, GdkPixbuf **out_pixbuf)
{
  g_autoptr (GdkPixbuf) pixbuf = NULL;
  GdkPixbufFormat *format = NULL;
  int info_width = 0;
  int info_height = 0;
  g_autofree char *directory = NULL;
  g_autofree char *name = NULL;
  g_autofree char *temporary_name = NULL;
  g_autoptr (GError) error = NULL;
  int parent_fd = -1;
  int fd = -1;
  gboolean saved = FALSE;

  if (out_pixbuf != NULL)
    *out_pixbuf = NULL;

  if (path == NULL)
    return FALSE;

  format = gdk_pixbuf_get_file_info (path, &info_width, &info_height);
  if (format != NULL)
    {
      g_autofree char *format_name = gdk_pixbuf_format_get_name (format);

      if (g_strcmp0 (format_name, "png") == 0 &&
          info_width > 0 && info_height > 0 &&
          info_width <= ICON_DECODE_PIXEL_SIZE &&
          info_height <= ICON_DECODE_PIXEL_SIZE)
        {
          if (out_pixbuf != NULL)
            {
              *out_pixbuf = gdk_pixbuf_new_from_file_at_scale (
                path, ICON_DECODE_PIXEL_SIZE,
                ICON_DECODE_PIXEL_SIZE, TRUE, NULL);
              return *out_pixbuf != NULL;
            }
          return TRUE;
        }
    }

  pixbuf = decode_image_file_at_scale (path, ICON_DECODE_PIXEL_SIZE,
                                       ICON_DECODE_PIXEL_SIZE);
  if (pixbuf == NULL)
    return FALSE;

  directory = g_path_get_dirname (path);
  name = g_path_get_basename (path);
  fd = nuvashalauncher_fs_open_temporary_file_nofollow (directory, &temporary_name, NULL,
                                            &parent_fd, &error);
  if (fd < 0)
    return FALSE;

  saved = gdk_pixbuf_save_to_callback (pixbuf, save_icon_bytes,
                                       GINT_TO_POINTER (fd), "png", &error,
                                       NULL);

  if (close (fd) != 0)
    saved = FALSE;
  fd = -1;

  if (saved)
    saved = nuvashalauncher_fs_rename_at (parent_fd, temporary_name, name, &error);

  if (!saved)
    nuvashalauncher_fs_unlink_at (parent_fd, temporary_name, NULL);
  else if (out_pixbuf != NULL)
    *out_pixbuf = g_steal_pointer (&pixbuf);

  close (parent_fd);
  return saved;
}

gboolean
nuvashalauncher_icon_widget_set_texture (GtkWidget *widget, GdkTexture *texture)
{
  GtkWidget *icon = NULL;
  GtkWidget *old_icon = NULL;

  if (widget == NULL || !GTK_IS_STACK (widget) || texture == NULL)
    return FALSE;

  old_icon = gtk_stack_get_child_by_name (GTK_STACK (widget), "icon");
  if (old_icon != NULL && GTK_IS_IMAGE (old_icon))
    {
      gtk_image_set_from_paintable (GTK_IMAGE (old_icon), GDK_PAINTABLE (texture));
      gtk_stack_set_visible_child_name (GTK_STACK (widget), "icon");
      return TRUE;
    }

  /* An image of the square and no more: a picture reports the size of
     its source as its natural size, so a 512 by 512 icon made its row
     taller than the one next to it. The pixel size pins the icon to the
     square whatever the source holds, and it is contained in it, never
     stretched. */
  icon = gtk_image_new_from_paintable (GDK_PAINTABLE (texture));
  gtk_image_set_pixel_size (GTK_IMAGE (icon), NUVASHALAUNCHER_ICON_SIZE);
  gtk_widget_set_size_request (icon, NUVASHALAUNCHER_ICON_SIZE, NUVASHALAUNCHER_ICON_SIZE);
  gtk_widget_set_overflow (icon, GTK_OVERFLOW_HIDDEN);

  if (old_icon != NULL)
    gtk_stack_remove (GTK_STACK (widget), old_icon);
  gtk_stack_add_named (GTK_STACK (widget), icon, "icon");
  gtk_stack_set_visible_child_name (GTK_STACK (widget), "icon");

  return TRUE;
}

gboolean
nuvashalauncher_icon_widget_set_file (GtkWidget *widget, const char *path)
{
  g_autoptr (GdkPixbuf) pixbuf = NULL;
  g_autoptr (GdkTexture) texture = NULL;

  if (widget == NULL || !GTK_IS_STACK (widget) || path == NULL)
    return FALSE;

  {
    GdkTexture *cached = nuvashalauncher_app_texture_cache_lookup (&icon_texture_cache, path);
    if (cached != NULL)
      return nuvashalauncher_icon_widget_set_texture (widget, cached);
  }

  /* Decode at display size rather than retaining a full-size source texture
     for a 64-pixel row. Large modpack icons can otherwise consume megabytes
     each even though the UI never displays those extra pixels. */
  pixbuf = decode_image_file_at_scale (path, ICON_DECODE_PIXEL_SIZE,
                                       ICON_DECODE_PIXEL_SIZE);
  if (pixbuf != NULL)
    {
      texture = nuvashalauncher_texture_from_pixbuf (pixbuf);
    }

  if (texture == NULL)
    {
      g_debug ("the icon \"%s\" could not be decoded", path);
      return FALSE;
    }

  nuvashalauncher_app_texture_cache_insert (&icon_texture_cache, path, texture);

  return nuvashalauncher_icon_widget_set_texture (widget, texture);
}
