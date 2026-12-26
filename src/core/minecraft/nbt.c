/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "nbt.h"
#include "util/fs.h"
#include <glib/gstdio.h>
#include <string.h>

#define NBT_MAX_DEPTH 512
#define NBT_MAX_FILE_BYTES (32 * 1024 * 1024)
#define NBT_MAX_DECOMPRESSED_BYTES (32 * 1024 * 1024)
#define NBT_MAX_TAGS 262144

typedef struct {
  const guint8 *data;
  gsize len;
  gsize pos;
  guint tag_count;
} NbtReader;

static gboolean
read_bytes (NbtReader *r, void *out, gsize n, GError **error)
{
  if (n > r->len - r->pos)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Unexpected end of NBT data");
      return FALSE;
    }
  if (n > 0)
    memcpy (out, r->data + r->pos, n);
  r->pos += n;
  return TRUE;
}

static gboolean
read_u8 (NbtReader *r, guint8 *out, GError **error)
{
  return read_bytes (r, out, 1, error);
}

static gboolean
read_u16_be (NbtReader *r, guint16 *out, GError **error)
{
  guint8 buf[2];
  if (!read_bytes (r, buf, 2, error))
    return FALSE;
  *out = ((guint16) buf[0] << 8) | (guint16) buf[1];
  return TRUE;
}

static gboolean
read_u32_be (NbtReader *r, guint32 *out, GError **error)
{
  guint8 buf[4];
  if (!read_bytes (r, buf, 4, error))
    return FALSE;
  *out = ((guint32) buf[0] << 24) | ((guint32) buf[1] << 16) |
         ((guint32) buf[2] << 8) | (guint32) buf[3];
  return TRUE;
}

static gboolean
read_u64_be (NbtReader *r, guint64 *out, GError **error)
{
  guint8 buf[8];
  if (!read_bytes (r, buf, 8, error))
    return FALSE;
  *out = ((guint64) buf[0] << 56) | ((guint64) buf[1] << 48) |
         ((guint64) buf[2] << 40) | ((guint64) buf[3] << 32) |
         ((guint64) buf[4] << 24) | ((guint64) buf[5] << 16) |
         ((guint64) buf[6] << 8) | (guint64) buf[7];
  return TRUE;
}

/* Convert Java Modified UTF-8 (MUTF-8) to standard UTF-8.
 * MUTF-8 encodes NUL as C0 80 and supplementary codepoints (U+10000..U+10FFFF)
 * as 6-byte CESU-8 surrogate pairs (ED A0..AF xx ED B0..BF xx). */
static char *
mutf8_to_utf8 (const guint8 *data, gsize len)
{
  GString *out = g_string_sized_new (len);
  gsize i = 0;

  while (i < len)
    {
      guint8 b0 = data[i];
      if (b0 == 0xC0 && i + 1 < len && data[i + 1] == 0x80)
        {
          /* Avoid embedded NUL in C strings by emitting replacement or stopping;
             standard C strings cannot hold NUL so preserve as U+FFFD if non-terminal. */
          g_string_append (out, "\xEF\xBF\xBD");
          i += 2;
          continue;
        }
      if (b0 == 0xED && i + 5 < len &&
          (data[i + 1] & 0xF0) == 0xA0 && (data[i + 2] & 0xC0) == 0x80 &&
          data[i + 3] == 0xED &&
          (data[i + 4] & 0xF0) == 0xB0 && (data[i + 5] & 0xC0) == 0x80)
        {
          gunichar hi = 0xD800u | (((gunichar) (data[i + 1] & 0x0Fu)) << 6) | (data[i + 2] & 0x3Fu);
          gunichar lo = 0xDC00u | (((gunichar) (data[i + 4] & 0x0Fu)) << 6) | (data[i + 5] & 0x3Fu);
          gunichar cp = 0x10000u + (((hi - 0xD800u) << 10) | (lo - 0xDC00u));
          g_string_append_unichar (out, cp);
          i += 6;
          continue;
        }
      g_string_append_c (out, (char) b0);
      i++;
    }

  return g_string_free (out, FALSE);
}

static char *
read_string (NbtReader *r, GError **error)
{
  guint16 len = 0;
  char *s = NULL;

  if (!read_u16_be (r, &len, error))
    return NULL;
  if (len > r->len - r->pos)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT string exceeds remaining data");
      return NULL;
    }
  s = mutf8_to_utf8 (r->data + r->pos, len);
  r->pos += len;
  return s;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_tag_new (NuvashaLauncherNbtType type, const char *name)
{
  NuvashaLauncherNbtTag *tag = g_new0 (NuvashaLauncherNbtTag, 1);
  tag->type = type;
  tag->name = g_strdup (name);
  if (type == NUVASHALAUNCHER_NBT_COMPOUND)
    tag->v_compound =
      g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_nbt_tag_free);
  else if (type == NUVASHALAUNCHER_NBT_LIST)
    tag->v_list.items =
      g_ptr_array_new_with_free_func ((GDestroyNotify) nuvashalauncher_nbt_tag_free);
  return tag;
}

void
nuvashalauncher_nbt_tag_free (NuvashaLauncherNbtTag *tag)
{
  if (tag == NULL)
    return;

  g_free (tag->name);
  switch (tag->type)
    {
    case NUVASHALAUNCHER_NBT_STRING:
      g_free (tag->v_string);
      break;
    case NUVASHALAUNCHER_NBT_BYTE_ARRAY:
      g_free (tag->v_byte_array.data);
      break;
    case NUVASHALAUNCHER_NBT_INT_ARRAY:
      g_free (tag->v_int_array.data);
      break;
    case NUVASHALAUNCHER_NBT_LONG_ARRAY:
      g_free (tag->v_long_array.data);
      break;
    case NUVASHALAUNCHER_NBT_LIST:
      g_clear_pointer (&tag->v_list.items, g_ptr_array_unref);
      break;
    case NUVASHALAUNCHER_NBT_COMPOUND:
      g_clear_pointer (&tag->v_compound, g_ptr_array_unref);
      break;
    default:
      break;
    }
  g_free (tag);
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_new_byte (const char *name, gint8 value)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_BYTE, name);
  t->v_byte = value;
  return t;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_new_int (const char *name, gint32 value)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_INT, name);
  t->v_int = value;
  return t;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_new_long (const char *name, gint64 value)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_LONG, name);
  t->v_long = value;
  return t;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_new_string (const char *name, const char *value)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_STRING, name);
  t->v_string = g_strdup (value != NULL ? value : "");
  return t;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_new_list (const char *name, NuvashaLauncherNbtType elem_type)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_LIST, name);
  t->v_list.elem_type = elem_type;
  return t;
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_compound_get (const NuvashaLauncherNbtTag *compound,
                                  const char *name)
{
  if (compound == NULL || compound->type != NUVASHALAUNCHER_NBT_COMPOUND ||
      compound->v_compound == NULL || name == NULL)
    return NULL;

  for (guint i = 0; i < compound->v_compound->len; i++)
    {
      NuvashaLauncherNbtTag *child = g_ptr_array_index (compound->v_compound, i);
      if (g_strcmp0 (child->name, name) == 0)
        return child;
    }
  return NULL;
}

void
nuvashalauncher_nbt_compound_set (NuvashaLauncherNbtTag *compound,
                                  NuvashaLauncherNbtTag *child)
{
  if (compound == NULL || compound->type != NUVASHALAUNCHER_NBT_COMPOUND ||
      child == NULL)
    return;

  if (child->name != NULL)
    {
      for (guint i = 0; i < compound->v_compound->len; i++)
        {
          NuvashaLauncherNbtTag *existing = g_ptr_array_index (compound->v_compound, i);
          if (g_strcmp0 (existing->name, child->name) == 0)
            {
              g_ptr_array_remove_index (compound->v_compound, i);
              break;
            }
        }
    }
  g_ptr_array_add (compound->v_compound, child);
}

const char *
nuvashalauncher_nbt_compound_get_string (const NuvashaLauncherNbtTag *compound,
                                         const char *name)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_compound_get (compound, name);
  return (t != NULL && t->type == NUVASHALAUNCHER_NBT_STRING) ? t->v_string : NULL;
}

gint8
nuvashalauncher_nbt_compound_get_byte (const NuvashaLauncherNbtTag *compound,
                                       const char *name, gint8 fallback)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_compound_get (compound, name);
  return (t != NULL && t->type == NUVASHALAUNCHER_NBT_BYTE) ? t->v_byte : fallback;
}

gint32
nuvashalauncher_nbt_compound_get_int (const NuvashaLauncherNbtTag *compound,
                                      const char *name, gint32 fallback)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_compound_get (compound, name);
  return (t != NULL && t->type == NUVASHALAUNCHER_NBT_INT) ? t->v_int : fallback;
}

gint64
nuvashalauncher_nbt_compound_get_long (const NuvashaLauncherNbtTag *compound,
                                       const char *name, gint64 fallback)
{
  NuvashaLauncherNbtTag *t = nuvashalauncher_nbt_compound_get (compound, name);
  return (t != NULL && t->type == NUVASHALAUNCHER_NBT_LONG) ? t->v_long : fallback;
}

static gboolean
read_payload (NbtReader *r, NuvashaLauncherNbtTag *tag, guint depth, GError **error)
{
  if (depth > NBT_MAX_DEPTH)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT nesting too deep");
      return FALSE;
    }

  if (++r->tag_count > NBT_MAX_TAGS)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT tag count exceeds limit");
      return FALSE;
    }

  switch (tag->type)
    {
    case NUVASHALAUNCHER_NBT_BYTE:
      {
        guint8 u = 0;
        if (!read_u8 (r, &u, error))
          return FALSE;
        tag->v_byte = (gint8) u;
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_SHORT:
      {
        guint16 u = 0;
        if (!read_u16_be (r, &u, error))
          return FALSE;
        tag->v_short = (gint16) u;
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_INT:
      {
        guint32 u = 0;
        if (!read_u32_be (r, &u, error))
          return FALSE;
        tag->v_int = (gint32) u;
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_LONG:
      {
        guint64 u = 0;
        if (!read_u64_be (r, &u, error))
          return FALSE;
        tag->v_long = (gint64) u;
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_FLOAT:
      {
        guint32 u = 0;
        if (!read_u32_be (r, &u, error))
          return FALSE;
        memcpy (&tag->v_float, &u, sizeof u);
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_DOUBLE:
      {
        guint64 u = 0;
        if (!read_u64_be (r, &u, error))
          return FALSE;
        memcpy (&tag->v_double, &u, sizeof u);
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_BYTE_ARRAY:
      {
        guint32 ulen = 0;
        if (!read_u32_be (r, &ulen, error))
          return FALSE;
        gint32 slen = (gint32) ulen;
        if (slen < 0 || (gsize) slen > r->len - r->pos)
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                 "Invalid NBT byte array length");
            return FALSE;
          }
        tag->v_byte_array.len = (gsize) slen;
        tag->v_byte_array.data = slen > 0 ? g_malloc ((gsize) slen) : NULL;
        return read_bytes (r, tag->v_byte_array.data, (gsize) slen, error);
      }
    case NUVASHALAUNCHER_NBT_STRING:
      tag->v_string = read_string (r, error);
      return tag->v_string != NULL;
    case NUVASHALAUNCHER_NBT_LIST:
      {
        guint8 elem_u = 0;
        guint32 ulen = 0;
        if (!read_u8 (r, &elem_u, error) || !read_u32_be (r, &ulen, error))
          return FALSE;
        gint32 slen = (gint32) ulen;
        if (slen < 0 || elem_u > NUVASHALAUNCHER_NBT_LONG_ARRAY)
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                 "Invalid NBT list header");
            return FALSE;
          }
        tag->v_list.elem_type = (NuvashaLauncherNbtType) elem_u;
        for (gint32 i = 0; i < slen; i++)
          {
            g_autoptr (NuvashaLauncherNbtTag) elem =
              nuvashalauncher_nbt_tag_new (tag->v_list.elem_type, NULL);
            if (!read_payload (r, elem, depth + 1, error))
              return FALSE;
            g_ptr_array_add (tag->v_list.items, g_steal_pointer (&elem));
          }
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_COMPOUND:
      while (TRUE)
        {
          guint8 child_type = 0;
          if (!read_u8 (r, &child_type, error))
            return FALSE;
          if (child_type == NUVASHALAUNCHER_NBT_END)
            return TRUE;
          if (child_type > NUVASHALAUNCHER_NBT_LONG_ARRAY)
            {
              g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                   "Unknown NBT tag type");
              return FALSE;
            }
          g_autofree char *child_name = read_string (r, error);
          if (child_name == NULL)
            return FALSE;
          g_autoptr (NuvashaLauncherNbtTag) child =
            nuvashalauncher_nbt_tag_new ((NuvashaLauncherNbtType) child_type, child_name);
          if (!read_payload (r, child, depth + 1, error))
            return FALSE;
          g_ptr_array_add (tag->v_compound, g_steal_pointer (&child));
        }
    case NUVASHALAUNCHER_NBT_INT_ARRAY:
      {
        guint32 ulen = 0;
        if (!read_u32_be (r, &ulen, error))
          return FALSE;
        gint32 slen = (gint32) ulen;
        if (slen < 0 || (gsize) slen > (r->len - r->pos) / sizeof (gint32))
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                 "Invalid NBT int array length");
            return FALSE;
          }
        tag->v_int_array.len = (gsize) slen;
        if (slen > 0)
          {
            gsize byte_len = (gsize) slen * sizeof (gint32);
            tag->v_int_array.data = g_new (gint32, (gsize) slen);
            memcpy (tag->v_int_array.data, r->data + r->pos, byte_len);
            r->pos += byte_len;
#if G_BYTE_ORDER != G_BIG_ENDIAN
            for (gsize i = 0; i < (gsize) slen; i++)
              {
                guint32 u = 0;
                memcpy (&u, &tag->v_int_array.data[i], sizeof u);
                u = GUINT32_FROM_BE (u);
                tag->v_int_array.data[i] = (gint32) u;
              }
#endif
          }
        else
          {
            tag->v_int_array.data = NULL;
          }
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_LONG_ARRAY:
      {
        guint32 ulen = 0;
        if (!read_u32_be (r, &ulen, error))
          return FALSE;
        gint32 slen = (gint32) ulen;
        if (slen < 0 || (gsize) slen > (r->len - r->pos) / sizeof (gint64))
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                 "Invalid NBT long array length");
            return FALSE;
          }
        tag->v_long_array.len = (gsize) slen;
        if (slen > 0)
          {
            gsize byte_len = (gsize) slen * sizeof (gint64);
            tag->v_long_array.data = g_new (gint64, (gsize) slen);
            memcpy (tag->v_long_array.data, r->data + r->pos, byte_len);
            r->pos += byte_len;
#if G_BYTE_ORDER != G_BIG_ENDIAN
            for (gsize i = 0; i < (gsize) slen; i++)
              {
                guint64 u = 0;
                memcpy (&u, &tag->v_long_array.data[i], sizeof u);
                u = GUINT64_FROM_BE (u);
                tag->v_long_array.data[i] = (gint64) u;
              }
#endif
          }
        else
          {
            tag->v_long_array.data = NULL;
          }
        return TRUE;
      }
    default:
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Unsupported NBT tag type");
      return FALSE;
    }
}

static GBytes *
convert_bytes_bounded (const guint8 *data, gsize len, GConverter *conv,
                       gsize max_output, GError **error)
{
  g_autoptr (GByteArray) out = g_byte_array_new ();
  guint8 buf[16384];
  gsize pos = 0;

  while (TRUE)
    {
      gsize bytes_read = 0;
      gsize bytes_written = 0;
      GConverterFlags flags = (pos >= len) ? G_CONVERTER_INPUT_AT_END : G_CONVERTER_NO_FLAGS;
      GConverterResult res = g_converter_convert (conv,
                                                  data + pos, len - pos,
                                                  buf, sizeof (buf),
                                                  flags,
                                                  &bytes_read, &bytes_written,
                                                  error);
      if (res == G_CONVERTER_ERROR)
        return NULL;

      if (bytes_written > 0)
        {
          if (max_output > 0 && bytes_written > max_output - out->len)
            {
              g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                   "Decompressed NBT exceeds size limit");
              return NULL;
            }
          g_byte_array_append (out, buf, (guint) bytes_written);
        }

      pos += bytes_read;

      if (res == G_CONVERTER_FINISHED)
        break;

      if (bytes_read == 0 && bytes_written == 0)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "Truncated or corrupt compressed NBT stream");
          return NULL;
        }
    }

  return g_byte_array_free_to_bytes (g_steal_pointer (&out));
}

static GBytes *
convert_bytes (const guint8 *data, gsize len, GConverter *conv, GError **error)
{
  return convert_bytes_bounded (data, len, conv, 0, error);
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_parse (const guint8 *data, gsize len, GError **error)
{
  g_autoptr (GBytes) decompressed = NULL;
  NbtReader r = { 0 };
  guint8 root_type = 0;

  if (data == NULL || len == 0)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Empty NBT data");
      return NULL;
    }

  if (len >= 2 && data[0] == 0x1f && data[1] == 0x8b)
    {
      g_autoptr (GZlibDecompressor) decomp =
        g_zlib_decompressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP);
      decompressed = convert_bytes_bounded (data, len, G_CONVERTER (decomp),
                                            NBT_MAX_DECOMPRESSED_BYTES, error);
      if (decompressed == NULL)
        return NULL;
      r.data = g_bytes_get_data (decompressed, &r.len);
    }
  else
    {
      r.data = data;
      r.len = len;
    }
  r.pos = 0;

  if (!read_u8 (&r, &root_type, error))
    return NULL;
  if (root_type != NUVASHALAUNCHER_NBT_COMPOUND)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT root must be a compound tag");
      return NULL;
    }

  g_autofree char *root_name = read_string (&r, error);
  if (root_name == NULL)
    return NULL;

  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, root_name);
  if (!read_payload (&r, root, 0, error))
    return NULL;

  return g_steal_pointer (&root);
}

NuvashaLauncherNbtTag *
nuvashalauncher_nbt_parse_file (const char *path, GError **error)
{
  g_autofree char *contents = NULL;
  gsize len = 0;

  if (!nuvashalauncher_fs_get_contents_within (path, NBT_MAX_FILE_BYTES,
                                               &contents, &len, error))
    return NULL;

  return nuvashalauncher_nbt_parse ((const guint8 *) contents, len, error);
}

static void
write_u8 (GByteArray *out, guint8 v)
{
  g_byte_array_append (out, &v, 1);
}

static void
write_u16_be (GByteArray *out, guint16 v)
{
  guint8 buf[2] = { (guint8) (v >> 8), (guint8) v };
  g_byte_array_append (out, buf, 2);
}

static void
write_u32_be (GByteArray *out, guint32 v)
{
  guint8 buf[4] = {
    (guint8) (v >> 24), (guint8) (v >> 16), (guint8) (v >> 8), (guint8) v
  };
  g_byte_array_append (out, buf, 4);
}

static void
write_u64_be (GByteArray *out, guint64 v)
{
  guint8 buf[8] = {
    (guint8) (v >> 56), (guint8) (v >> 48), (guint8) (v >> 40), (guint8) (v >> 32),
    (guint8) (v >> 24), (guint8) (v >> 16), (guint8) (v >> 8), (guint8) v
  };
  g_byte_array_append (out, buf, 8);
}

static gsize
string_payload_size (const char *s)
{
  const char *str = s != NULL ? s : "";
  return 2 + MIN (strlen (str), G_MAXUINT16);
}

static gsize
nbt_payload_size (const NuvashaLauncherNbtTag *tag)
{
  if (tag == NULL)
    return 0;

  switch (tag->type)
    {
    case NUVASHALAUNCHER_NBT_BYTE:
      return 1;
    case NUVASHALAUNCHER_NBT_SHORT:
      return 2;
    case NUVASHALAUNCHER_NBT_INT:
    case NUVASHALAUNCHER_NBT_FLOAT:
      return 4;
    case NUVASHALAUNCHER_NBT_LONG:
    case NUVASHALAUNCHER_NBT_DOUBLE:
      return 8;
    case NUVASHALAUNCHER_NBT_BYTE_ARRAY:
      return 4 + (tag->v_byte_array.data != NULL ? tag->v_byte_array.len : 0);
    case NUVASHALAUNCHER_NBT_STRING:
      return string_payload_size (tag->v_string);
    case NUVASHALAUNCHER_NBT_LIST:
      {
        gsize total = 5;
        guint count = tag->v_list.items != NULL ? tag->v_list.items->len : 0;
        for (guint i = 0; i < count; i++)
          total += nbt_payload_size (g_ptr_array_index (tag->v_list.items, i));
        return total;
      }
    case NUVASHALAUNCHER_NBT_COMPOUND:
      {
        gsize total = 1;
        if (tag->v_compound != NULL)
          {
            for (guint i = 0; i < tag->v_compound->len; i++)
              {
                const NuvashaLauncherNbtTag *child = g_ptr_array_index (tag->v_compound, i);
                total += 1 + string_payload_size (child->name) + nbt_payload_size (child);
              }
          }
        return total;
      }
    case NUVASHALAUNCHER_NBT_INT_ARRAY:
      return 4 + (tag->v_int_array.data != NULL ? tag->v_int_array.len * sizeof (guint32) : 0);
    case NUVASHALAUNCHER_NBT_LONG_ARRAY:
      return 4 + (tag->v_long_array.data != NULL ? tag->v_long_array.len * sizeof (guint64) : 0);
    default:
      return 0;
    }
}

static void
write_string (GByteArray *out, const char *s)
{
  const char *str = s != NULL ? s : "";
  g_autoptr (GByteArray) mutf8 = g_byte_array_new ();
  const char *p = str;

  while (*p != '\0')
    {
      gunichar cp = g_utf8_get_char_validated (p, -1);
      if (cp == (gunichar) -1 || cp == (gunichar) -2)
        {
          guint8 b = (guint8) *p++;
          if (mutf8->len + 1 > G_MAXUINT16)
            break;
          g_byte_array_append (mutf8, &b, 1);
          continue;
        }
      if (cp > 0xFFFFu)
        {
          /* Encode supplementary codepoint as 6-byte CESU-8 surrogate pair. */
          gunichar v = cp - 0x10000u;
          gunichar hi = 0xD800u | (v >> 10);
          gunichar lo = 0xDC00u | (v & 0x3FFu);
          guint8 seq[6] = {
            (guint8) (0xE0u | ((hi >> 12) & 0x0Fu)),
            (guint8) (0x80u | ((hi >> 6) & 0x3Fu)),
            (guint8) (0x80u | (hi & 0x3Fu)),
            (guint8) (0xE0u | ((lo >> 12) & 0x0Fu)),
            (guint8) (0x80u | ((lo >> 6) & 0x3Fu)),
            (guint8) (0x80u | (lo & 0x3Fu)),
          };
          if (mutf8->len + 6 > G_MAXUINT16)
            break;
          g_byte_array_append (mutf8, seq, 6);
        }
      else
        {
          const char *next = g_utf8_next_char (p);
          gsize clen = (gsize) (next - p);
          if (mutf8->len + clen > G_MAXUINT16)
            break;
          g_byte_array_append (mutf8, (const guint8 *) p, (guint) clen);
        }
      p = g_utf8_next_char (p);
    }

  write_u16_be (out, (guint16) mutf8->len);
  if (mutf8->len > 0)
    g_byte_array_append (out, mutf8->data, mutf8->len);
}

static void
write_payload (GByteArray *out, const NuvashaLauncherNbtTag *tag)
{
  switch (tag->type)
    {
    case NUVASHALAUNCHER_NBT_BYTE:
      write_u8 (out, (guint8) tag->v_byte);
      break;
    case NUVASHALAUNCHER_NBT_SHORT:
      write_u16_be (out, (guint16) tag->v_short);
      break;
    case NUVASHALAUNCHER_NBT_INT:
      write_u32_be (out, (guint32) tag->v_int);
      break;
    case NUVASHALAUNCHER_NBT_LONG:
      write_u64_be (out, (guint64) tag->v_long);
      break;
    case NUVASHALAUNCHER_NBT_FLOAT:
      {
        guint32 u = 0;
        memcpy (&u, &tag->v_float, sizeof u);
        write_u32_be (out, u);
        break;
      }
    case NUVASHALAUNCHER_NBT_DOUBLE:
      {
        guint64 u = 0;
        memcpy (&u, &tag->v_double, sizeof u);
        write_u64_be (out, u);
        break;
      }
    case NUVASHALAUNCHER_NBT_BYTE_ARRAY:
      {
        gsize count = tag->v_byte_array.data != NULL ? tag->v_byte_array.len : 0;
        write_u32_be (out, (guint32) count);
        if (count > 0)
          g_byte_array_append (out, tag->v_byte_array.data, (guint) count);
        break;
      }
    case NUVASHALAUNCHER_NBT_STRING:
      write_string (out, tag->v_string);
      break;
    case NUVASHALAUNCHER_NBT_LIST:
      {
        guint count = tag->v_list.items != NULL ? tag->v_list.items->len : 0;
        write_u8 (out, (guint8) tag->v_list.elem_type);
        write_u32_be (out, (guint32) count);
        for (guint i = 0; i < count; i++)
          write_payload (out, g_ptr_array_index (tag->v_list.items, i));
        break;
      }
    case NUVASHALAUNCHER_NBT_COMPOUND:
      if (tag->v_compound != NULL)
        {
          for (guint i = 0; i < tag->v_compound->len; i++)
            {
              const NuvashaLauncherNbtTag *child = g_ptr_array_index (tag->v_compound, i);
              write_u8 (out, (guint8) child->type);
              write_string (out, child->name);
              write_payload (out, child);
            }
        }
      write_u8 (out, NUVASHALAUNCHER_NBT_END);
      break;
    case NUVASHALAUNCHER_NBT_INT_ARRAY:
      {
        gsize count = tag->v_int_array.data != NULL ? tag->v_int_array.len : 0;
        if (count > 0 && count > (G_MAXUINT - out->len - 4) / sizeof (guint32))
          break;
        write_u32_be (out, (guint32) count);
        if (count > 0)
          {
            gsize old_len = out->len;
            gsize add_bytes = count * sizeof (guint32);
            g_byte_array_set_size (out, (guint) (old_len + add_bytes));
#if G_BYTE_ORDER == G_BIG_ENDIAN
            memcpy (out->data + old_len, tag->v_int_array.data, add_bytes);
#else
            {
              guint8 *dst = out->data + old_len;
              for (gsize i = 0; i < count; i++)
                {
                  guint32 be = GUINT32_TO_BE ((guint32) tag->v_int_array.data[i]);
                  memcpy (dst + i * sizeof be, &be, sizeof be);
                }
            }
#endif
          }
        break;
      }
    case NUVASHALAUNCHER_NBT_LONG_ARRAY:
      {
        gsize count = tag->v_long_array.data != NULL ? tag->v_long_array.len : 0;
        if (count > 0 && count > (G_MAXUINT - out->len - 4) / sizeof (guint64))
          break;
        write_u32_be (out, (guint32) count);
        if (count > 0)
          {
            gsize old_len = out->len;
            gsize add_bytes = count * sizeof (guint64);
            g_byte_array_set_size (out, (guint) (old_len + add_bytes));
#if G_BYTE_ORDER == G_BIG_ENDIAN
            memcpy (out->data + old_len, tag->v_long_array.data, add_bytes);
#else
            {
              guint8 *dst = out->data + old_len;
              for (gsize i = 0; i < count; i++)
                {
                  guint64 be = GUINT64_TO_BE ((guint64) tag->v_long_array.data[i]);
                  memcpy (dst + i * sizeof be, &be, sizeof be);
                }
            }
#endif
          }
        break;
      }
    default:
      break;
    }
}

static gboolean
nbt_validate_tag (const NuvashaLauncherNbtTag *tag, guint depth, GError **error)
{
  if (tag == NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT tree contains NULL tag");
      return FALSE;
    }
  if (depth > NBT_MAX_DEPTH)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "NBT nesting too deep");
      return FALSE;
    }

  switch (tag->type)
    {
    case NUVASHALAUNCHER_NBT_BYTE_ARRAY:
      if ((tag->v_byte_array.data != NULL ? tag->v_byte_array.len : 0) > G_MAXINT32)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "NBT byte array exceeds maximum 32-bit length");
          return FALSE;
        }
      return TRUE;
    case NUVASHALAUNCHER_NBT_INT_ARRAY:
      if ((tag->v_int_array.data != NULL ? tag->v_int_array.len : 0) > G_MAXINT32)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "NBT int array exceeds maximum 32-bit length");
          return FALSE;
        }
      return TRUE;
    case NUVASHALAUNCHER_NBT_LONG_ARRAY:
      if ((tag->v_long_array.data != NULL ? tag->v_long_array.len : 0) > G_MAXINT32)
        {
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "NBT long array exceeds maximum 32-bit length");
          return FALSE;
        }
      return TRUE;
    case NUVASHALAUNCHER_NBT_LIST:
      {
        guint count = tag->v_list.items != NULL ? tag->v_list.items->len : 0;
        if ((gsize) count > G_MAXINT32)
          {
            g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                 "NBT list exceeds maximum 32-bit length");
            return FALSE;
          }
        for (guint i = 0; i < count; i++)
          {
            const NuvashaLauncherNbtTag *elem = g_ptr_array_index (tag->v_list.items, i);
            if (elem == NULL || elem->type != tag->v_list.elem_type)
              {
                g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                     "NBT list contains element with mismatched tag type");
                return FALSE;
              }
            if (!nbt_validate_tag (elem, depth + 1, error))
              return FALSE;
          }
        return TRUE;
      }
    case NUVASHALAUNCHER_NBT_COMPOUND:
      if (tag->v_compound != NULL)
        {
          for (guint i = 0; i < tag->v_compound->len; i++)
            {
              const NuvashaLauncherNbtTag *child = g_ptr_array_index (tag->v_compound, i);
              if (!nbt_validate_tag (child, depth + 1, error))
                return FALSE;
            }
        }
      return TRUE;
    default:
      return TRUE;
    }
}

GBytes *
nuvashalauncher_nbt_serialize (const NuvashaLauncherNbtTag *root,
                               gboolean gzip,
                               GError **error)
{
  g_autoptr (GByteArray) buf = NULL;
  gsize total_size = 0;

  g_return_val_if_fail (root != NULL && root->type == NUVASHALAUNCHER_NBT_COMPOUND, NULL);

  if (!nbt_validate_tag (root, 0, error))
    return NULL;

  total_size = 1 + string_payload_size (root->name) + nbt_payload_size (root);
  buf = g_byte_array_sized_new ((guint) MIN (total_size, G_MAXUINT));

  write_u8 (buf, (guint8) root->type);
  write_string (buf, root->name);
  write_payload (buf, root);

  if (gzip)
    {
      g_autoptr (GZlibCompressor) comp =
        g_zlib_compressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP, -1);
      return convert_bytes (buf->data, buf->len, G_CONVERTER (comp), error);
    }

  return g_byte_array_free_to_bytes (g_steal_pointer (&buf));
}

gboolean
nuvashalauncher_nbt_write_file (const NuvashaLauncherNbtTag *root,
                                const char *path,
                                gboolean gzip,
                                GError **error)
{
  g_autoptr (GBytes) bytes = nuvashalauncher_nbt_serialize (root, gzip, error);
  gsize len = 0;
  const char *data = NULL;

  if (bytes == NULL)
    return FALSE;

  data = g_bytes_get_data (bytes, &len);
  return nuvashalauncher_fs_replace_contents (path, data, (gssize) len, 0644, error);
}
