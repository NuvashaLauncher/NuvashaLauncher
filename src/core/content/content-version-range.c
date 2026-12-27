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
match_maven_range (const guint64 ver[4], const char *clause)
{
  gsize len = strlen (clause);
  while (len > 0 && (clause[len - 1] == ' ' || clause[len - 1] == '\t'))
    len--;
  if (len < 2 || (clause[len - 1] != ']' && clause[len - 1] != ')'))
    return TRUE;

  g_autofree char *inner = g_strndup (clause + 1, len - 2);
  char *comma = strchr (inner, ',');
  guint64 bound[4];
  if (comma == NULL)
    return !parse_version_tuple (inner, bound, NULL) || compare_version_tuples (ver, bound) == 0;

  *comma = '\0';
  if (parse_version_tuple (inner, bound, NULL))
    {
      int cmp = compare_version_tuples (ver, bound);
      if (clause[0] == '[' ? cmp < 0 : cmp <= 0)
        return FALSE;
    }
  if (!parse_version_tuple (comma + 1, bound, NULL))
    return TRUE;
  int cmp = compare_version_tuples (ver, bound);
  return clause[len - 1] == ']' ? cmp <= 0 : cmp < 0;
}

static gboolean
match_single_clause (const guint64 ver[4], const char *clause)
{
  if (*clause == '[' || *clause == '(')
    return match_maven_range (ver, clause);

  char op = *clause;
  if (op == '\0')
    return TRUE;
  if (strchr ("><=^~", op) != NULL)
    clause++;
  gboolean inclusive = (op == '>' || op == '<') && *clause == '=';
  if (inclusive)
    clause++;

  guint64 target[4];
  guint count;
  if (!parse_version_tuple (clause, target, &count))
    return TRUE;

  int cmp = compare_version_tuples (ver, target);
  switch (op)
    {
    case '>': return inclusive ? cmp >= 0 : cmp > 0;
    case '<': return inclusive ? cmp <= 0 : cmp < 0;
    case '=': return cmp == 0;
    case '^':
    case '~':
      if (cmp < 0)
        return FALSE;
      count = op == '~' && count >= 2 ? 2 : 1;
      break;
    }

  /* Bare versions and wildcards both match the numeric prefix. */
  return memcmp (ver, target, count * sizeof *target) == 0;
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
      char *part = g_strstrip (or_parts[i]);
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
