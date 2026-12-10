/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "line-reader.h"

#define READ_SIZE (64 * 1024)
#define MAX_LINE_SIZE (1024 * 1024)

struct _NuvashaLauncherLineReader
{
  GInputStream *stream;
  GCancellable *cancellable;
  gboolean stderr_line;
  NuvashaLauncherLineReaderLineFunc line;
  NuvashaLauncherLineReaderDoneFunc done;
  gpointer user_data;
  GDestroyNotify user_data_free;
  GByteArray *line_buffer;
  gboolean truncated;
};

static void
nuvashalauncher_line_reader_free (NuvashaLauncherLineReader *reader)
{
  g_clear_object (&reader->stream);
  g_clear_object (&reader->cancellable);
  g_clear_pointer (&reader->line_buffer, g_byte_array_unref);

  if (reader->user_data_free != NULL)
    reader->user_data_free (reader->user_data);

  g_free (reader);
}

static void nuvashalauncher_line_reader_read (NuvashaLauncherLineReader *reader);

static void
emit_line (NuvashaLauncherLineReader *reader)
{
  g_autofree char *line = NULL;

  if (reader->line_buffer->len > 0 &&
      reader->line_buffer->data[reader->line_buffer->len - 1] == '\r')
    g_byte_array_set_size (reader->line_buffer, reader->line_buffer->len - 1);

  /* Game output is not guaranteed to be UTF-8, and a truncated line can end
     in the middle of a character. */
  line = g_utf8_make_valid (reader->line_buffer->data != NULL
                              ? (const char *) reader->line_buffer->data
                              : "",
                            (gssize) reader->line_buffer->len);
  if (reader->truncated)
    {
      g_autofree char *limited = g_strconcat (line, " [line truncated]", NULL);
      reader->line (limited, reader->stderr_line, reader->user_data);
    }
  else
    reader->line (line, reader->stderr_line, reader->user_data);

  g_byte_array_set_size (reader->line_buffer, 0);
  reader->truncated = FALSE;
}

static void
consume_bytes (NuvashaLauncherLineReader *reader, const guint8 *data, gsize size)
{
  gsize pos = 0;

  while (pos < size)
    {
      const guint8 *nl = memchr (data + pos, '\n', size - pos);
      gsize chunk_len = nl != NULL ? (gsize) (nl - (data + pos)) : (size - pos);

      if (chunk_len > 0)
        {
          if (reader->line_buffer->len < MAX_LINE_SIZE)
            {
              gsize room = MAX_LINE_SIZE - reader->line_buffer->len;
              gsize copy_len = chunk_len < room ? chunk_len : room;

              g_byte_array_append (reader->line_buffer, data + pos,
                                   (guint) copy_len);
              if (copy_len < chunk_len)
                reader->truncated = TRUE;
            }
          else
            {
              reader->truncated = TRUE;
            }
        }

      if (nl != NULL)
        {
          emit_line (reader);
          pos += chunk_len + 1;
        }
      else
        {
          pos = size;
        }
    }
}

static void
nuvashalauncher_line_reader_read_ready (GObject *source,
                                        GAsyncResult *result,
                                        gpointer user_data)
{
  NuvashaLauncherLineReader *reader = user_data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes =
    g_input_stream_read_bytes_finish (G_INPUT_STREAM (source), result, &error);

  if (bytes == NULL)
    {
      reader->done (error, reader->user_data);
      nuvashalauncher_line_reader_free (reader);
      return;
    }

  if (g_bytes_get_size (bytes) == 0)
    {
      if (reader->line_buffer->len > 0 || reader->truncated)
        emit_line (reader);
      reader->done (NULL, reader->user_data);
      nuvashalauncher_line_reader_free (reader);
      return;
    }

  gsize size = 0;
  const guint8 *data = g_bytes_get_data (bytes, &size);
  consume_bytes (reader, data, size);
  nuvashalauncher_line_reader_read (reader);
}

static void
nuvashalauncher_line_reader_read (NuvashaLauncherLineReader *reader)
{
  g_input_stream_read_bytes_async (reader->stream, READ_SIZE, G_PRIORITY_DEFAULT,
                                   reader->cancellable,
                                   nuvashalauncher_line_reader_read_ready,
                                   reader);
}

NuvashaLauncherLineReader *
nuvashalauncher_line_reader_new (GInputStream *stream,
                                 gboolean stderr_line,
                                 NuvashaLauncherLineReaderLineFunc line,
                                 NuvashaLauncherLineReaderDoneFunc done,
                                 gpointer user_data,
                                 GDestroyNotify user_data_free)
{
  NuvashaLauncherLineReader *reader = g_new0 (NuvashaLauncherLineReader, 1);

  reader->stream = g_object_ref (stream);
  reader->stderr_line = stderr_line;
  reader->line = line;
  reader->done = done;
  reader->user_data = user_data;
  reader->user_data_free = user_data_free;
  reader->line_buffer = g_byte_array_new ();

  return reader;
}

void
nuvashalauncher_line_reader_set_cancellable (NuvashaLauncherLineReader *reader,
                                             GCancellable              *cancellable)
{
  g_return_if_fail (reader != NULL);
  g_set_object (&reader->cancellable, cancellable);
}

void
nuvashalauncher_line_reader_start (NuvashaLauncherLineReader *reader)
{
  g_return_if_fail (reader != NULL);
  nuvashalauncher_line_reader_read (reader);
}
