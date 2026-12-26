/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "downloads.h"
#include "download.h"
#include "util/i18n.h"

struct _NuvashaLauncherDownload
{
  GObject parent_instance;

  NuvashaLauncherDownloadKind kind;
  NuvashaLauncherDownloadUnit unit;
  char *title;
  char *detail;
  guint64 done;
  guint64 total;
  GCancellable *cancellable;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherDownload, nuvashalauncher_download, G_TYPE_OBJECT)

enum {
  SIGNAL_CHANGED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

#define PROGRESS_THROTTLE_MS 50
#define PROGRESS_THROTTLE_US (PROGRESS_THROTTLE_MS * G_GINT64_CONSTANT (1000))

struct _NuvashaLauncherDownloads
{
  GObject parent_instance;

  GPtrArray *jobs; /* NuvashaLauncherDownload*, owned */
  GHashTable *active_keys; /* "<ns>:<key>" → GCancellable */
  NuvashaLauncherDownloadService *service;
  NuvashaLauncherDownloadRedirectFunc redirect_validator;

  /* How many files the user has picked for a later install, summed over
     every content page that is open. It is not a download and it does
     not stop anything: it is what the header counts on the icon of the
     downloads button. */
  guint picked;

  guint progress_emit_source;
  gint64 last_progress_emit_us;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherDownloads, nuvashalauncher_downloads, G_TYPE_OBJECT)

static NuvashaLauncherDownloads *default_downloads = NULL;

NuvashaLauncherDownloads *
nuvashalauncher_downloads_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOADS, NULL);
}

NuvashaLauncherDownloads *
nuvashalauncher_downloads_get_default (void)
{
  if (default_downloads == NULL)
    default_downloads = nuvashalauncher_downloads_new ();

  return default_downloads;
}

void
nuvashalauncher_downloads_set_own_redirect_validator (
  NuvashaLauncherDownloads            *self,
  NuvashaLauncherDownloadRedirectFunc  validator)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOADS (self));

  self->redirect_validator = validator;
  if (self->service != NULL)
    nuvashalauncher_download_service_set_redirect_validator (
      self->service, validator);
}

void
nuvashalauncher_downloads_set_redirect_validator (NuvashaLauncherDownloadRedirectFunc validator)
{
  nuvashalauncher_downloads_set_own_redirect_validator (
    nuvashalauncher_downloads_get_default (), validator);
}

NuvashaLauncherDownloadService *
nuvashalauncher_downloads_get_own_service (NuvashaLauncherDownloads *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOADS (self), NULL);

  if (self->service == NULL)
    {
      self->service = nuvashalauncher_download_service_new ();
      if (self->redirect_validator != NULL)
        nuvashalauncher_download_service_set_redirect_validator (
          self->service, self->redirect_validator);
    }
  return self->service;
}

NuvashaLauncherDownloadService *
nuvashalauncher_downloads_get_service (void)
{
  return nuvashalauncher_downloads_get_own_service (nuvashalauncher_downloads_get_default ());
}

static void
emit_changed (void)
{
  if (default_downloads == NULL)
    return;

  g_clear_handle_id (&default_downloads->progress_emit_source, g_source_remove);

  g_signal_emit (default_downloads, signals[SIGNAL_CHANGED], 0);
}

static gboolean
progress_emit_timeout_cb (gpointer user_data)
{
  NuvashaLauncherDownloads *self = user_data;

  self->progress_emit_source = 0;
  self->last_progress_emit_us = g_get_monotonic_time ();
  g_signal_emit (self, signals[SIGNAL_CHANGED], 0);
  return G_SOURCE_REMOVE;
}

static void
emit_progress_changed (guint64 done, guint64 total, gboolean force_immediate)
{
  if (default_downloads == NULL)
    return;

  gint64 now = g_get_monotonic_time ();
  if (force_immediate || done == 0 || (total > 0 && done >= total) ||
      default_downloads->last_progress_emit_us == 0 ||
      now - default_downloads->last_progress_emit_us >= PROGRESS_THROTTLE_US)
    {
      default_downloads->last_progress_emit_us = now;
      emit_changed ();
      return;
    }

  if (default_downloads->progress_emit_source == 0)
    default_downloads->progress_emit_source =
      g_timeout_add (PROGRESS_THROTTLE_MS, progress_emit_timeout_cb, default_downloads);
}

/* ---------------------------------------------------------- *
 * One download
 * ---------------------------------------------------------- */

const char *
nuvashalauncher_download_get_title (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), NULL);

  return self->title;
}

const char *
nuvashalauncher_download_get_detail (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), NULL);

  return self->detail;
}

NuvashaLauncherDownloadKind
nuvashalauncher_download_get_kind (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), NUVASHALAUNCHER_DOWNLOAD_MOD);

  return self->kind;
}

NuvashaLauncherDownloadUnit
nuvashalauncher_download_get_unit (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), NUVASHALAUNCHER_DOWNLOAD_UNIT_COUNT);

  return self->unit;
}

guint64
nuvashalauncher_download_get_done (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), 0);

  return self->done;
}

guint64
nuvashalauncher_download_get_total (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), 0);

  return self->total;
}

static void
nuvashalauncher_download_dispose (GObject *object)
{
  NuvashaLauncherDownload *self = NUVASHALAUNCHER_DOWNLOAD (object);

  g_clear_object (&self->cancellable);

  G_OBJECT_CLASS (nuvashalauncher_download_parent_class)->dispose (object);
}

static void
nuvashalauncher_download_finalize (GObject *object)
{
  NuvashaLauncherDownload *self = NUVASHALAUNCHER_DOWNLOAD (object);

  g_free (self->title);
  g_free (self->detail);

  G_OBJECT_CLASS (nuvashalauncher_download_parent_class)->finalize (object);
}

static void
nuvashalauncher_download_class_init (NuvashaLauncherDownloadClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_download_dispose;
  object_class->finalize = nuvashalauncher_download_finalize;
}

static void
nuvashalauncher_download_init (NuvashaLauncherDownload *self)
{
  (void) self;
}

GCancellable *
nuvashalauncher_download_get_cancellable (NuvashaLauncherDownload *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self), NULL);

  return self->cancellable;
}

void
nuvashalauncher_download_set_detail (NuvashaLauncherDownload *self, const char *detail)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self));

  if (g_strcmp0 (self->detail, detail) == 0)
    return;

  g_free (self->detail);
  self->detail = g_strdup (detail);

  emit_changed ();
}

void
nuvashalauncher_download_set_progress (NuvashaLauncherDownload *self, guint64 done, guint64 total)
{
  gboolean unit_changed;

  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self));

  if (self->unit == NUVASHALAUNCHER_DOWNLOAD_UNIT_COUNT && self->done == done &&
      self->total == total)
    return;

  unit_changed = self->unit != NUVASHALAUNCHER_DOWNLOAD_UNIT_COUNT;
  self->unit = NUVASHALAUNCHER_DOWNLOAD_UNIT_COUNT;
  self->done = done;
  self->total = total;

  emit_progress_changed (done, total, unit_changed);
}

void
nuvashalauncher_download_set_bytes (NuvashaLauncherDownload *self, guint64 done, guint64 total)
{
  gboolean unit_changed;

  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self));

  if (self->unit == NUVASHALAUNCHER_DOWNLOAD_UNIT_BYTES && self->done == done &&
      self->total == total)
    return;

  unit_changed = self->unit != NUVASHALAUNCHER_DOWNLOAD_UNIT_BYTES;
  self->unit = NUVASHALAUNCHER_DOWNLOAD_UNIT_BYTES;
  self->done = done;
  self->total = total;

  emit_progress_changed (done, total, unit_changed);
}

void
nuvashalauncher_download_cancel (NuvashaLauncherDownload *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self));

  if (self->cancellable != NULL)
    g_cancellable_cancel (self->cancellable);
}

/* ---------------------------------------------------------- *
 * The manager
 * ---------------------------------------------------------- */

NuvashaLauncherDownload *
nuvashalauncher_downloads_add (NuvashaLauncherDownloadKind kind, const char *title)
{
  NuvashaLauncherDownloads *self = nuvashalauncher_downloads_get_default ();
  NuvashaLauncherDownload *download = g_object_new (NUVASHALAUNCHER_TYPE_DOWNLOAD, NULL);

  download->kind = kind;
  download->title = g_strdup (title != NULL ? title : _("Download"));
  download->cancellable = g_cancellable_new ();

  g_ptr_array_add (self->jobs, download);
  emit_changed ();

  return download;
}

void
nuvashalauncher_download_finish (NuvashaLauncherDownload *self)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_DOWNLOAD (self));

  if (default_downloads == NULL)
    return;

  if (g_ptr_array_remove (default_downloads->jobs, self))
    emit_changed ();
}

guint
nuvashalauncher_downloads_count (void)
{
  if (default_downloads == NULL)
    return 0;

  return default_downloads->jobs->len;
}

/* What the header shows on the icon of the downloads button: how many
   files are picked across every content page and installed with one
   press of the button at the foot of their list. A page says its part
   when what it has on changes and when it goes away, so the count of a
   page that took its picks removes them when it is destroyed. */
guint
nuvashalauncher_downloads_picked (void)
{
  if (default_downloads == NULL)
    return 0;

  return default_downloads->picked;
}

void
nuvashalauncher_downloads_picked_add (gint delta)
{
  NuvashaLauncherDownloads *self = nuvashalauncher_downloads_get_default ();
  gint picked = (gint) self->picked + delta;

  if (picked < 0)
    picked = 0;

  if ((guint) picked == self->picked)
    return;

  self->picked = (guint) picked;
  emit_changed ();
}

GPtrArray *
nuvashalauncher_downloads_get_all (void)
{
  return nuvashalauncher_downloads_get_default ()->jobs;
}

static char *
format_active_key (const char *ns, const char *key)
{
  return g_strconcat (ns != NULL ? ns : "", ":", key, NULL);
}

gboolean
nuvashalauncher_downloads_has_active_key (const char *ns, const char *key)
{
  if (key == NULL)
    return FALSE;
  g_autofree char *full = format_active_key (ns, key);
  return g_hash_table_contains (nuvashalauncher_downloads_get_default ()->active_keys, full);
}

void
nuvashalauncher_downloads_mark_active_key (const char *ns, const char *key, GCancellable *cancellable)
{
  if (key == NULL)
    return;
  g_hash_table_replace (nuvashalauncher_downloads_get_default ()->active_keys,
                        format_active_key (ns, key), g_object_ref (cancellable));
}

GCancellable *
nuvashalauncher_downloads_ref_active_cancellable (const char *ns, const char *key)
{
  g_autofree char *full = format_active_key (ns, key);
  GCancellable *cancellable = g_hash_table_lookup (
    nuvashalauncher_downloads_get_default ()->active_keys, full);
  return cancellable != NULL ? g_object_ref (cancellable) : NULL;
}

void
nuvashalauncher_downloads_unmark_active_key (const char *ns, const char *key)
{
  if (key == NULL || default_downloads == NULL)
    return;
  g_autofree char *full = format_active_key (ns, key);
  g_hash_table_remove (default_downloads->active_keys, full);
}

static void
nuvashalauncher_downloads_dispose (GObject *object)
{
  NuvashaLauncherDownloads *self = NUVASHALAUNCHER_DOWNLOADS (object);

  g_clear_handle_id (&self->progress_emit_source, g_source_remove);

  g_clear_pointer (&self->service, nuvashalauncher_download_service_free);
  if (default_downloads == self)
    default_downloads = NULL;
  g_clear_pointer (&self->jobs, g_ptr_array_unref);
  g_clear_pointer (&self->active_keys, g_hash_table_unref);

  G_OBJECT_CLASS (nuvashalauncher_downloads_parent_class)->dispose (object);
}

static void
nuvashalauncher_downloads_class_init (NuvashaLauncherDownloadsClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = nuvashalauncher_downloads_dispose;

  signals[SIGNAL_CHANGED] =
    g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
nuvashalauncher_downloads_init (NuvashaLauncherDownloads *self)
{
  self->jobs = g_ptr_array_new_with_free_func (g_object_unref);
  self->active_keys = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
}
