/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Murmur2 (32-bit, seed 1) fingerprinting with whitespace stripping
 * (bytes 9, 10, 13, 32 ignored), matching CurseForge's official algorithm. */

#define _POSIX_C_SOURCE 200809L

#include "curseforge.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static inline gboolean
is_cf_whitespace (guint8 b)
{
  return b == 9 || b == 10 || b == 13 || b == 32;
}

guint32
nuvashalauncher_curseforge_fingerprint_bytes (const guint8 *data, gsize length)
{
  const guint32 m = 0x5bd1e995U;
  const guint32 r = 24U;

  gsize normalized_len = 0;
  for (gsize i = 0; i < length; i++)
    {
      if (!is_cf_whitespace (data[i]))
        normalized_len++;
    }

  guint32 h = 1U ^ (guint32) normalized_len;
  guint32 k = 0;
  guint shift = 0;

  for (gsize i = 0; i < length; i++)
    {
      guint8 b = data[i];
      if (is_cf_whitespace (b))
        continue;

      k |= ((guint32) b) << shift;
      shift += 8;

      if (shift == 32)
        {
          k *= m;
          k ^= k >> r;
          k *= m;

          h *= m;
          h ^= k;

          k = 0;
          shift = 0;
        }
    }

  if (shift > 0)
    {
      h ^= k;
      h *= m;
    }

  h ^= h >> 13;
  h *= m;
  h ^= h >> 15;

  return h;
}

static ssize_t
read_fingerprint_chunk (int fd, guint8 *buf, gsize capacity, const char *path, GError **error)
{
  ssize_t n;
  do
    n = read (fd, buf, capacity);
  while (n < 0 && errno == EINTR);

  if (n < 0)
    {
      int saved = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "Failed to read \"%s\": %s", path, g_strerror (saved));
    }
  return n;
}

gboolean
nuvashalauncher_curseforge_fingerprint_file (const char *path,
                                             guint32    *out_fingerprint,
                                             GError    **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  g_return_val_if_fail (out_fingerprint != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  int fd = open (path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    {
      int saved = errno;
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "Failed to open \"%s\": %s", path, g_strerror (saved));
      return FALSE;
    }

  guint8 buf[65536];
  gsize normalized_len = 0;

  /* Pass 1: count non-whitespace bytes without loading the file into RAM. */
  for (;;)
    {
      ssize_t n = read_fingerprint_chunk (fd, buf, sizeof (buf), path, error);
      if (n < 0)
        {
          close (fd);
          return FALSE;
        }
      if (n == 0)
        break;
      for (ssize_t i = 0; i < n; i++)
        {
          if (!is_cf_whitespace (buf[i]))
            normalized_len++;
        }
    }

  if (lseek (fd, 0, SEEK_SET) < 0)
    {
      int saved = errno;
      close (fd);
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved),
                   "Failed to rewind \"%s\": %s", path, g_strerror (saved));
      return FALSE;
    }

  /* Pass 2: stream Murmur2 incrementally in 64 KiB chunks. */
  const guint32 m = 0x5bd1e995U;
  const guint32 r = 24U;
  guint32 h = 1U ^ (guint32) normalized_len;
  guint32 k = 0;
  guint shift = 0;

  for (;;)
    {
      ssize_t n = read_fingerprint_chunk (fd, buf, sizeof (buf), path, error);
      if (n < 0)
        {
          close (fd);
          return FALSE;
        }
      if (n == 0)
        break;
      for (ssize_t i = 0; i < n; i++)
        {
          guint8 b = buf[i];
          if (is_cf_whitespace (b))
            continue;

          k |= ((guint32) b) << shift;
          shift += 8;

          if (shift == 32)
            {
              k *= m;
              k ^= k >> r;
              k *= m;

              h *= m;
              h ^= k;

              k = 0;
              shift = 0;
            }
        }
    }

  close (fd);

  if (shift > 0)
    {
      h ^= k;
      h *= m;
    }

  h ^= h >> 13;
  h *= m;
  h ^= h >> 15;

  *out_fingerprint = h;
  return TRUE;
}
