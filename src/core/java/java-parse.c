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

  const char *number = g_str_equal (parts[0], "1") && parts[1] != NULL ? parts[1] : parts[0];
  return sscanf (number, "%d", major) == 1 && *major > 0;
}

/* Property values borrow storage from the split report. */
static const char *
report_property (char *line, const char *key)
{
  return strstr (line, key) != NULL ? g_strstrip (strchr (line, '=') + 1) : NULL;
}

static void
read_report_version (char *line, int *major, char **full_version)
{
  if (g_str_has_prefix (g_strchug (line), "java.version ="))
    {
      const char *version = g_strstrip (strchr (line, '=') + 1);
      if (nuvashalauncher_java_parse_major (version, major) && full_version != NULL)
        *full_version = g_strdup (version);
    }

  const char *banner = strstr (line, "version \"");
  if (*major != 0 || banner == NULL)
    return;
  const char *start = banner + strlen ("version \"");
  const char *end = strchr (start, '"');
  if (end == NULL)
    return;
  g_autofree char *version = g_strndup (start, end - start);
  if (nuvashalauncher_java_parse_major (version, major) && full_version != NULL)
    *full_version = g_steal_pointer (&version);
}

typedef struct {
  const char *arch, *arch_fallback, *vendor, *vendor_version, *home, *runtime;
} JavaReport;

static void
read_report_properties (JavaReport *report, char *line)
{
  if (report->arch == NULL)
    report->arch = report_property (line, "os.arch =");
  if (report->arch_fallback == NULL)
    {
      if (strstr (line, "64-Bit"))
        report->arch_fallback = "64-bit";
      else if (strstr (line, "32-Bit"))
        report->arch_fallback = "32-bit";
    }
  if (report->vendor == NULL)
    report->vendor = report_property (line, "java.vendor =");
  if (report->vendor_version == NULL)
    report->vendor_version = report_property (line, "java.vendor.version =");
  if (report->home == NULL || *report->home == '\0')
    report->home = report_property (line, "java.home =");

  /* Ignore java.runtime.name and other property lines. */
  if (report->runtime == NULL && strchr (line, '=') == NULL)
    {
      char *cut = strstr (line, "Runtime Environment");
      if (cut != NULL)
        {
          *cut = '\0';
          report->runtime = g_strstrip (line);
        }
    }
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

  g_autofree char *bounded = length < 0 ? g_strdup (output) : g_strndup (output, (gsize) length);
  int major = 0;
  JavaReport report = { 0 };

  char *remaining = bounded;
  char *line;
  while ((line = strsep (&remaining, "\n")) != NULL)
    {
      if (major == 0)
        read_report_version (line, &major, full_version);
      read_report_properties (&report, line);
    }

  if (major == 0)
    return FALSE;

  const char *vendor_property = report.vendor;
  if (vendor_property == NULL)
    vendor_property = report.runtime && *report.runtime ? report.runtime : NULL;
  else if (report.vendor_version && g_str_has_prefix (report.vendor_version, "Temurin-"))
    vendor_property = "Temurin";

  if (major_version != NULL)
    *major_version = major;
  if (architecture != NULL)
    *architecture = g_strdup (report.arch != NULL ? report.arch : report.arch_fallback);
  if (vendor != NULL)
    *vendor = g_strdup (vendor_property);
  if (java_home != NULL)
    *java_home = report.home && *report.home ? g_strdup (report.home) : NULL;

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
