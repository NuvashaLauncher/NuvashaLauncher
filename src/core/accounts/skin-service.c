/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "skin-service.h"
#include "util/errors.h"
#include "minecraft-services.h"
#include "util/task.h"

#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <string.h>

typedef struct
{
  NuvashaLauncherSkinIdleWatch func;
  gpointer user_data;
} SkinIdleWatch;

struct _NuvashaLauncherSkinActivityTracker
{
  GObject parent_instance;
  guint operations;
  GPtrArray *idle_watches;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinActivityTracker,
                     nuvashalauncher_skin_activity_tracker,
                     G_TYPE_OBJECT)

enum
{
  TRACKER_PROP_0,
  TRACKER_PROP_ACTIVE,
  TRACKER_N_PROPS
};

enum
{
  TRACKER_SIGNAL_IDLE,
  TRACKER_N_SIGNALS
};

static GParamSpec *tracker_props[TRACKER_N_PROPS];
static guint tracker_signals[TRACKER_N_SIGNALS];

static void
nuvashalauncher_skin_activity_tracker_get_property (GObject    *object,
                                                    guint       prop_id,
                                                    GValue     *value,
                                                    GParamSpec *pspec)
{
  NuvashaLauncherSkinActivityTracker *self =
    NUVASHALAUNCHER_SKIN_ACTIVITY_TRACKER (object);

  switch (prop_id)
    {
    case TRACKER_PROP_ACTIVE:
      g_value_set_boolean (value, self->operations > 0);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_skin_activity_tracker_finalize (GObject *object)
{
  NuvashaLauncherSkinActivityTracker *self =
    NUVASHALAUNCHER_SKIN_ACTIVITY_TRACKER (object);

  g_clear_pointer (&self->idle_watches, g_ptr_array_unref);
  G_OBJECT_CLASS (nuvashalauncher_skin_activity_tracker_parent_class)->finalize (object);
}

static void
nuvashalauncher_skin_activity_tracker_class_init (NuvashaLauncherSkinActivityTrackerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = nuvashalauncher_skin_activity_tracker_get_property;
  object_class->finalize = nuvashalauncher_skin_activity_tracker_finalize;

  tracker_props[TRACKER_PROP_ACTIVE] =
    g_param_spec_boolean ("active", NULL, NULL, FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_properties (object_class, TRACKER_N_PROPS, tracker_props);

  tracker_signals[TRACKER_SIGNAL_IDLE] =
    g_signal_new ("idle",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);
}

static void
nuvashalauncher_skin_activity_tracker_init (NuvashaLauncherSkinActivityTracker *self G_GNUC_UNUSED)
{
}

NuvashaLauncherSkinActivityTracker *
nuvashalauncher_skin_activity_tracker_new (void)
{
  return g_object_new (NUVASHALAUNCHER_TYPE_SKIN_ACTIVITY_TRACKER, NULL);
}

NuvashaLauncherSkinActivityTracker *
nuvashalauncher_skin_activity_tracker_get_default (void)
{
  static gsize init_once = 0;

  if (g_once_init_enter (&init_once))
    {
      NuvashaLauncherSkinActivityTracker *tracker =
        nuvashalauncher_skin_activity_tracker_new ();
      g_once_init_leave (&init_once, (gsize) tracker);
    }
  return (NuvashaLauncherSkinActivityTracker *) init_once;
}

gboolean
nuvashalauncher_skin_activity_tracker_get_active (NuvashaLauncherSkinActivityTracker *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SKIN_ACTIVITY_TRACKER (self), FALSE);
  return self->operations > 0;
}

static void
tracker_begin (NuvashaLauncherSkinActivityTracker *tracker)
{
  if (tracker == NULL)
    return;
  tracker->operations++;
  if (tracker->operations == 1)
    g_object_notify_by_pspec (G_OBJECT (tracker), tracker_props[TRACKER_PROP_ACTIVE]);
}

static void
tracker_end (NuvashaLauncherSkinActivityTracker *tracker)
{
  if (tracker == NULL || tracker->operations == 0)
    return;
  tracker->operations--;
  if (tracker->operations == 0)
    g_object_notify_by_pspec (G_OBJECT (tracker), tracker_props[TRACKER_PROP_ACTIVE]);
}

static void
tracker_notify_idle (NuvashaLauncherSkinActivityTracker *tracker)
{
  if (tracker == NULL || tracker->operations != 0)
    return;

  g_signal_emit (tracker, tracker_signals[TRACKER_SIGNAL_IDLE], 0);

  if (tracker->idle_watches == NULL || tracker->idle_watches->len == 0)
    return;

  g_autoptr (GPtrArray) snapshot = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < tracker->idle_watches->len; i++)
    {
      SkinIdleWatch *watch = g_ptr_array_index (tracker->idle_watches, i);
      SkinIdleWatch *copy = g_new (SkinIdleWatch, 1);
      *copy = *watch;
      g_ptr_array_add (snapshot, copy);
    }

  for (guint i = 0; i < snapshot->len; i++)
    {
      SkinIdleWatch *copy = g_ptr_array_index (snapshot, i);
      gboolean still_registered = FALSE;

      if (tracker->idle_watches != NULL)
        {
          for (guint j = 0; j < tracker->idle_watches->len; j++)
            {
              SkinIdleWatch *cur = g_ptr_array_index (tracker->idle_watches, j);
              if (cur->func == copy->func && cur->user_data == copy->user_data)
                {
                  still_registered = TRUE;
                  break;
                }
            }
        }

      if (still_registered)
        copy->func (copy->user_data);
    }
}

void
nuvashalauncher_skin_service_add_idle_watch (NuvashaLauncherSkinIdleWatch func,
                                             gpointer                     user_data)
{
  NuvashaLauncherSkinActivityTracker *tracker =
    nuvashalauncher_skin_activity_tracker_get_default ();

  g_return_if_fail (func != NULL);

  if (tracker->idle_watches == NULL)
    tracker->idle_watches = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < tracker->idle_watches->len; i++)
    {
      SkinIdleWatch *existing = g_ptr_array_index (tracker->idle_watches, i);
      if (existing->func == func && existing->user_data == user_data)
        return;
    }

  SkinIdleWatch *watch = g_new (SkinIdleWatch, 1);
  watch->func = func;
  watch->user_data = user_data;
  g_ptr_array_add (tracker->idle_watches, watch);
}

void
nuvashalauncher_skin_service_remove_idle_watch (NuvashaLauncherSkinIdleWatch func,
                                                gpointer                     user_data)
{
  NuvashaLauncherSkinActivityTracker *tracker =
    nuvashalauncher_skin_activity_tracker_get_default ();

  if (tracker->idle_watches == NULL)
    return;

  for (guint i = 0; i < tracker->idle_watches->len; i++)
    {
      SkinIdleWatch *existing = g_ptr_array_index (tracker->idle_watches, i);
      if (existing->func == func && existing->user_data == user_data)
        {
          g_ptr_array_remove_index (tracker->idle_watches, i);
          if (tracker->idle_watches->len == 0)
            g_clear_pointer (&tracker->idle_watches, g_ptr_array_unref);
          return;
        }
    }
}

gboolean
nuvashalauncher_skin_service_background_work_active (void)
{
  return nuvashalauncher_skin_activity_tracker_get_active (
    nuvashalauncher_skin_activity_tracker_get_default ());
}

struct _NuvashaLauncherSkinService
{
  GObject parent_instance;
  NuvashaLauncherSkinActivityTracker *tracker;
  NuvashaLauncherAccount *account;
  NuvashaLauncherSkinClassicPreparer classic_preparer;

  gboolean busy;
  gboolean upload_in_flight;
  gint64 upload_retry_after;
  guint upload_retry_source;
  guint upload_retry_attempt;
  char *pending_upload_url;
  char *pending_upload_variant;
  GCancellable *upload_cancellable;
  char *pending_cape_id;
  gboolean cape_in_flight;
  gint64 cape_retry_after;
  guint cape_retry_source;
  guint cape_retry_attempt;
  guint delete_in_flight;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherSkinService, nuvashalauncher_skin_service, G_TYPE_OBJECT)

enum
{
  PROP_0,
  PROP_BUSY,
  N_PROPS
};

enum
{
  SIGNAL_UPLOAD_SUCCEEDED,
  SIGNAL_DELETE_SUCCEEDED,
  SIGNAL_ERROR,
  N_SIGNALS
};

static GParamSpec *skin_service_props[N_PROPS];
static guint skin_service_signals[N_SIGNALS];

#define SKIN_MAX_BYTES (1024 * 1024)

typedef struct
{
  NuvashaLauncherSkinService *service;
  char *url;
  char *variant;
  GCancellable *cancellable;
  SoupMessage *message;
  GInputStream *download_stream;
  GByteArray *download_buf;
  gboolean background_counted;
} SkinUpload;

typedef struct
{
  NuvashaLauncherSkinService *service;
  char *cape_id;
  SoupMessage *message;
} CapeChange;

static void schedule_pending_skin_upload (NuvashaLauncherSkinService *self, guint delay);
static void start_pending_skin_upload (NuvashaLauncherSkinService *self);
static void send_pending_cape_change (NuvashaLauncherSkinService *self);

static void
skin_service_update_busy (NuvashaLauncherSkinService *self)
{
  gboolean now_busy;

  if (self == NULL)
    return;

  now_busy = self->upload_in_flight || self->cape_in_flight ||
             self->delete_in_flight > 0;
  if (self->busy != now_busy)
    {
      self->busy = now_busy;
      g_object_notify_by_pspec (G_OBJECT (self), skin_service_props[PROP_BUSY]);
    }
}

static void
nuvashalauncher_skin_service_get_property (GObject    *object,
                                           guint       prop_id,
                                           GValue     *value,
                                           GParamSpec *pspec)
{
  NuvashaLauncherSkinService *self = NUVASHALAUNCHER_SKIN_SERVICE (object);

  switch (prop_id)
    {
    case PROP_BUSY:
      g_value_set_boolean (value, self->busy);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}

static void
nuvashalauncher_skin_service_finalize (GObject *object)
{
  NuvashaLauncherSkinService *self = NUVASHALAUNCHER_SKIN_SERVICE (object);

  g_clear_handle_id (&self->upload_retry_source, g_source_remove);
  g_clear_handle_id (&self->cape_retry_source, g_source_remove);
  g_clear_object (&self->upload_cancellable);
  g_clear_pointer (&self->pending_upload_url, g_free);
  g_clear_pointer (&self->pending_upload_variant, g_free);
  g_clear_pointer (&self->pending_cape_id, g_free);
  g_clear_pointer (&self->account, nuvashalauncher_account_free);
  g_clear_object (&self->tracker);

  G_OBJECT_CLASS (nuvashalauncher_skin_service_parent_class)->finalize (object);
}

static void
nuvashalauncher_skin_service_class_init (NuvashaLauncherSkinServiceClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = nuvashalauncher_skin_service_get_property;
  object_class->finalize = nuvashalauncher_skin_service_finalize;

  skin_service_props[PROP_BUSY] =
    g_param_spec_boolean ("busy", NULL, NULL, FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_properties (object_class, N_PROPS, skin_service_props);

  skin_service_signals[SIGNAL_UPLOAD_SUCCEEDED] =
    g_signal_new ("upload-succeeded",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  skin_service_signals[SIGNAL_DELETE_SUCCEEDED] =
    g_signal_new ("delete-succeeded",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 0);

  skin_service_signals[SIGNAL_ERROR] =
    g_signal_new ("error",
                  G_TYPE_FROM_CLASS (klass),
                  G_SIGNAL_RUN_LAST,
                  0, NULL, NULL, NULL,
                  G_TYPE_NONE, 1, G_TYPE_ERROR);
}

static void
nuvashalauncher_skin_service_init (NuvashaLauncherSkinService *self G_GNUC_UNUSED)
{
}

static void
notify_error (NuvashaLauncherSkinService *self, const GError *error)
{
  if (self != NULL && error != NULL && !nuvashalauncher_error_is_cancelled (error))
    g_signal_emit (self, skin_service_signals[SIGNAL_ERROR], 0, error);
}

static void
skin_upload_free (SkinUpload *upload)
{
  NuvashaLauncherSkinService *service = upload->service;

  g_free (upload->url);
  g_free (upload->variant);
  g_clear_object (&upload->cancellable);
  g_clear_object (&upload->message);
  g_clear_object (&upload->download_stream);
  g_clear_pointer (&upload->download_buf, g_byte_array_unref);
  g_free (upload);
  g_clear_object (&service);
}

static void
skin_upload_background_finish (SkinUpload *upload)
{
  if (upload != NULL && upload->background_counted)
    {
      upload->background_counted = FALSE;
      if (upload->service != NULL)
        tracker_end (upload->service->tracker);
    }
}

NuvashaLauncherSkinService *
nuvashalauncher_skin_service_new_with_tracker (const NuvashaLauncherAccount       *account,
                                               NuvashaLauncherSkinActivityTracker *tracker)
{
  NuvashaLauncherSkinService *self =
    g_object_new (NUVASHALAUNCHER_TYPE_SKIN_SERVICE, NULL);

  self->tracker = tracker != NULL
    ? g_object_ref (tracker)
    : g_object_ref (nuvashalauncher_skin_activity_tracker_get_default ());
  self->account = account != NULL ? nuvashalauncher_account_copy (account) : NULL;
  return self;
}

NuvashaLauncherSkinService *
nuvashalauncher_skin_service_new (const NuvashaLauncherAccount *account)
{
  return nuvashalauncher_skin_service_new_with_tracker (account, NULL);
}

gboolean
nuvashalauncher_skin_service_get_busy (NuvashaLauncherSkinService *self)
{
  g_return_val_if_fail (NUVASHALAUNCHER_IS_SKIN_SERVICE (self), FALSE);
  return self->busy;
}

void
nuvashalauncher_skin_service_set_classic_preparer (NuvashaLauncherSkinService         *self,
                                                   NuvashaLauncherSkinClassicPreparer  preparer)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_SERVICE (self));
  self->classic_preparer = preparer;
}

static void
on_skin_upload_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  SkinUpload *upload = user_data;
  g_autoptr (NuvashaLauncherSkinService) self =
    upload != NULL ? g_object_ref (upload->service) : NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) response =
    nuvashalauncher_minecraft_services_send_finish (result, &error);
  gboolean rate_limited = error != NULL &&
                          error->domain == NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR &&
                          error->code == NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED;

  if (self != NULL && (response == NULL || error != NULL) && rate_limited &&
      self->upload_retry_attempt < 3)
    {
      guint delay = nuvashalauncher_minecraft_services_retry_delay (
        upload != NULL ? upload->message : NULL, self->upload_retry_attempt++);

      /* Keep the failed selection unless the user has already selected a
       * newer one. The next attempt always uses the latest pending URL. */
      if (self->pending_upload_url == NULL && upload != NULL)
        {
          self->pending_upload_url = g_strdup (upload->url);
          self->pending_upload_variant = g_strdup (upload->variant);
        }
      self->upload_retry_after = g_get_monotonic_time () / G_USEC_PER_SEC + delay;
      schedule_pending_skin_upload (self, delay);
      notify_error (self, error);
    }
  else if (self != NULL && (response == NULL || error != NULL))
    {
      g_autoptr (GError) final_error = NULL;
      self->upload_retry_attempt = 0;
      if (rate_limited)
        {
          final_error = g_error_new_literal (
            NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
            NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
            nuvashalauncher_error_message (error));
          notify_error (self, final_error);
        }
      else
        {
          notify_error (self, error);
        }
    }

  if (self != NULL)
    {
      self->upload_in_flight = FALSE;
      g_clear_object (&self->upload_cancellable);
      if (response != NULL && error == NULL)
        {
          self->upload_retry_after = 0;
          self->upload_retry_attempt = 0;
          g_signal_emit (self, skin_service_signals[SIGNAL_UPLOAD_SUCCEEDED], 0);
        }
    }
  skin_upload_background_finish (upload);
  if (self != NULL && !rate_limited)
    {
      start_pending_skin_upload (self);
      if (!self->upload_in_flight)
        send_pending_cape_change (self);
    }
  skin_service_update_busy (self);
  if (self != NULL)
    tracker_notify_idle (self->tracker);

  if (upload != NULL)
    skin_upload_free (upload);
}

static gboolean
bytes_look_like_png (GBytes *bytes)
{
  static const guint8 png_magic[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
  gsize len = 0;
  const guint8 *data = bytes != NULL ? g_bytes_get_data (bytes, &len) : NULL;
  return data != NULL && len >= sizeof (png_magic) && len <= (1024 * 1024) &&
         memcmp (data, png_magic, sizeof (png_magic)) == 0;
}

static void
send_skin_upload (SkinUpload *upload, GBytes *bytes)
{
  NuvashaLauncherSkinService *self = upload->service;
  g_autoptr (GBytes) body = NULL;
  g_autoptr (GBytes) prepared = NULL;
  g_autofree char *content_type = NULL;

  if (!bytes_look_like_png (bytes))
    {
      g_autoptr (GError) invalid = g_error_new_literal (
        G_IO_ERROR,
        G_IO_ERROR_INVALID_DATA,
        "skin file is not a valid PNG within size limits");
      notify_error (self, invalid);
      self->upload_in_flight = FALSE;
      g_clear_object (&self->upload_cancellable);
      skin_upload_background_finish (upload);
      skin_upload_free (upload);
      start_pending_skin_upload (self);
      if (!self->upload_in_flight)
        send_pending_cape_change (self);
      skin_service_update_busy (self);
      tracker_notify_idle (self->tracker);
      return;
    }

  SoupMessage *message = nuvashalauncher_minecraft_services_message (
    SOUP_METHOD_POST, "/minecraft/profile/skins",
    self->account->access_token);
  prepared = (g_ascii_strcasecmp (upload->variant, "CLASSIC") == 0 &&
              self->classic_preparer != NULL)
    ? self->classic_preparer (bytes) : g_bytes_ref (bytes);
  if (message == NULL || prepared == NULL)
    {
      g_clear_object (&message);
      g_autoptr (GError) invalid = g_error_new_literal (
        G_IO_ERROR,
        G_IO_ERROR_INVALID_DATA,
        "could not prepare skin upload");
      notify_error (self, invalid);
      self->upload_in_flight = FALSE;
      g_clear_object (&self->upload_cancellable);
      skin_upload_background_finish (upload);
      skin_upload_free (upload);
      start_pending_skin_upload (self);
      if (!self->upload_in_flight)
        send_pending_cape_change (self);
      skin_service_update_busy (self);
      tracker_notify_idle (self->tracker);
      return;
    }
  body = nuvashalauncher_minecraft_services_skin_multipart (prepared, upload->variant,
                                                            &content_type);
  soup_message_set_request_body_from_bytes (message, content_type, body);
  g_clear_object (&upload->message);
  upload->message = message;
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_minecraft_services_send_async (message, upload->cancellable,
                                                   on_skin_upload_done, upload));
}

static void
skin_upload_finish_and_advance (SkinUpload *upload, const GError *error)
{
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (upload->service);

  if (error != NULL)
    notify_error (self, error);
  self->upload_in_flight = FALSE;
  g_clear_object (&self->upload_cancellable);
  skin_upload_background_finish (upload);
  skin_upload_free (upload);
  start_pending_skin_upload (self);
  if (!self->upload_in_flight)
    send_pending_cape_change (self);
  skin_service_update_busy (self);
  tracker_notify_idle (self->tracker);
}

static void
on_skin_download_chunk (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinUpload *upload = user_data;
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (upload->service);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) chunk = g_input_stream_read_bytes_finish (
    G_INPUT_STREAM (source), result, &error);

  if (chunk == NULL)
    {
      skin_upload_finish_and_advance (upload, error);
      return;
    }

  gsize n = g_bytes_get_size (chunk);
  if (n == 0)
    {
      g_autoptr (GBytes) bytes = g_byte_array_free_to_bytes (
        g_steal_pointer (&upload->download_buf));
      g_clear_object (&upload->download_stream);

      if (self->pending_upload_url != NULL)
        {
          skin_upload_finish_and_advance (upload, NULL);
          return;
        }
      send_skin_upload (upload, bytes);
      return;
    }

  if ((gsize) upload->download_buf->len + n > SKIN_MAX_BYTES)
    {
      g_autoptr (GError) size_error = g_error_new_literal (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "skin download exceeded 1 MiB limit");
      skin_upload_finish_and_advance (upload, size_error);
      return;
    }

  g_byte_array_append (upload->download_buf, g_bytes_get_data (chunk, NULL), (guint) n);
  g_input_stream_read_bytes_async (
    upload->download_stream,
    MIN (65536u, (gsize) (SKIN_MAX_BYTES + 1) - upload->download_buf->len),
    G_PRIORITY_DEFAULT, upload->cancellable,
    on_skin_download_chunk, upload);
}

static void
on_skin_download_stream_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinUpload *upload = user_data;
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (upload->service);
  g_autoptr (GError) error = NULL;
  g_autoptr (GInputStream) stream = soup_session_send_finish (
    SOUP_SESSION (source), result, &error);

  if (upload->message != NULL &&
      !SOUP_STATUS_IS_SUCCESSFUL (soup_message_get_status (upload->message)))
    {
      g_clear_object (&stream);
      g_clear_error (&error);
      g_set_error (&error, NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
                   NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
                   "skin request returned HTTP status %u",
                   soup_message_get_status (upload->message));
    }
  if (stream == NULL)
    {
      skin_upload_finish_and_advance (upload, error);
      return;
    }

  goffset content_length = soup_message_headers_get_content_length (
    soup_message_get_response_headers (upload->message));
  if (content_length > SKIN_MAX_BYTES)
    {
      g_autoptr (GError) size_error = g_error_new_literal (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "skin download exceeded 1 MiB limit");
      skin_upload_finish_and_advance (upload, size_error);
      return;
    }

  if (self->pending_upload_url != NULL)
    {
      skin_upload_finish_and_advance (upload, NULL);
      return;
    }

  upload->download_stream = g_steal_pointer (&stream);
  upload->download_buf = g_byte_array_new ();
  g_input_stream_read_bytes_async (
    upload->download_stream,
    MIN (65536u, (gsize) (SKIN_MAX_BYTES + 1) - upload->download_buf->len),
    G_PRIORITY_DEFAULT, upload->cancellable,
    on_skin_download_chunk, upload);
}

static void
on_skin_upload_file_loaded (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinUpload *upload = user_data;
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (upload->service);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_file_load_bytes_finish (G_FILE (source), result, NULL, &error);

  if (bytes == NULL)
    {
      skin_upload_finish_and_advance (upload, error);
      return;
    }
  if (g_bytes_get_size (bytes) > SKIN_MAX_BYTES)
    {
      g_autoptr (GError) size_error = g_error_new_literal (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "skin file is too large (maximum 1 MiB)");
      skin_upload_finish_and_advance (upload, size_error);
      return;
    }
  if (self->pending_upload_url != NULL)
    {
      skin_upload_finish_and_advance (upload, NULL);
      return;
    }
  send_skin_upload (upload, bytes);
}

static void
on_skin_upload_file_info_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SkinUpload *upload = user_data;
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (upload->service);
  g_autoptr (GError) error = NULL;
  g_autoptr (GFileInfo) info =
    g_file_query_info_finish (G_FILE (source), result, &error);

  if (info == NULL)
    {
      skin_upload_finish_and_advance (upload, error);
      return;
    }
  if (g_file_info_get_file_type (info) != G_FILE_TYPE_REGULAR)
    {
      g_autoptr (GError) type_error = g_error_new_literal (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "skin file is not a regular file");
      skin_upload_finish_and_advance (upload, type_error);
      return;
    }
  if (g_file_info_get_size (info) > SKIN_MAX_BYTES)
    {
      g_autoptr (GError) size_error = g_error_new_literal (
        G_IO_ERROR, G_IO_ERROR_FAILED,
        "skin file is too large (maximum 1 MiB)");
      skin_upload_finish_and_advance (upload, size_error);
      return;
    }
  if (self->pending_upload_url != NULL)
    {
      skin_upload_finish_and_advance (upload, NULL);
      return;
    }
  g_file_load_bytes_async (G_FILE (source), upload->cancellable,
                           on_skin_upload_file_loaded, upload);
}

static void
start_pending_skin_upload (NuvashaLauncherSkinService *self)
{
  g_autoptr (GFile) file = NULL;
  SkinUpload *upload;
  gint64 now = g_get_real_time () / 1000000;
  gint64 mono_now = g_get_monotonic_time () / G_USEC_PER_SEC;

  if (self == NULL || self->pending_upload_url == NULL ||
      self->account == NULL || self->account->access_token == NULL ||
      !nuvashalauncher_account_token_is_valid (self->account, now) ||
      self->upload_in_flight)
    return;

  if (self->upload_retry_after > mono_now)
    {
      guint delay = (guint) (self->upload_retry_after - mono_now);

      if (self->upload_retry_source == 0)
        schedule_pending_skin_upload (self, delay);
      return;
    }

  if (self->upload_retry_source != 0)
    {
      g_source_remove (self->upload_retry_source);
      self->upload_retry_source = 0;
    }

  {
    g_autofree char *url = g_steal_pointer (&self->pending_upload_url);
    g_autofree char *variant = g_steal_pointer (&self->pending_upload_variant);

    if (variant == NULL || *variant == '\0')
      variant = g_strdup ("CLASSIC");

    if (!g_str_has_prefix (url, "file://") &&
        !g_str_has_prefix (url, "https://"))
      return;

    if (!g_str_has_prefix (url, "file://"))
      {
        g_autoptr (SoupSession) session = nuvashalauncher_minecraft_services_session ();
        g_autoptr (SoupMessage) message = soup_message_new (SOUP_METHOD_GET, url);

        if (message == NULL)
          return;

        soup_message_add_flags (message, SOUP_MESSAGE_NO_REDIRECT);

        self->upload_in_flight = TRUE;
        skin_service_update_busy (self);
        upload = g_new0 (SkinUpload, 1);
        upload->service = g_object_ref (self);
        upload->url = g_steal_pointer (&url);
        upload->variant = g_steal_pointer (&variant);
        upload->cancellable = g_cancellable_new ();
        upload->background_counted = TRUE;
        tracker_begin (self->tracker);
        self->upload_cancellable = g_object_ref (upload->cancellable);
        upload->message = g_steal_pointer (&message);
        soup_session_send_async (session, upload->message,
                                 G_PRIORITY_DEFAULT, upload->cancellable,
                                 on_skin_download_stream_ready, upload);
        return;
      }

    self->upload_in_flight = TRUE;
    skin_service_update_busy (self);

    file = g_file_new_for_uri (url);
    upload = g_new0 (SkinUpload, 1);
    upload->service = g_object_ref (self);
    upload->url = g_steal_pointer (&url);
    upload->variant = g_steal_pointer (&variant);
    upload->cancellable = g_cancellable_new ();
    upload->background_counted = TRUE;
    tracker_begin (self->tracker);
    self->upload_cancellable = g_object_ref (upload->cancellable);
    g_file_query_info_async (file,
                             G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                             G_FILE_ATTRIBUTE_STANDARD_SIZE,
                             G_FILE_QUERY_INFO_NONE,
                             G_PRIORITY_DEFAULT,
                             upload->cancellable,
                             on_skin_upload_file_info_ready, upload);
  }
}

static gboolean
retry_pending_skin_upload (gpointer user_data)
{
  NuvashaLauncherSkinService *self = user_data;

  self->upload_retry_source = 0;
  self->upload_retry_after = 0;
  start_pending_skin_upload (self);
  return G_SOURCE_REMOVE;
}

static void
schedule_pending_skin_upload (NuvashaLauncherSkinService *self, guint delay)
{
  if (self->upload_retry_source != 0)
    g_source_remove (self->upload_retry_source);
  self->upload_retry_source = g_timeout_add_seconds_full (
    G_PRIORITY_DEFAULT, MAX (1u, delay), retry_pending_skin_upload,
    g_object_ref (self), g_object_unref);
}

void
nuvashalauncher_skin_service_upload_skin (NuvashaLauncherSkinService *self,
                                          const char                 *url,
                                          const char                 *variant)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_SERVICE (self));

  if (url == NULL ||
      (!g_str_has_prefix (url, "file://") &&
       !g_str_has_prefix (url, "https://")))
    return;

  if (self->upload_in_flight && self->upload_cancellable != NULL)
    g_cancellable_cancel (self->upload_cancellable);
  g_free (self->pending_upload_url);
  self->pending_upload_url = g_strdup (url);
  g_free (self->pending_upload_variant);
  self->pending_upload_variant = g_strdup (
    variant != NULL && g_ascii_strcasecmp (variant, "SLIM") == 0
      ? "SLIM" : "CLASSIC");

  if (!self->upload_in_flight)
    start_pending_skin_upload (self);
}

static void
on_active_skin_delete_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                            gpointer user_data)
{
  g_autoptr (NuvashaLauncherSkinService) self = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    nuvashalauncher_minecraft_services_send_finish (result, &error);

  if (self->delete_in_flight > 0)
    self->delete_in_flight--;
  tracker_end (self->tracker);

  if (bytes != NULL && error == NULL)
    {
      g_signal_emit (self, skin_service_signals[SIGNAL_DELETE_SUCCEEDED], 0);
    }
  else
    {
      g_warning ("%s", nuvashalauncher_error_message (error));
      notify_error (self, error);
    }

  skin_service_update_busy (self);
  tracker_notify_idle (self->tracker);
}

static void
cape_change_free (CapeChange *change)
{
  if (change == NULL)
    return;
  g_clear_object (&change->service);
  g_free (change->cape_id);
  g_clear_object (&change->message);
  g_free (change);
}

static gboolean
retry_pending_cape_change (gpointer user_data)
{
  NuvashaLauncherSkinService *self = user_data;

  self->cape_retry_source = 0;
  self->cape_retry_after = 0;
  send_pending_cape_change (self);
  return G_SOURCE_REMOVE;
}

static void
schedule_pending_cape_change (NuvashaLauncherSkinService *self, guint delay)
{
  g_clear_handle_id (&self->cape_retry_source, g_source_remove);
  self->cape_retry_source = g_timeout_add_seconds_full (
    G_PRIORITY_DEFAULT, MAX (1u, delay), retry_pending_cape_change,
    g_object_ref (self), g_object_unref);
}

static void
on_cape_change_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                     gpointer user_data)
{
  CapeChange *change = user_data;
  g_autoptr (NuvashaLauncherSkinService) self = g_object_ref (change->service);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    nuvashalauncher_minecraft_services_send_finish (result, &error);
  gboolean rate_limited = error != NULL &&
                          error->domain == NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR &&
                          error->code == NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_RATE_LIMITED;

  tracker_end (self->tracker);

  self->cape_in_flight = FALSE;

  if ((bytes == NULL || error != NULL) && rate_limited &&
      self->cape_retry_attempt < 3)
    {
      guint delay = nuvashalauncher_minecraft_services_retry_delay (
        change->message, self->cape_retry_attempt++);

      if (self->pending_cape_id == NULL && change->cape_id != NULL)
        self->pending_cape_id = g_strdup (change->cape_id);
      self->cape_retry_after = g_get_monotonic_time () / G_USEC_PER_SEC + delay;
      schedule_pending_cape_change (self, delay);
      g_warning ("%s", nuvashalauncher_error_message (error));
      notify_error (self, error);
    }
  else if (bytes == NULL || error != NULL)
    {
      g_autoptr (GError) final_error = NULL;
      self->cape_retry_attempt = 0;
      g_warning ("%s", nuvashalauncher_error_message (error));
      if (rate_limited)
        {
          final_error = g_error_new_literal (
            NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR,
            NUVASHALAUNCHER_MINECRAFT_SERVICES_ERROR_HTTP,
            nuvashalauncher_error_message (error));
          notify_error (self, final_error);
        }
      else
        {
          notify_error (self, error);
        }
    }
  else
    {
      self->cape_retry_after = 0;
      self->cape_retry_attempt = 0;
    }

  if (!rate_limited && !self->upload_in_flight)
    send_pending_cape_change (self);

  skin_service_update_busy (self);
  tracker_notify_idle (self->tracker);
  cape_change_free (change);
}

static void
send_pending_cape_change (NuvashaLauncherSkinService *self)
{
  SoupMessage *message;
  CapeChange *change;
  g_autofree char *cape_id = NULL;
  gint64 now = g_get_real_time () / 1000000;
  gint64 mono_now = g_get_monotonic_time () / G_USEC_PER_SEC;

  if (self == NULL || self->pending_cape_id == NULL || self->cape_in_flight)
    return;
  if (self->account == NULL || self->account->access_token == NULL ||
      !nuvashalauncher_account_token_is_valid (self->account, now))
    return;
  if (self->cape_retry_after > mono_now)
    {
      guint delay = (guint) (self->cape_retry_after - mono_now);

      if (self->cape_retry_source == 0)
        schedule_pending_cape_change (self, delay);
      return;
    }
  g_clear_handle_id (&self->cape_retry_source, g_source_remove);

  cape_id = g_steal_pointer (&self->pending_cape_id);
  message = nuvashalauncher_minecraft_services_message (
    cape_id != NULL && *cape_id != '\0' ? SOUP_METHOD_PUT : SOUP_METHOD_DELETE,
    "/minecraft/profile/capes/active", self->account->access_token);
  if (message == NULL)
    return;
  if (cape_id != NULL && *cape_id != '\0')
    {
      g_autoptr (JsonBuilder) builder = json_builder_new ();
      g_autoptr (JsonGenerator) generator = json_generator_new ();
      g_autoptr (JsonNode) root = NULL;
      gsize json_len = 0;
      g_autofree char *json = NULL;
      g_autoptr (GBytes) body_bytes = NULL;

      json_builder_begin_object (builder);
      json_builder_set_member_name (builder, "capeId");
      json_builder_add_string_value (builder, cape_id);
      json_builder_end_object (builder);
      root = json_builder_get_root (builder);
      json_generator_set_root (generator, root);
      json = json_generator_to_data (generator, &json_len);
      body_bytes = g_bytes_new_take (g_steal_pointer (&json), json_len);
      soup_message_set_request_body_from_bytes (message, "application/json",
                                                body_bytes);
    }

  self->cape_in_flight = TRUE;
  skin_service_update_busy (self);
  change = g_new0 (CapeChange, 1);
  change->service = g_object_ref (self);
  change->cape_id = g_steal_pointer (&cape_id);
  change->message = g_object_ref (message);

  tracker_begin (self->tracker);
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_minecraft_services_send_async (message, NULL,
                                                   on_cape_change_done,
                                                   change));
  g_object_unref (message);
}

void
nuvashalauncher_skin_service_set_cape (NuvashaLauncherSkinService *self,
                                       const char                 *cape_id)
{
  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_SERVICE (self));

  g_free (self->pending_cape_id);
  self->pending_cape_id = g_strdup (cape_id != NULL ? cape_id : "");

  if (self->upload_in_flight || self->cape_in_flight)
    return;

  send_pending_cape_change (self);
}

void
nuvashalauncher_skin_service_delete_active_skin (NuvashaLauncherSkinService *self,
                                                 GCancellable               *cancellable)
{
  SoupMessage *message;

  g_return_if_fail (NUVASHALAUNCHER_IS_SKIN_SERVICE (self));

  if (self->account == NULL ||
      self->account->type != NUVASHALAUNCHER_ACCOUNT_MICROSOFT ||
      self->account->access_token == NULL ||
      !nuvashalauncher_account_token_is_valid (self->account, g_get_real_time () / 1000000))
    return;

  message = nuvashalauncher_minecraft_services_message (
    SOUP_METHOD_DELETE, "/minecraft/profile/skins/active",
    self->account->access_token);
  if (message == NULL)
    return;
  self->delete_in_flight++;
  skin_service_update_busy (self);
  tracker_begin (self->tracker);
  nuvashalauncher_task_scope_unref_when_done (
    nuvashalauncher_minecraft_services_send_async (message, cancellable,
                                                   on_active_skin_delete_done,
                                                   g_object_ref (self)));
  g_object_unref (message);
}
