/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_JAVA_PRIVATE_H
#define NUVASHALAUNCHER_JAVA_PRIVATE_H

#include "java.h"

gboolean java_has_xawt (const char *executable);
char *real_path (const char *path);
gboolean nuvashalauncher_java_parse_major (const char *version, int *major);
void nuvashalauncher_java_cache_reset_for_tests (void);

#endif
