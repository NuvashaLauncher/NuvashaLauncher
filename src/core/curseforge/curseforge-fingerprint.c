/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* CurseForge Murmur2 (32-bit, seed 1) fingerprinting with whitespace stripping
 * (bytes 9, 10, 13, 32 ignored), matching CurseForge's official algorithm. */

#include "curseforge.h"

#include <string.h>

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

gboolean
nuvashalauncher_curseforge_fingerprint_file (const char *path,
                                             guint32    *out_fingerprint,
                                             GError    **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  g_return_val_if_fail (out_fingerprint != NULL, FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  g_autofree char *contents = NULL;
  gsize length = 0;
  if (!g_file_get_contents (path, &contents, &length, error))
    return FALSE;

  *out_fingerprint =
    nuvashalauncher_curseforge_fingerprint_bytes ((const guint8 *) contents, length);
  return TRUE;
}
