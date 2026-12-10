/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#define _XOPEN_SOURCE 700

/* Raw-stream ZIP entry rewriter: copies untouched entries directly without
 * recompressing and writes replacement entries with updated central directory
 * and ZIP64 headers. */

#include "zip-reader-private.h"
#include "fs.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
      if (!nuvashalauncher_zip_pread_all (in_fd, pos, buf, chunk, error) ||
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
  if (name_len > G_MAXUINT16 || length >= 0xffffffffu)
    {
      g_set_error_literal (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                           "replacement zip entry too large");
      return FALSE;
    }

  gboolean has_non_ascii = FALSE;
  for (gsize i = 0; i < name_len; i++)
    {
      if ((guchar) meta->name[i] >= 0x80u)
        {
          has_non_ascii = TRUE;
          break;
        }
    }

  meta->crc32 = nuvashalauncher_zip_crc32_ieee (data, length);
  meta->comp_size = (guint64) length;
  meta->uncomp_size = (guint64) length;
  meta->method = ZIP_METHOD_STORE;
  meta->flags = has_non_ascii ? 0x0800u : 0u;

  guint8 lfh[30];
  write_u32_le (lfh, ZIP_SIG_LFH);
  write_u16_le (lfh + 4, 20u);
  write_u16_le (lfh + 6, meta->flags);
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
  g_return_val_if_fail (nuvashalauncher_fs_relative_path_is_safe (entry_name), FALSE);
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
      if (!nuvashalauncher_zip_entry_path_is_safe (entry))
        {
          g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_INVALID,
                       "archive contains unsafe entry \"%s\"",
                       entry->name != NULL ? entry->name : "");
          return FALSE;
        }
    }

  struct stat orig_st;
  mode_t orig_mode = 0644;
  if (fstat (reader->fd, &orig_st) == 0)
    orig_mode = orig_st.st_mode & 0777;

  g_autofree char *directory = g_path_get_dirname (path);
  g_autofree char *base_name = g_path_get_basename (path);
  g_autofree char *tmp_name = NULL;
  g_autofree char *temporary = NULL;
  int parent_fd = -1;
  int tmp_fd = nuvashalauncher_fs_open_temporary_file_nofollow (
    directory, &tmp_name, &temporary, &parent_fd, error);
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
      if (!nuvashalauncher_zip_locate_entry_data (reader, entry, &data_offset, error) ||
          !write_local_header_and_raw_copy (reader->fd, tmp_fd, entry, data_offset, error))
        goto fail_tmp;

      gboolean z64_lfh = entry->comp_size >= 0xffffffffu || entry->uncomp_size >= 0xffffffffu;
      out_pos += 30ULL + strlen (entry->name) + (z64_lfh ? 20ULL : 0ULL) + entry->comp_size;
    }

  if (!replaced)
    {
      appended = g_new0 (ZipEntryRecord, 1);
      appended->name = g_strdup (entry_name);
      appended->version_made_by = (3u << 8) | 20u;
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

  (void) fchmod (tmp_fd, orig_mode);
  if (fsync (tmp_fd) != 0)
    {
      int saved_errno = errno;
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                   "cannot sync \"%s\": %s", temporary, g_strerror (saved_errno));
      goto fail_tmp;
    }

  if (close (tmp_fd) != 0)
    {
      int saved_errno = errno;
      tmp_fd = -1;
      g_set_error (error, NUVASHALAUNCHER_ZIP_ERROR, NUVASHALAUNCHER_ZIP_ERROR_IO,
                   "cannot finish writing \"%s\": %s", temporary, g_strerror (saved_errno));
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      return FALSE;
    }
  tmp_fd = -1;

  g_clear_pointer (&reader, nuvashalauncher_zip_reader_free);
  if (!nuvashalauncher_fs_rename_at (parent_fd, tmp_name, base_name, error))
    {
      nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
      return FALSE;
    }

  (void) fsync (parent_fd);
  close (parent_fd);
  return TRUE;

fail_tmp:
  if (appended != NULL)
    nuvashalauncher_zip_entry_record_free (appended);
  if (tmp_fd >= 0)
    close (tmp_fd);
  if (parent_fd >= 0)
    {
      if (tmp_name != NULL)
        nuvashalauncher_fs_unlink_at (parent_fd, tmp_name, NULL);
      close (parent_fd);
    }
  return FALSE;
}
