/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_ZIP_READER_PRIVATE_H
#define NUVASHALAUNCHER_ZIP_READER_PRIVATE_H

#include "zip-reader.h"

#define ZIP_SIG_LFH        0x04034b50u
#define ZIP_SIG_CDH        0x02014b50u
#define ZIP_SIG_EOCD       0x06054b50u
#define ZIP_SIG_ZIP64_EOCD 0x06064b50u
#define ZIP_SIG_ZIP64_LOC  0x07064b50u

#define ZIP_METHOD_STORE   0u
#define ZIP_METHOD_DEFLATE 8u

#define ZIP_FLAG_ENCRYPTED       0x0001u
#define ZIP_FLAG_DATA_DESCRIPTOR 0x0008u

#define ZIP_DEFAULT_MAX_ENTRIES  262144u
#define ZIP_MAX_CD_BYTES         (128ULL * 1024ULL * 1024ULL)
#define ZIP_COPY_BUFFER_SIZE     (64 * 1024)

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

guint32 nuvashalauncher_zip_crc32_ieee (const guint8 *data, gsize len);

gboolean nuvashalauncher_zip_pread_all (int      fd,
                                        guint64  offset,
                                        void    *buf,
                                        gsize    len,
                                        GError **error);

void nuvashalauncher_zip_entry_record_free (gpointer ptr);

gboolean nuvashalauncher_zip_locate_entry_data (NuvashaLauncherZipReader *reader,
                                                const ZipEntryRecord     *entry,
                                                guint64                  *out_data_offset,
                                                GError                  **error);

gboolean nuvashalauncher_zip_entry_path_is_safe (const ZipEntryRecord *entry);

#endif /* NUVASHALAUNCHER_ZIP_READER_PRIVATE_H */
