/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Random-access ZIP central-directory reader and raw-stream entry rewriter. */

#include "zip-reader.h"
#include "fs.h"
#include "modpack.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ZIP_SIG_LFH    0x04034b50u
#define ZIP_SIG_CDH    0x02014b50u
#define ZIP_SIG_EOCD   0x06054b50u
#define ZIP_SIG_ZIP64_EOCD 0x06064b50u
#define ZIP_SIG_ZIP64_LOC  0x07064b50u

#define ZIP_METHOD_STORE   0u
#define ZIP_METHOD_DEFLATE 8u

#define ZIP_FLAG_ENCRYPTED       0x0001u
#define ZIP_FLAG_DATA_DESCRIPTOR 0x0008u

#define ZIP_DEFAULT_MAX_ENTRIES  262144u
#define ZIP_MAX_CD_BYTES         (128ULL * 1024ULL * 1024ULL)
#define ZIP_COPY_BUFFER_SIZE     (64 * 1024)

G_DEFINE_QUARK (nuvashalauncher-zip-error-quark, nuvashalauncher_zip_error)

typedef struct
{
  char    *name;
  guint16  version_made_by;
  guint16  version_needed;
  guint16  flags;
  guint16  method;
  guint16  mod_time;
  guint16  mod_date;
  guint32  crc32;
  guint64  comp_size;
  guint64  uncomp_size;
  guint16  internal_attr;
  guint32  ext_attr;
  guint64  local_header_offset;
  guint64  out_offset;
} ZipEntryRecord;

struct _NuvashaLauncherZipReader
{
  int         fd;
  guint64     file_size;
  GPtrArray  *entries; /* ZipEntryRecord*, owned */
  GHashTable *by_name; /* name -> ZipEntryRecord* */
};

static inline guint16
read_u16_le (const guint8 *p)
{
  return (guint16) p[0] | ((guint16) p[1] << 8);
}

static inline guint32
read_u32_le (const guint8 *p)
{
  return (guint32) p[0]
       | ((guint32) p[1] << 8)
       | ((guint32) p[2] << 16)
       | ((guint32) p[3] << 24);
}

static inline guint64
read_u64_le (const guint8 *p)
{
  return (guint64) read_u32_le (p) | ((guint64) read_u32_le (p + 4) << 32);
}

static inline void
write_u16_le (guint8 *p, guint16 v)
{
  p[0] = (guint8) (v & 0xffu);
  p[1] = (guint8) ((v >> 8) & 0xffu);
}

static inline void
write_u32_le (guint8 *p, guint32 v)
{
  p[0] = (guint8) (v & 0xffu);
  p[1] = (guint8) ((v >> 8) & 0xffu);
  p[2] = (guint8) ((v >> 16) & 0xffu);
  p[3] = (guint8) ((v >> 24) & 0xffu);
}

static inline void
write_u64_le (guint8 *p, guint64 v)
{
  write_u32_le (p, (guint32) (v & 0xffffffffu));
  write_u32_le (p + 4, (guint32) ((v >> 32) & 0xffffffffu));
}

static guint32
crc32_ieee (const guint8 *data, gsize len)
{
  guint32 crc = 0xffffffffu;

  for (gsize i = 0; i < len; i++)
    {
      crc ^= data[i];
      for (int bit = 0; bit < 8; bit++)
        {
          if ((crc & 1u) != 0)
            crc = (crc >> 1) ^ 0xedb88320u;
          else
            crc >>= 1;
        }
    }
  return crc ^ 0xffffffffu;
}

static gboolean
pread_all (int fd, guint64 offset, void *buf, gsize len, GError **error)
{
  guint8 *out = buf;
  gsize done = 0;

  while (done < len)
    {
      ssize_t got = pread (fd, out + done, len - done, (off_t) (offset + done));
      if (got < 0)
        {
          if (errno == EINTR)
            continue;
          g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                       "cannot read archive: %s", g_strerror (errno));
          return FALSE;
        }
      if (got == 0)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "unexpected end of archive");
          return FALSE;
        }
      done += (gsize) got;
    }
  return TRUE;
}

static gboolean
write_all_fd (int fd, const void *buf, gsize len, GError **error)
{
  const guint8 *in = buf;
  gsize done = 0;

  while (done < len)
    {
      ssize_t put = write (fd, in + done, len - done);
      if (put < 0)
        {
          if (errno == EINTR)
            continue;
          g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                       "cannot write archive: %s", g_strerror (errno));
          return FALSE;
        }
      done += (gsize) put;
    }
  return TRUE;
}

static void
zip_entry_record_free (gpointer ptr)
{
  ZipEntryRecord *entry = ptr;

  if (entry == NULL)
    return;
  g_free (entry->name);
  g_free (entry);
}

static gboolean
find_central_directory (int fd, guint64 file_size, guint64 max_entries,
                        guint64 *out_cd_offset, guint64 *out_cd_size,
                        guint64 *out_entry_count, GError **error)
{
  if (file_size < 22)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "not a valid zip archive");
      return FALSE;
    }

  gsize tail_len = (gsize) MIN (file_size, (guint64) (65535u + 22u));
  guint64 tail_offset = file_size - tail_len;
  g_autofree guint8 *tail = g_malloc (tail_len);

  if (!pread_all (fd, tail_offset, tail, tail_len, error))
    return FALSE;

  gssize eocd_pos = -1;
  for (gssize pos = (gssize) tail_len - 22; pos >= 0; pos--)
    {
      if (read_u32_le (tail + pos) == ZIP_SIG_EOCD)
        {
          guint16 comment_len = read_u16_le (tail + pos + 20);
          if ((gsize) pos + 22 + comment_len == tail_len)
            {
              eocd_pos = pos;
              break;
            }
        }
    }

  if (eocd_pos < 0)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "missing zip end-of-central-directory record");
      return FALSE;
    }

  const guint8 *eocd = tail + eocd_pos;
  guint16 disk_num = read_u16_le (eocd + 4);
  guint16 cd_disk = read_u16_le (eocd + 6);
  guint16 entries_disk = read_u16_le (eocd + 8);
  guint16 entries_total16 = read_u16_le (eocd + 10);
  guint32 cd_size32 = read_u32_le (eocd + 12);
  guint32 cd_offset32 = read_u32_le (eocd + 16);

  if ((disk_num != 0 && disk_num != 0xffffu) ||
      (cd_disk != 0 && cd_disk != 0xffffu) ||
      entries_disk != entries_total16)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "multi-disk zip archives are not supported");
      return FALSE;
    }

  guint64 eocd_abs = tail_offset + (guint64) eocd_pos;
  guint64 entries_total = entries_total16;
  guint64 cd_size = cd_size32;
  guint64 cd_offset = cd_offset32;
  guint64 dir_limit = eocd_abs;

  if (eocd_abs >= 20)
    {
      guint8 loc[20];
      if (pread_all (fd, eocd_abs - 20, loc, sizeof (loc), error) &&
          read_u32_le (loc) == ZIP_SIG_ZIP64_LOC)
        {
          guint32 loc_disk = read_u32_le (loc + 4);
          guint64 z64_offset = read_u64_le (loc + 8);
          guint32 total_disks = read_u32_le (loc + 16);

          if (loc_disk == 0 && total_disks <= 1 &&
              eocd_abs >= 76 && z64_offset <= eocd_abs - 76)
            {
              guint8 z64[56];
              if (!pread_all (fd, z64_offset, z64, sizeof (z64), error))
                return FALSE;
              if (read_u32_le (z64) != ZIP_SIG_ZIP64_EOCD)
                {
                  g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                                       "invalid zip64 end-of-central-directory");
                  return FALSE;
                }
              entries_total = read_u64_le (z64 + 32);
              cd_size = read_u64_le (z64 + 40);
              cd_offset = read_u64_le (z64 + 48);
              dir_limit = z64_offset;
            }
        }
      else if (error != NULL && *error != NULL)
        return FALSE;
    }

  guint64 entry_cap = max_entries > 0 ? max_entries : ZIP_DEFAULT_MAX_ENTRIES;
  if (entries_total > entry_cap)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_TOO_LARGE,
                           "zip archive contains too many entries");
      return FALSE;
    }

  if (cd_size > ZIP_MAX_CD_BYTES || cd_offset > dir_limit ||
      cd_size > dir_limit - cd_offset)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "invalid zip central directory bounds");
      return FALSE;
    }

  *out_cd_offset = cd_offset;
  *out_cd_size = cd_size;
  *out_entry_count = entries_total;
  return TRUE;
}

static void
parse_zip64_extra (const guint8 *extra, guint16 extra_len,
                   guint64 *uncomp_size, guint64 *comp_size,
                   guint64 *local_offset)
{
  gsize off = 0;

  while (off + 4 <= extra_len)
    {
      guint16 header_id = read_u16_le (extra + off);
      guint16 data_size = read_u16_le (extra + off + 2);
      off += 4;
      if (data_size > extra_len - off)
        break;
      if (header_id == 0x0001u)
        {
          gsize zoff = 0;
          if (*uncomp_size == 0xffffffffu && zoff + 8 <= data_size)
            {
              *uncomp_size = read_u64_le (extra + off + zoff);
              zoff += 8;
            }
          if (*comp_size == 0xffffffffu && zoff + 8 <= data_size)
            {
              *comp_size = read_u64_le (extra + off + zoff);
              zoff += 8;
            }
          if (*local_offset == 0xffffffffu && zoff + 8 <= data_size)
            {
              *local_offset = read_u64_le (extra + off + zoff);
            }
          break;
        }
      off += data_size;
    }
}

NuvashaLauncherZipReader *
nuvashalauncher_zip_reader_open (const char *path, guint64 max_entries, GError **error)
{
  struct stat st;
  int fd;

  g_return_val_if_fail (path != NULL, NULL);

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                   "cannot open \"%s\": %s", path, g_strerror (saved_errno));
      return NULL;
    }

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode) || st.st_size < 0)
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                   "cannot stat archive \"%s\"", path);
      close (fd);
      return NULL;
    }

  guint64 file_size = (guint64) st.st_size;
  guint64 cd_offset = 0;
  guint64 cd_size = 0;
  guint64 entry_count = 0;

  if (!find_central_directory (fd, file_size, max_entries,
                               &cd_offset, &cd_size, &entry_count, error))
    {
      close (fd);
      return NULL;
    }

  g_autofree guint8 *cd = cd_size > 0 ? g_malloc (cd_size) : NULL;
  if (cd_size > 0 && !pread_all (fd, cd_offset, cd, cd_size, error))
    {
      close (fd);
      return NULL;
    }

  GPtrArray *entries = g_ptr_array_new_full ((guint) entry_count, zip_entry_record_free);
  GHashTable *by_name = g_hash_table_new (g_str_hash, g_str_equal);
  guint64 pos = 0;

  for (guint64 i = 0; i < entry_count; i++)
    {
      if (pos > cd_size || cd_size - pos < 46)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "truncated zip central directory");
          g_hash_table_unref (by_name);
          g_ptr_array_unref (entries);
          close (fd);
          return NULL;
        }

      const guint8 *rec = cd + pos;
      if (read_u32_le (rec) != ZIP_SIG_CDH)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "invalid zip central directory header");
          g_hash_table_unref (by_name);
          g_ptr_array_unref (entries);
          close (fd);
          return NULL;
        }

      guint16 name_len = read_u16_le (rec + 28);
      guint16 extra_len = read_u16_le (rec + 30);
      guint16 comment_len = read_u16_le (rec + 32);
      guint64 total_rec = 46ULL + name_len + extra_len + comment_len;

      if (total_rec > cd_size - pos)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "truncated zip central directory record");
          g_hash_table_unref (by_name);
          g_ptr_array_unref (entries);
          close (fd);
          return NULL;
        }

      if (name_len > 0 && memchr (rec + 46, '\0', name_len) != NULL)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "zip entry name contains a NUL byte");
          g_hash_table_unref (by_name);
          g_ptr_array_unref (entries);
          close (fd);
          return NULL;
        }

      ZipEntryRecord *entry = g_new0 (ZipEntryRecord, 1);
      entry->name = g_strndup ((const char *) (rec + 46), name_len);
      entry->version_made_by = read_u16_le (rec + 4);
      entry->version_needed = read_u16_le (rec + 6);
      entry->flags = read_u16_le (rec + 8);
      entry->method = read_u16_le (rec + 10);
      entry->mod_time = read_u16_le (rec + 12);
      entry->mod_date = read_u16_le (rec + 14);
      entry->crc32 = read_u32_le (rec + 16);
      entry->comp_size = read_u32_le (rec + 20);
      entry->uncomp_size = read_u32_le (rec + 24);
      entry->internal_attr = read_u16_le (rec + 36);
      entry->ext_attr = read_u32_le (rec + 38);
      entry->local_header_offset = read_u32_le (rec + 42);

      if (extra_len > 0 &&
          (entry->uncomp_size == 0xffffffffu ||
           entry->comp_size == 0xffffffffu ||
           entry->local_header_offset == 0xffffffffu))
        parse_zip64_extra (rec + 46 + name_len, extra_len,
                           &entry->uncomp_size, &entry->comp_size,
                           &entry->local_header_offset);

      g_ptr_array_add (entries, entry);
      if (!g_hash_table_contains (by_name, entry->name))
        g_hash_table_insert (by_name, entry->name, entry);

      pos += total_rec;
    }

  if (pos != cd_size)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "zip central directory size mismatch");
      g_hash_table_unref (by_name);
      g_ptr_array_unref (entries);
      close (fd);
      return NULL;
    }

  NuvashaLauncherZipReader *reader = g_new0 (NuvashaLauncherZipReader, 1);
  reader->fd = fd;
  reader->file_size = file_size;
  reader->entries = entries;
  reader->by_name = by_name;
  return reader;
}

void
nuvashalauncher_zip_reader_free (NuvashaLauncherZipReader *reader)
{
  if (reader == NULL)
    return;

  if (reader->fd >= 0)
    close (reader->fd);
  g_clear_pointer (&reader->by_name, g_hash_table_unref);
  g_clear_pointer (&reader->entries, g_ptr_array_unref);
  g_free (reader);
}

gboolean
nuvashalauncher_zip_reader_has_entry (NuvashaLauncherZipReader *reader,
                                      const char               *name)
{
  g_return_val_if_fail (reader != NULL, FALSE);
  g_return_val_if_fail (name != NULL, FALSE);

  return g_hash_table_contains (reader->by_name, name);
}

static gboolean
locate_entry_data (NuvashaLauncherZipReader *reader, const ZipEntryRecord *entry,
                   guint64 *out_data_offset, GError **error)
{
  if (entry->local_header_offset > reader->file_size ||
      reader->file_size - entry->local_header_offset < 30)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "invalid zip local header offset");
      return FALSE;
    }

  guint8 lfh[30];
  if (!pread_all (reader->fd, entry->local_header_offset, lfh, sizeof (lfh), error))
    return FALSE;

  if (read_u32_le (lfh) != ZIP_SIG_LFH)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "invalid zip local file header");
      return FALSE;
    }

  guint16 lfh_name_len = read_u16_le (lfh + 26);
  guint16 lfh_extra_len = read_u16_le (lfh + 28);
  guint64 data_offset = entry->local_header_offset + 30ULL + lfh_name_len + lfh_extra_len;

  if (data_offset > reader->file_size ||
      entry->comp_size > reader->file_size - data_offset)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "truncated zip entry data");
      return FALSE;
    }

  *out_data_offset = data_offset;
  return TRUE;
}

static gboolean
zip_entry_is_symlink (const ZipEntryRecord *entry)
{
  guint32 unix_mode = entry->ext_attr >> 16;

  return unix_mode != 0 && S_ISLNK ((mode_t) unix_mode);
}

static gboolean
zip_entry_is_directory (const ZipEntryRecord *entry)
{
  gsize len = entry->name != NULL ? strlen (entry->name) : 0;

  return len > 0 && entry->name[len - 1] == '/' &&
         entry->comp_size == 0 && entry->uncomp_size == 0;
}

static gboolean
zip_entry_path_is_safe (const ZipEntryRecord *entry)
{
  if (entry->name == NULL || *entry->name == '\0' || zip_entry_is_symlink (entry))
    return FALSE;

  if (zip_entry_is_directory (entry))
    {
      gsize len = strlen (entry->name);
      if (len == 1)
        return FALSE;
      g_autofree char *trimmed = g_strndup (entry->name, len - 1);
      return nuvashalauncher_modpack_path_is_safe (trimmed);
    }

  return nuvashalauncher_modpack_path_is_safe (entry->name);
}

GByteArray *
nuvashalauncher_zip_reader_read_entry (NuvashaLauncherZipReader *reader,
                                       const char               *name,
                                       guint64                   max_size,
                                       GError                  **error)
{
  g_return_val_if_fail (reader != NULL, NULL);
  g_return_val_if_fail (name != NULL, NULL);

  const ZipEntryRecord *entry = g_hash_table_lookup (reader->by_name, name);
  if (entry == NULL)
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_NOT_FOUND,
                   "archive has no \"%s\"", name);
      return NULL;
    }

  if (zip_entry_is_symlink (entry) || zip_entry_is_directory (entry))
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                   "\"%s\" is not a regular archive file", name);
      return NULL;
    }

  if ((entry->flags & ZIP_FLAG_ENCRYPTED) != 0)
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_UNSUPPORTED_METHOD,
                   "archive entry \"%s\" is encrypted", name);
      return NULL;
    }

  if (entry->uncomp_size > max_size)
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_TOO_LARGE,
                   "\"%s\" exceeds the permitted size", name);
      return NULL;
    }

  guint64 data_offset = 0;
  if (!locate_entry_data (reader, entry, &data_offset, error))
    return NULL;

  if (max_size > G_MAXUINT32)
    max_size = G_MAXUINT32;

  if (entry->method == ZIP_METHOD_STORE)
    {
      if (entry->comp_size != entry->uncomp_size || entry->comp_size > max_size)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "stored zip entry size mismatch");
          return NULL;
        }
      GByteArray *out = g_byte_array_sized_new ((guint) entry->comp_size);
      g_byte_array_set_size (out, (guint) entry->comp_size);
      if (entry->comp_size > 0 &&
          !pread_all (reader->fd, data_offset, out->data, (gsize) entry->comp_size, error))
        {
          g_byte_array_unref (out);
          return NULL;
        }
      if (crc32_ieee (out->data, out->len) != entry->crc32)
        {
          g_byte_array_unref (out);
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "stored zip entry CRC-32 mismatch");
          return NULL;
        }
      return out;
    }

  if (entry->method != ZIP_METHOD_DEFLATE)
    {
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_UNSUPPORTED_METHOD,
                   "unsupported compression method %u for \"%s\"", entry->method, name);
      return NULL;
    }

  g_autoptr (GZlibDecompressor) decomp =
    g_zlib_decompressor_new (G_ZLIB_COMPRESSOR_FORMAT_RAW);
  g_autoptr (GByteArray) out = g_byte_array_sized_new (
    (guint) MIN (MAX (entry->uncomp_size, (guint64) 256), (guint64) ZIP_COPY_BUFFER_SIZE));
  guint8 in_buf[ZIP_COPY_BUFFER_SIZE];
  guint8 out_buf[ZIP_COPY_BUFFER_SIZE];
  guint64 remaining = entry->comp_size;
  guint64 read_pos = data_offset;
  gsize in_buffered = 0;
  gboolean finished = FALSE;

  while (!finished)
    {
      if (in_buffered == 0 && remaining > 0)
        {
          gsize chunk = (gsize) MIN (remaining, (guint64) sizeof (in_buf));
          if (!pread_all (reader->fd, read_pos, in_buf, chunk, error))
            return NULL;
          read_pos += chunk;
          remaining -= chunk;
          in_buffered = chunk;
        }

      GConverterFlags conv_flags =
        (remaining == 0 && in_buffered == 0) ? G_CONVERTER_INPUT_AT_END : G_CONVERTER_NO_FLAGS;
      gsize bytes_read = 0;
      gsize bytes_written = 0;
      g_autoptr (GError) conv_error = NULL;
      GConverterResult res = g_converter_convert (G_CONVERTER (decomp),
                                                  in_buf, in_buffered,
                                                  out_buf, sizeof (out_buf),
                                                  conv_flags,
                                                  &bytes_read, &bytes_written,
                                                  &conv_error);

      if (bytes_written > 0)
        {
          if ((guint64) bytes_written > max_size - (guint64) out->len)
            {
              g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_TOO_LARGE,
                           "\"%s\" exceeds the permitted size", name);
              return NULL;
            }
          g_byte_array_append (out, out_buf, (guint) bytes_written);
        }

      if (bytes_read > 0 && bytes_read < in_buffered)
        memmove (in_buf, in_buf + bytes_read, in_buffered - bytes_read);
      in_buffered -= bytes_read;

      if (res == G_CONVERTER_FINISHED)
        {
          finished = TRUE;
          break;
        }

      if (res == G_CONVERTER_ERROR)
        {
          if (g_error_matches (conv_error, G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT) &&
              remaining > 0)
            continue;
          g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                       "cannot decompress \"%s\": %s",
                       name, conv_error != NULL ? conv_error->message : "corrupt stream");
          return NULL;
        }

      if (bytes_read == 0 && bytes_written == 0 &&
          (in_buffered > 0 || remaining == 0))
        break;
    }

  if (!finished || (guint64) out->len != entry->uncomp_size)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "decompressed size mismatch in zip entry");
      return NULL;
    }

  if (crc32_ieee (out->data, out->len) != entry->crc32)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "decompressed zip entry CRC-32 mismatch");
      return NULL;
    }

  return g_steal_pointer (&out);
}

GBytes *
nuvashalauncher_zip_reader_read_entry_bytes (NuvashaLauncherZipReader *reader,
                                             const char               *name,
                                             guint64                   max_size,
                                             GError                  **error)
{
  GByteArray *arr = nuvashalauncher_zip_reader_read_entry (reader, name, max_size, error);

  if (arr == NULL)
    return NULL;
  return g_byte_array_free_to_bytes (arr);
}

static gboolean
write_local_header_and_raw_copy (int in_fd, int out_fd, const ZipEntryRecord *entry,
                                 guint64 data_offset, GError **error)
{
  gsize name_len = strlen (entry->name);
  if (name_len > G_MAXUINT16)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "archive entry name too long");
      return FALSE;
    }

  gboolean needs_zip64 = entry->comp_size >= 0xffffffffu || entry->uncomp_size >= 0xffffffffu;
  guint16 extra_len = needs_zip64 ? 20u : 0u;
  guint8 lfh[30];

  write_u32_le (lfh, ZIP_SIG_LFH);
  write_u16_le (lfh + 4, needs_zip64 ? 45u : MAX (entry->version_needed, (guint16) 20u));
  write_u16_le (lfh + 6, (guint16) (entry->flags & ~ZIP_FLAG_DATA_DESCRIPTOR));
  write_u16_le (lfh + 8, entry->method);
  write_u16_le (lfh + 10, entry->mod_time);
  write_u16_le (lfh + 12, entry->mod_date);
  write_u32_le (lfh + 14, entry->crc32);
  write_u32_le (lfh + 18, needs_zip64 ? 0xffffffffu : (guint32) entry->comp_size);
  write_u32_le (lfh + 22, needs_zip64 ? 0xffffffffu : (guint32) entry->uncomp_size);
  write_u16_le (lfh + 26, (guint16) name_len);
  write_u16_le (lfh + 28, extra_len);

  if (!write_all_fd (out_fd, lfh, sizeof (lfh), error) ||
      !write_all_fd (out_fd, entry->name, name_len, error))
    return FALSE;

  if (needs_zip64)
    {
      guint8 z64[20];
      write_u16_le (z64, 0x0001u);
      write_u16_le (z64 + 2, 16u);
      write_u64_le (z64 + 4, entry->uncomp_size);
      write_u64_le (z64 + 12, entry->comp_size);
      if (!write_all_fd (out_fd, z64, sizeof (z64), error))
        return FALSE;
    }

  guint8 buf[ZIP_COPY_BUFFER_SIZE];
  guint64 remaining = entry->comp_size;
  guint64 pos = data_offset;
  while (remaining > 0)
    {
      gsize chunk = (gsize) MIN (remaining, (guint64) sizeof (buf));
      if (!pread_all (in_fd, pos, buf, chunk, error) ||
          !write_all_fd (out_fd, buf, chunk, error))
        return FALSE;
      pos += chunk;
      remaining -= chunk;
    }

  return TRUE;
}

static gboolean
write_stored_entry (int out_fd, ZipEntryRecord *meta,
                    const guint8 *data, gsize length, GError **error)
{
  gsize name_len = strlen (meta->name);
  if (name_len > G_MAXUINT16 || length > G_MAXUINT32)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "replacement zip entry too large");
      return FALSE;
    }

  meta->crc32 = crc32_ieee (data, length);
  meta->comp_size = (guint64) length;
  meta->uncomp_size = (guint64) length;
  meta->method = ZIP_METHOD_STORE;
  meta->flags = 0;

  guint8 lfh[30];
  write_u32_le (lfh, ZIP_SIG_LFH);
  write_u16_le (lfh + 4, 20u);
  write_u16_le (lfh + 6, 0u);
  write_u16_le (lfh + 8, ZIP_METHOD_STORE);
  write_u16_le (lfh + 10, meta->mod_time);
  write_u16_le (lfh + 12, meta->mod_date);
  write_u32_le (lfh + 14, meta->crc32);
  write_u32_le (lfh + 18, (guint32) length);
  write_u32_le (lfh + 22, (guint32) length);
  write_u16_le (lfh + 26, (guint16) name_len);
  write_u16_le (lfh + 28, 0u);

  if (!write_all_fd (out_fd, lfh, sizeof (lfh), error) ||
      !write_all_fd (out_fd, meta->name, name_len, error))
    return FALSE;

  if (length > 0 && !write_all_fd (out_fd, data, length, error))
    return FALSE;

  return TRUE;
}

static gboolean
write_central_directory_and_eocd (int out_fd, GPtrArray *entries,
                                  guint64 cd_offset, GError **error)
{
  guint64 cd_size = 0;

  for (guint i = 0; i < entries->len; i++)
    {
      const ZipEntryRecord *entry = g_ptr_array_index (entries, i);
      gsize name_len = strlen (entry->name);
      guint8 z64_extra[28];
      guint16 extra_len = 0;
      gboolean need_uncomp = entry->uncomp_size >= 0xffffffffu;
      gboolean need_comp = entry->comp_size >= 0xffffffffu;
      gboolean need_off = entry->out_offset >= 0xffffffffu;

      if (need_uncomp || need_comp || need_off)
        {
          guint16 zoff = 4;
          if (need_uncomp)
            {
              write_u64_le (z64_extra + zoff, entry->uncomp_size);
              zoff += 8;
            }
          if (need_comp)
            {
              write_u64_le (z64_extra + zoff, entry->comp_size);
              zoff += 8;
            }
          if (need_off)
            {
              write_u64_le (z64_extra + zoff, entry->out_offset);
              zoff += 8;
            }
          write_u16_le (z64_extra, 0x0001u);
          write_u16_le (z64_extra + 2, (guint16) (zoff - 4u));
          extra_len = zoff;
        }

      guint8 cdh[46];
      write_u32_le (cdh, ZIP_SIG_CDH);
      write_u16_le (cdh + 4, entry->version_made_by != 0 ? entry->version_made_by : 20u);
      write_u16_le (cdh + 6, extra_len > 0 ? 45u : MAX (entry->version_needed, (guint16) 20u));
      write_u16_le (cdh + 8, (guint16) (entry->flags & ~ZIP_FLAG_DATA_DESCRIPTOR));
      write_u16_le (cdh + 10, entry->method);
      write_u16_le (cdh + 12, entry->mod_time);
      write_u16_le (cdh + 14, entry->mod_date);
      write_u32_le (cdh + 16, entry->crc32);
      write_u32_le (cdh + 20, need_comp ? 0xffffffffu : (guint32) entry->comp_size);
      write_u32_le (cdh + 24, need_uncomp ? 0xffffffffu : (guint32) entry->uncomp_size);
      write_u16_le (cdh + 28, (guint16) name_len);
      write_u16_le (cdh + 30, extra_len);
      write_u16_le (cdh + 32, 0u);
      write_u16_le (cdh + 34, 0u);
      write_u16_le (cdh + 36, entry->internal_attr);
      write_u32_le (cdh + 38, entry->ext_attr);
      write_u32_le (cdh + 42, need_off ? 0xffffffffu : (guint32) entry->out_offset);

      if (!write_all_fd (out_fd, cdh, sizeof (cdh), error) ||
          !write_all_fd (out_fd, entry->name, name_len, error))
        return FALSE;
      if (extra_len > 0 && !write_all_fd (out_fd, z64_extra, extra_len, error))
        return FALSE;

      cd_size += 46ULL + name_len + extra_len;
    }

  guint64 count = entries->len;
  if (count >= 0xffffu || cd_size >= 0xffffffffu || cd_offset >= 0xffffffffu)
    {
      guint64 z64_offset = cd_offset + cd_size;
      guint8 z64[56];
      write_u32_le (z64, ZIP_SIG_ZIP64_EOCD);
      write_u64_le (z64 + 4, 44u);
      write_u16_le (z64 + 12, 45u);
      write_u16_le (z64 + 14, 45u);
      write_u32_le (z64 + 16, 0u);
      write_u32_le (z64 + 20, 0u);
      write_u64_le (z64 + 24, count);
      write_u64_le (z64 + 32, count);
      write_u64_le (z64 + 40, cd_size);
      write_u64_le (z64 + 48, cd_offset);
      if (!write_all_fd (out_fd, z64, sizeof (z64), error))
        return FALSE;

      guint8 loc[20];
      write_u32_le (loc, ZIP_SIG_ZIP64_LOC);
      write_u32_le (loc + 4, 0u);
      write_u64_le (loc + 8, z64_offset);
      write_u32_le (loc + 16, 1u);
      if (!write_all_fd (out_fd, loc, sizeof (loc), error))
        return FALSE;
    }

  guint8 eocd[22];
  write_u32_le (eocd, ZIP_SIG_EOCD);
  write_u16_le (eocd + 4, 0u);
  write_u16_le (eocd + 6, 0u);
  write_u16_le (eocd + 8, count >= 0xffffu ? 0xffffu : (guint16) count);
  write_u16_le (eocd + 10, count >= 0xffffu ? 0xffffu : (guint16) count);
  write_u32_le (eocd + 12, cd_size >= 0xffffffffu ? 0xffffffffu : (guint32) cd_size);
  write_u32_le (eocd + 16, cd_offset >= 0xffffffffu ? 0xffffffffu : (guint32) cd_offset);
  write_u16_le (eocd + 20, 0u);
  return write_all_fd (out_fd, eocd, sizeof (eocd), error);
}

gboolean
nuvashalauncher_zip_transform_entry (const char                     *path,
                                     const char                     *entry_name,
                                     guint64                         max_existing_size,
                                     guint64                         max_entries,
                                     NuvashaLauncherZipTransformFunc transform,
                                     gpointer                        user_data,
                                     GError                        **error)
{
  g_return_val_if_fail (path != NULL, FALSE);
  g_return_val_if_fail (entry_name != NULL, FALSE);
  g_return_val_if_fail (nuvashalauncher_modpack_path_is_safe (entry_name), FALSE);
  g_return_val_if_fail (transform != NULL, FALSE);

  g_autoptr (NuvashaLauncherZipReader) reader =
    nuvashalauncher_zip_reader_open (path, max_entries, error);
  if (reader == NULL)
    return FALSE;

  g_autoptr (GBytes) existing = NULL;
  if (nuvashalauncher_zip_reader_has_entry (reader, entry_name))
    {
      existing = nuvashalauncher_zip_reader_read_entry_bytes (reader, entry_name,
                                                              max_existing_size, error);
      if (existing == NULL)
        return FALSE;
    }

  g_autoptr (GBytes) replacement = transform (existing, user_data, error);
  if (replacement == NULL)
    return FALSE;

  gsize repl_len = 0;
  const guint8 *repl_data = g_bytes_get_data (replacement, &repl_len);

  for (guint i = 0; i < reader->entries->len; i++)
    {
      const ZipEntryRecord *entry = g_ptr_array_index (reader->entries, i);
      if (!zip_entry_path_is_safe (entry))
        {
          g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                       "archive contains unsafe entry \"%s\"",
                       entry->name != NULL ? entry->name : "");
          return FALSE;
        }
    }

  g_autofree char *directory = g_path_get_dirname (path);
  g_autofree char *temporary = NULL;
  int tmp_fd = nuvashalauncher_fs_open_temporary_file (
    directory, ".nuvashalauncher-new-XXXXXX", &temporary, error);
  if (tmp_fd < 0)
    return FALSE;

  guint64 out_pos = 0;
  gboolean replaced = FALSE;
  ZipEntryRecord *appended = NULL;

  for (guint i = 0; i < reader->entries->len; i++)
    {
      ZipEntryRecord *entry = g_ptr_array_index (reader->entries, i);
      entry->out_offset = out_pos;

      if (g_str_equal (entry->name, entry_name))
        {
          if (!replaced)
            {
              if (!write_stored_entry (tmp_fd, entry, repl_data, repl_len, error))
                goto fail_tmp;
              out_pos += 30ULL + strlen (entry->name) + entry->comp_size;
              replaced = TRUE;
            }
          else
            {
              g_ptr_array_remove_index (reader->entries, i);
              i--;
            }
          continue;
        }

      guint64 data_offset = 0;
      if (!locate_entry_data (reader, entry, &data_offset, error) ||
          !write_local_header_and_raw_copy (reader->fd, tmp_fd, entry, data_offset, error))
        goto fail_tmp;

      gboolean z64_lfh = entry->comp_size >= 0xffffffffu || entry->uncomp_size >= 0xffffffffu;
      out_pos += 30ULL + strlen (entry->name) + (z64_lfh ? 20ULL : 0ULL) + entry->comp_size;
    }

  if (!replaced)
    {
      appended = g_new0 (ZipEntryRecord, 1);
      appended->name = g_strdup (entry_name);
      appended->version_made_by = 20u;
      appended->version_needed = 20u;
      appended->ext_attr = ((guint32) (S_IFREG | 0644)) << 16;
      appended->out_offset = out_pos;
      if (!write_stored_entry (tmp_fd, appended, repl_data, repl_len, error))
        goto fail_tmp;
      out_pos += 30ULL + strlen (appended->name) + appended->comp_size;
      g_ptr_array_add (reader->entries, g_steal_pointer (&appended));
    }

  if (!write_central_directory_and_eocd (tmp_fd, reader->entries, out_pos, error))
    goto fail_tmp;

  if (close (tmp_fd) != 0)
    {
      tmp_fd = -1;
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                   "cannot finish writing \"%s\": %s", temporary, g_strerror (errno));
      nuvashalauncher_fs_unlink (temporary, NULL);
      return FALSE;
    }
  tmp_fd = -1;

  g_clear_pointer (&reader, nuvashalauncher_zip_reader_free);
  if (!nuvashalauncher_fs_rename (temporary, path, error))
    {
      nuvashalauncher_fs_unlink (temporary, NULL);
      return FALSE;
    }

  return TRUE;

fail_tmp:
  if (appended != NULL)
    zip_entry_record_free (appended);
  if (tmp_fd >= 0)
    close (tmp_fd);
  if (temporary != NULL)
    nuvashalauncher_fs_unlink (temporary, NULL);
  return FALSE;
}
