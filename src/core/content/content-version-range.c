/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

/* Semver, Fabric, and Maven version-range matching for installed content
 * dependency checks. */

#include "content-files-private.h"
#include <string.h>

static gboolean
parse_version_tuple (const char *str, guint64 parts[4], guint *out_count)
{
  if (str == NULL)
    return FALSE;
  while (*str == ' ' || *str == '\t' || *str == 'v' || *str == 'V')
    str++;
  /* Skip common MC prefixes like "mc1.20.1-" when a numeric version follows. */
  if ((str[0] == 'm' || str[0] == 'M') && (str[1] == 'c' || str[1] == 'C'))
    {
      const char *dash = strchr (str, '-');
      if (dash != NULL && g_ascii_isdigit (dash[1]))
        str = dash + 1;
    }
  const char *p = str;
  while (*p != '\0' && !g_ascii_isdigit (*p))
    {
      if (*p == '$' || *p == '{')
        return FALSE;
      p++;
    }
  if (!g_ascii_isdigit (*p))
    return FALSE;

  guint count = 0;
  memset (parts, 0, sizeof (guint64) * 4);
  while (count < 4 && g_ascii_isdigit (*p))
    {
      char *end = NULL;
      parts[count++] = g_ascii_strtoull (p, &end, 10);
      p = end;
      if (*p == '.')
        p++;
      else
        break;
    }
  if (out_count != NULL)
    *out_count = count;
  return count > 0;
}

static int
compare_version_tuples (const guint64 a[4], const guint64 b[4])
{
  for (guint i = 0; i < 4; i++)
    {
      if (a[i] < b[i])
        return -1;
      if (a[i] > b[i])
        return 1;
    }
  return 0;
}

static gboolean
match_single_clause (const guint64 ver[4], const char *clause)
{
  while (*clause == ' ' || *clause == '\t')
    clause++;
  if (*clause == '\0' || g_strcmp0 (clause, "*") == 0)
    return TRUE;

  /* Maven range: [min,max), (min,max], [exact], etc. */
  if (*clause == '[' || *clause == '(')
    {
      gsize len = strlen (clause);
      while (len > 0 && (clause[len - 1] == ' ' || clause[len - 1] == '\t'))
        len--;
      if (len < 2 || (clause[len - 1] != ']' && clause[len - 1] != ')'))
        return TRUE;
      gboolean min_inc = clause[0] == '[';
      gboolean max_inc = clause[len - 1] == ']';
      g_autofree char *inner = g_strndup (clause + 1, len - 2);
      char *comma = strchr (inner, ',');
      if (comma == NULL)
        {
          guint64 target[4];
          if (!parse_version_tuple (inner, target, NULL))
            return TRUE;
          return compare_version_tuples (ver, target) == 0;
        }
      *comma = '\0';
      const char *min_s = inner;
      const char *max_s = comma + 1;
      guint64 bound[4];
      if (parse_version_tuple (min_s, bound, NULL))
        {
          int cmp = compare_version_tuples (ver, bound);
          if (min_inc ? (cmp < 0) : (cmp <= 0))
            return FALSE;
        }
      if (parse_version_tuple (max_s, bound, NULL))
        {
          int cmp = compare_version_tuples (ver, bound);
          if (max_inc ? (cmp > 0) : (cmp >= 0))
            return FALSE;
        }
      return TRUE;
    }

  /* Semver / Fabric operators: >=, <=, >, <, =, ^, ~, or bare version/wildcard. */
  guint64 target[4];
  guint tcount = 0;
  if (g_str_has_prefix (clause, ">="))
    return !parse_version_tuple (clause + 2, target, NULL) ||
           compare_version_tuples (ver, target) >= 0;
  if (g_str_has_prefix (clause, "<="))
    return !parse_version_tuple (clause + 2, target, NULL) ||
           compare_version_tuples (ver, target) <= 0;
  if (clause[0] == '>')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) > 0;
  if (clause[0] == '<')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) < 0;
  if (clause[0] == '=')
    return !parse_version_tuple (clause + 1, target, NULL) ||
           compare_version_tuples (ver, target) == 0;
  if (clause[0] == '^')
    {
      if (!parse_version_tuple (clause + 1, target, NULL))
        return TRUE;
      if (compare_version_tuples (ver, target) < 0)
        return FALSE;
      return ver[0] == target[0];
    }
  if (clause[0] == '~')
    {
      if (!parse_version_tuple (clause + 1, target, &tcount))
        return TRUE;
      if (compare_version_tuples (ver, target) < 0)
        return FALSE;
      return tcount >= 2 ? (ver[0] == target[0] && ver[1] == target[1])
                         : (ver[0] == target[0]);
    }
  if (strchr (clause, 'x') != NULL || strchr (clause, 'X') != NULL ||
      strchr (clause, '*') != NULL)
    {
      if (!parse_version_tuple (clause, target, &tcount))
        return TRUE;
      for (guint i = 0; i < tcount; i++)
        if (ver[i] != target[i])
          return FALSE;
      return TRUE;
    }
  if (!parse_version_tuple (clause, target, &tcount))
    return TRUE;
  for (guint i = 0; i < tcount; i++)
    if (ver[i] != target[i])
      return FALSE;
  return TRUE;
}

gboolean
nuvashalauncher_content_version_satisfies (const char *version, const char *range)
{
  if (range == NULL || *range == '\0' || g_strcmp0 (range, "*") == 0)
    return TRUE;

  guint64 ver[4];
  if (!parse_version_tuple (version, ver, NULL))
    return TRUE; /* Conservatively allow unparseable/placeholder versions. */

  g_auto (GStrv) or_parts = g_strsplit (range, "||", -1);
  for (guint i = 0; or_parts[i] != NULL; i++)
    {
      g_autofree char *part = g_strstrip (g_strdup (or_parts[i]));
      if (*part == '\0')
        continue;
      /* Maven range with comma may contain spaces; don't split inside brackets. */
      if (part[0] == '[' || part[0] == '(')
        {
          if (match_single_clause (ver, part))
            return TRUE;
          continue;
        }
      g_auto (GStrv) and_parts = g_strsplit_set (part, " \t", -1);
      gboolean all_ok = TRUE;
      for (guint j = 0; and_parts[j] != NULL; j++)
        {
          if (*and_parts[j] == '\0')
            continue;
          if (!match_single_clause (ver, and_parts[j]))
            {
              all_ok = FALSE;
              break;
            }
        }
      if (all_ok)
        return TRUE;
    }
  return FALSE;
}
