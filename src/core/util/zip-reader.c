/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _POSIX_C_SOURCE 200809L

/* Random-access ZIP central-directory reader. */

#include "zip-reader-private.h"
#include "fs.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

G_DEFINE_QUARK (nuvashalauncher-zip-error-quark, nuvashalauncher_zip_error)

static void
init_crc32_table (guint32 table[256])
{
  for (guint32 i = 0; i < 256; i++)
    {
      guint32 crc = i;
      for (int bit = 0; bit < 8; bit++)
        {
          if ((crc & 1u) != 0)
            crc = (crc >> 1) ^ 0xedb88320u;
          else
            crc >>= 1;
        }
      table[i] = crc;
    }
}

guint32
nuvashalauncher_zip_crc32_ieee (const guint8 *data, gsize len)
{
  static guint32 table[256];
  static gsize initialized = 0;

  if (g_once_init_enter (&initialized))
    {
      init_crc32_table (table);
      g_once_init_leave (&initialized, 1);
    }

  guint32 crc = 0xffffffffu;
  for (gsize i = 0; i < len; i++)
    crc = table[(crc ^ data[i]) & 0xffu] ^ (crc >> 8);
  return crc ^ 0xffffffffu;
}

gboolean
nuvashalauncher_zip_pread_all (int fd, guint64 offset, void *buf, gsize len, GError **error)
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

void
nuvashalauncher_zip_entry_record_free (gpointer ptr)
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

  if (!nuvashalauncher_zip_pread_all (fd, tail_offset, tail, tail_len, error))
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
      if (nuvashalauncher_zip_pread_all (fd, eocd_abs - 20, loc, sizeof (loc), error) &&
          read_u32_le (loc) == ZIP_SIG_ZIP64_LOC)
        {
          guint32 loc_disk = read_u32_le (loc + 4);
          guint64 z64_offset = read_u64_le (loc + 8);
          guint32 total_disks = read_u32_le (loc + 16);

          if (loc_disk != 0 || total_disks > 1 ||
              eocd_abs < 76 || z64_offset > eocd_abs - 76)
            {
              g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                                   "invalid zip64 locator");
              return FALSE;
            }

          guint8 z64[56];
          if (!nuvashalauncher_zip_pread_all (fd, z64_offset, z64, sizeof (z64), error))
            return FALSE;
          if (read_u32_le (z64) != ZIP_SIG_ZIP64_EOCD ||
              read_u32_le (z64 + 16) != 0 ||
              read_u32_le (z64 + 20) != 0 ||
              read_u64_le (z64 + 24) != read_u64_le (z64 + 32))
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

static gboolean
parse_zip64_extra (const guint8 *extra, guint16 extra_len,
                   guint64 *uncomp_size, guint64 *comp_size,
                   guint64 *local_offset)
{
  gsize off = 0;
  gboolean need_uncomp = (*uncomp_size == 0xffffffffu);
  gboolean need_comp = (*comp_size == 0xffffffffu);
  gboolean need_off = (*local_offset == 0xffffffffu);

  while (off + 4 <= extra_len)
    {
      guint16 header_id = read_u16_le (extra + off);
      guint16 data_size = read_u16_le (extra + off + 2);
      off += 4;
      if (data_size > extra_len - off)
        return FALSE;
      if (header_id == 0x0001u)
        {
          gsize zoff = 0;
          if (need_uncomp)
            {
              if (zoff + 8 > data_size)
                return FALSE;
              *uncomp_size = read_u64_le (extra + off + zoff);
              zoff += 8;
            }
          if (need_comp)
            {
              if (zoff + 8 > data_size)
                return FALSE;
              *comp_size = read_u64_le (extra + off + zoff);
              zoff += 8;
            }
          if (need_off)
            {
              if (zoff + 8 > data_size)
                return FALSE;
              *local_offset = read_u64_le (extra + off + zoff);
            }
          return TRUE;
        }
      off += data_size;
    }

  return FALSE;
}

NuvashaLauncherZipReader *
nuvashalauncher_zip_reader_open (const char *path, guint64 max_entries, GError **error)
{
  struct stat st;
  int fd;

  g_return_val_if_fail (path != NULL, NULL);

  fd = open (path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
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
  if (cd_size > 0 && !nuvashalauncher_zip_pread_all (fd, cd_offset, cd, cd_size, error))
    {
      close (fd);
      return NULL;
    }

  GPtrArray *entries = g_ptr_array_new_full ((guint) entry_count,
                                             nuvashalauncher_zip_entry_record_free);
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

      if (entry->uncomp_size == 0xffffffffu ||
          entry->comp_size == 0xffffffffu ||
          entry->local_header_offset == 0xffffffffu)
        {
          if (extra_len == 0 ||
              !parse_zip64_extra (rec + 46 + name_len, extra_len,
                                  &entry->uncomp_size, &entry->comp_size,
                                  &entry->local_header_offset))
            {
              nuvashalauncher_zip_entry_record_free (entry);
              g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                                   "missing or truncated zip64 extra field");
              g_hash_table_unref (by_name);
              g_ptr_array_unref (entries);
              close (fd);
              return NULL;
            }
        }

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

gboolean
nuvashalauncher_zip_locate_entry_data (NuvashaLauncherZipReader *reader,
                                       const ZipEntryRecord     *entry,
                                       guint64                  *out_data_offset,
                                       GError                  **error)
{
  if (entry->local_header_offset > reader->file_size ||
      reader->file_size - entry->local_header_offset < 30)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "invalid zip local header offset");
      return FALSE;
    }

  guint8 lfh[30];
  if (!nuvashalauncher_zip_pread_all (reader->fd, entry->local_header_offset,
                                      lfh, sizeof (lfh), error))
    return FALSE;

  if (read_u32_le (lfh) != ZIP_SIG_LFH)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "invalid zip local file header");
      return FALSE;
    }

  guint16 lfh_method = read_u16_le (lfh + 8);
  guint16 lfh_name_len = read_u16_le (lfh + 26);
  guint16 lfh_extra_len = read_u16_le (lfh + 28);
  gsize expected_name_len = entry->name != NULL ? strlen (entry->name) : 0;

  if (lfh_method != entry->method || lfh_name_len != expected_name_len)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "zip local file header does not match central directory");
      return FALSE;
    }

  guint64 data_offset = entry->local_header_offset + 30ULL + lfh_name_len + lfh_extra_len;

  if (data_offset > reader->file_size ||
      entry->comp_size > reader->file_size - data_offset)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "truncated zip entry data");
      return FALSE;
    }

  if (lfh_name_len > 0)
    {
      g_autofree char *lfh_name = g_malloc (lfh_name_len);
      if (!nuvashalauncher_zip_pread_all (reader->fd, entry->local_header_offset + 30ULL,
                                          lfh_name, lfh_name_len, error))
        return FALSE;
      if (memcmp (lfh_name, entry->name, lfh_name_len) != 0)
        {
          g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                               "zip local file header name does not match central directory");
          return FALSE;
        }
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

gboolean
nuvashalauncher_zip_entry_path_is_safe (const ZipEntryRecord *entry)
{
  if (entry->name == NULL || *entry->name == '\0' || zip_entry_is_symlink (entry))
    return FALSE;

  if (zip_entry_is_directory (entry))
    {
      gsize len = strlen (entry->name);
      if (len == 1)
        return FALSE;
      g_autofree char *trimmed = g_strndup (entry->name, len - 1);
      return nuvashalauncher_fs_relative_path_is_safe (trimmed);
    }

  return nuvashalauncher_fs_relative_path_is_safe (entry->name);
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
  if (!nuvashalauncher_zip_locate_entry_data (reader, entry, &data_offset, error))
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
          !nuvashalauncher_zip_pread_all (reader->fd, data_offset, out->data, (gsize) entry->comp_size, error))
        {
          g_byte_array_unref (out);
          return NULL;
        }
      if (nuvashalauncher_zip_crc32_ieee (out->data, out->len) != entry->crc32)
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
      if (remaining > 0 && in_buffered < sizeof (in_buf))
        {
          gsize room = sizeof (in_buf) - in_buffered;
          gsize chunk = (gsize) MIN (remaining, (guint64) room);
          if (!nuvashalauncher_zip_pread_all (reader->fd, read_pos, in_buf + in_buffered, chunk, error))
            return NULL;
          read_pos += chunk;
          remaining -= chunk;
          in_buffered += chunk;
        }

      GConverterFlags conv_flags =
        (remaining == 0) ? G_CONVERTER_INPUT_AT_END : G_CONVERTER_NO_FLAGS;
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

  if (nuvashalauncher_zip_crc32_ieee (out->data, out->len) != entry->crc32)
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
