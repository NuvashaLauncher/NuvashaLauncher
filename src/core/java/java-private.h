/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_JAVA_PRIVATE_H
#define NUVASHALAUNCHER_JAVA_PRIVATE_H

#include "java.h"

typedef struct _NuvashaLauncherJavaProbeCache NuvashaLauncherJavaProbeCache;

gboolean java_has_xawt (const char *executable);
gboolean java_home_has_xawt (const char *java_home);
char *real_path (const char *path);
gboolean nuvashalauncher_java_parse_major (const char *version, int *major);
gboolean nuvashalauncher_java_parse_version_full (const char  *output,
                                                  gssize       length,
                                                  int         *major_version,
                                                  char       **architecture,
                                                  char       **vendor,
                                                  char       **java_home,
                                                  char       **full_version);
char *nuvashalauncher_java_default_dir_path (void);
void nuvashalauncher_java_cache_reset_for_tests (void);

NuvashaLauncherJavaProbeCache *nuvashalauncher_java_probe_cache_new (void);
void nuvashalauncher_java_probe_cache_free (NuvashaLauncherJavaProbeCache *cache);
void nuvashalauncher_java_probe_cache_reset (NuvashaLauncherJavaProbeCache *cache);
NuvashaLauncherJavaProbeCache *nuvashalauncher_java_probe_cache_get_default (void);

char *nuvashalauncher_java_probe_cache_file_path (void);
void nuvashalauncher_java_probe_cache_save_in (NuvashaLauncherJavaProbeCache *cache,
                                               const char                    *cache_path);
NuvashaLauncherJava *nuvashalauncher_java_probe_cache_lookup_in (
  NuvashaLauncherJavaProbeCache *cache,
  const char                    *executable,
  const char                    *cache_path);
void nuvashalauncher_java_probe_cache_store_in (
  NuvashaLauncherJavaProbeCache *cache,
  const char                    *executable,
  const NuvashaLauncherJava     *java,
  const char                    *cache_path,
  gboolean                       save_now);

void nuvashalauncher_java_probe_cache_save_to_disk (const char *cache_path);
NuvashaLauncherJava *nuvashalauncher_java_probe_cache_lookup (const char *executable,
                                                              const char *cache_path);
void nuvashalauncher_java_probe_cache_store (const char                *executable,
                                             const NuvashaLauncherJava *java,
                                             const char                *cache_path,
                                             gboolean                   save_now);

#endif
