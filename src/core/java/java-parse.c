/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Parsing Java runtime version reports. */
#define _GNU_SOURCE

#include "java.h"
#include "java-private.h"
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------- *
 * Parsing `java -version`
 * ---------------------------------------------------------- */

/* The major number out of the banner's version string: "1.8.0_x" is 8,
 * everything else starts with the major itself. Returns FALSE when the
 * string has no usable number. */
gboolean
nuvashalauncher_java_parse_major (const char *version, int *major)
{
  g_auto (GStrv) parts = g_strsplit (version, ".", 0);

  /* An empty or all-dots version string names no Java version. */
  if (parts == NULL || parts[0] == NULL || *parts[0] == '\0')
    return FALSE;

  if (g_strcmp0 (parts[0], "1") == 0 && parts[1] != NULL)
    return sscanf (parts[1], "%d", major) == 1 && *major > 0;

  return sscanf (parts[0], "%d", major) == 1 && *major > 0;
}

/* Property values borrow storage from the split report. */
static const char *
report_property (char *line, const char *key)
{
  return strstr (line, key) != NULL ? g_strstrip (strchr (line, '=') + 1) : NULL;
}

gboolean
nuvashalauncher_java_parse_version_full (const char  *output,
                                         gssize       length,
                                         int         *major_version,
                                         char       **architecture,
                                         char       **vendor,
                                         char       **java_home,
                                         char       **full_version)
{
  g_return_val_if_fail (output != NULL, FALSE);

  g_autofree char *bounded = length < 0 ? NULL : g_strndup (output, (gsize) length);
  g_auto (GStrv) lines = g_strsplit (bounded != NULL ? bounded : output, "\n", 0);
  int major = 0;
  const char *arch = NULL;
  const char *arch_fallback = NULL;
  const char *vendor_property = NULL;
  const char *vendor_version = NULL;
  const char *home = NULL;
  g_autofree char *runtime = NULL;

  for (guint i = 0; lines[i] != NULL; i++)
    {
      char *banner;
      char *start;
      char *end;

      if (major == 0 && g_str_has_prefix (g_strchug (lines[i]), "java.version ="))
        {
          const char *version = g_strstrip (strchr (lines[i], '=') + 1);
          if (nuvashalauncher_java_parse_major (version, &major) && full_version != NULL)
            *full_version = g_strdup (version);
        }

      /* The banner around `version "x.y.z"`. */
      if (major == 0 && (banner = g_strstr_len (lines[i], -1, "version \"")) != NULL)
        {
          start = banner + strlen ("version \"");
          end = strchr (start, '"');

          if (end != NULL)
            {
              g_autofree char *version = g_strndup (start, end - start);

              if (nuvashalauncher_java_parse_major (version, &major) && full_version != NULL)
                *full_version = g_steal_pointer (&version);
            }
        }

      char *line = lines[i];
      if (arch == NULL)
        arch = report_property (line, "os.arch =");
      if (arch == NULL && arch_fallback == NULL)
        {
          if (strstr (line, "64-Bit"))
            arch_fallback = "64-bit";
          else if (strstr (line, "32-Bit"))
            arch_fallback = "32-bit";
        }

      if (vendor_property == NULL)
        vendor_property = report_property (line, "java.vendor =");
      if (vendor_version == NULL)
        vendor_version = report_property (line, "java.vendor.version =");
      if (home == NULL || *home == '\0')
        home = report_property (line, "java.home =");

      /* Ignore java.runtime.name and other property lines. */
      if (runtime == NULL && strchr (line, '=') == NULL)
        {
          const char *cut = strstr (line, "Runtime Environment");
          if (cut != NULL)
            {
              runtime = g_strndup (line, cut - line);
              g_strstrip (runtime);
            }
        }
    }

  if (major == 0)
    return FALSE;

  if (vendor_property == NULL)
    vendor_property = runtime && *runtime ? runtime : NULL;
  else if (vendor_version && g_str_has_prefix (vendor_version, "Temurin-"))
    vendor_property = "Temurin";

  if (major_version != NULL)
    *major_version = major;
  if (architecture != NULL)
    *architecture = g_strdup (arch != NULL ? arch : arch_fallback);
  if (vendor != NULL)
    *vendor = g_strdup (vendor_property);
  if (java_home != NULL)
    *java_home = home && *home ? g_strdup (home) : NULL;

  return TRUE;
}

gboolean
nuvashalauncher_java_parse_version (const char  *output,
                                    gssize       length,
                                    int         *major_version,
                                    char       **architecture,
                                    char       **vendor)
{
  return nuvashalauncher_java_parse_version_full (
    output, length, major_version, architecture, vendor, NULL, NULL);
}
