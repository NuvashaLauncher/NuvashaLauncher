/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_ARCHIVE_READER_H
#define NUVASHALAUNCHER_ARCHIVE_READER_H

#include <archive.h>
#include <glib.h>

#define NUVASHALAUNCHER_ARCHIVE_BLOCK_SIZE (64 * 1024)

/* The caller owns both the reader and the descriptor, including on failure. */
static inline gboolean
nuvashalauncher_archive_open_zip_fd (struct archive *reader, int fd)
{
  return archive_read_support_format_zip (reader) == ARCHIVE_OK &&
         archive_read_open_fd (reader, fd, NUVASHALAUNCHER_ARCHIVE_BLOCK_SIZE) == ARCHIVE_OK;
}

#endif
