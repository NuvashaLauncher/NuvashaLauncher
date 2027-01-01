/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "minecraft/nbt.h"

#include <glib.h>

static void
test_nbt_roundtrip_uncompressed (void)
{
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  g_autoptr (NuvashaLauncherNbtTag) list =
    nuvashalauncher_nbt_new_list ("servers", NUVASHALAUNCHER_NBT_COMPOUND);
  NuvashaLauncherNbtTag *entry =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, NULL);

  nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_string ("name", "My Server"));
  nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_string ("ip", "play.example.com"));
  nuvashalauncher_nbt_compound_set (entry, nuvashalauncher_nbt_new_byte ("acceptTextures", 1));
  g_ptr_array_add (list->v_list.items, entry);
  nuvashalauncher_nbt_compound_set (root, g_steal_pointer (&list));

  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = nuvashalauncher_nbt_serialize (root, FALSE, &error);
  g_assert_no_error (error);
  g_assert_nonnull (bytes);

  gsize len = 0;
  const guint8 *data = g_bytes_get_data (bytes, &len);
  g_autoptr (NuvashaLauncherNbtTag) parsed =
    nuvashalauncher_nbt_parse (data, len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (parsed);

  NuvashaLauncherNbtTag *servers = nuvashalauncher_nbt_compound_get (parsed, "servers");
  g_assert_nonnull (servers);
  g_assert_cmpint (servers->type, ==, NUVASHALAUNCHER_NBT_LIST);
  g_assert_cmpuint (servers->v_list.items->len, ==, 1);

  NuvashaLauncherNbtTag *first = g_ptr_array_index (servers->v_list.items, 0);
  g_assert_cmpstr (nuvashalauncher_nbt_compound_get_string (first, "name"), ==, "My Server");
  g_assert_cmpstr (nuvashalauncher_nbt_compound_get_string (first, "ip"), ==, "play.example.com");
  g_assert_cmpint (nuvashalauncher_nbt_compound_get_byte (first, "acceptTextures", 0), ==, 1);
}

static void
test_nbt_roundtrip_gzip (void)
{
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  NuvashaLauncherNbtTag *data_tag =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "Data");

  nuvashalauncher_nbt_compound_set (data_tag, nuvashalauncher_nbt_new_string ("LevelName", "Survival World"));
  nuvashalauncher_nbt_compound_set (data_tag, nuvashalauncher_nbt_new_int ("GameType", 0));
  nuvashalauncher_nbt_compound_set (data_tag, nuvashalauncher_nbt_new_long ("RandomSeed", 1234567890123LL));
  nuvashalauncher_nbt_compound_set (root, data_tag);

  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) bytes = nuvashalauncher_nbt_serialize (root, TRUE, &error);
  g_assert_no_error (error);
  g_assert_nonnull (bytes);

  gsize len = 0;
  const guint8 *raw = g_bytes_get_data (bytes, &len);
  g_assert_cmpuint (len, >=, 2);
  g_assert_cmpuint (raw[0], ==, 0x1f);
  g_assert_cmpuint (raw[1], ==, 0x8b);

  g_autoptr (NuvashaLauncherNbtTag) parsed =
    nuvashalauncher_nbt_parse (raw, len, &error);
  g_assert_no_error (error);
  g_assert_nonnull (parsed);

  NuvashaLauncherNbtTag *d = nuvashalauncher_nbt_compound_get (parsed, "Data");
  g_assert_nonnull (d);
  g_assert_cmpstr (nuvashalauncher_nbt_compound_get_string (d, "LevelName"), ==, "Survival World");
  g_assert_cmpint (nuvashalauncher_nbt_compound_get_int (d, "GameType", -1), ==, 0);
  g_assert_cmpint (nuvashalauncher_nbt_compound_get_long (d, "RandomSeed", 0), ==, 1234567890123LL);
}

static void
test_nbt_truncated_every_prefix (void)
{
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "Root");
  g_autoptr (NuvashaLauncherNbtTag) list =
    nuvashalauncher_nbt_new_list ("items", NUVASHALAUNCHER_NBT_STRING);
  g_ptr_array_add (list->v_list.items, nuvashalauncher_nbt_new_string (NULL, "alpha"));
  g_ptr_array_add (list->v_list.items, nuvashalauncher_nbt_new_string (NULL, "beta"));
  nuvashalauncher_nbt_compound_set (root, nuvashalauncher_nbt_new_byte ("b", 7));
  nuvashalauncher_nbt_compound_set (root, nuvashalauncher_nbt_new_int ("i", -42));
  nuvashalauncher_nbt_compound_set (root, nuvashalauncher_nbt_new_long ("l", 9876543210LL));
  nuvashalauncher_nbt_compound_set (root, g_steal_pointer (&list));

  g_autoptr (GError) ser_err = NULL;
  g_autoptr (GBytes) bytes = nuvashalauncher_nbt_serialize (root, FALSE, &ser_err);
  g_assert_no_error (ser_err);

  gsize len = 0;
  const guint8 *data = g_bytes_get_data (bytes, &len);
  g_assert_cmpuint (len, >, 10);

  for (gsize prefix = 0; prefix < len; prefix++)
    {
      g_autoptr (GError) err = NULL;
      g_autoptr (NuvashaLauncherNbtTag) parsed =
        nuvashalauncher_nbt_parse (data, prefix, &err);
      g_assert_null (parsed);
      g_assert_nonnull (err);
    }
}

static void
test_nbt_depth_limit (void)
{
  /* 515 nested TAG_Compound (0x0a) tags with 0-length names exceed NBT_MAX_DEPTH (512). */
  const guint depth = 515;
  g_autoptr (GByteArray) buf = g_byte_array_sized_new (depth * 4 + 1);
  for (guint i = 0; i < depth; i++)
    {
      const guint8 open_compound[3] = { 0x0a, 0x00, 0x00 };
      g_byte_array_append (buf, open_compound, sizeof (open_compound));
    }
  for (guint i = 0; i < depth; i++)
    {
      const guint8 end_tag = 0x00;
      g_byte_array_append (buf, &end_tag, 1);
    }

  g_autoptr (GError) err = NULL;
  g_autoptr (NuvashaLauncherNbtTag) parsed =
    nuvashalauncher_nbt_parse (buf->data, buf->len, &err);
  g_assert_null (parsed);
  g_assert_error (err, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

typedef struct {
  const guint8 *data;
  gsize len;
} InvalidNbt;

static void
assert_invalid_nbt (const InvalidNbt *cases, gsize count)
{
  for (gsize i = 0; i < count; i++)
    {
      g_autoptr (GError) err = NULL;
      g_autoptr (NuvashaLauncherNbtTag) parsed =
        nuvashalauncher_nbt_parse (cases[i].data, cases[i].len, &err);
      g_assert_null (parsed);
      g_assert_nonnull (err);
    }
}

static void
test_nbt_negative_and_oversized_lengths (void)
{
  /* TAG_Compound "" -> TAG_Byte_Array "a" with length -1 (0xffffffff). */
  const guint8 neg_byte_array[] = {
    0x0a, 0x00, 0x00,
    0x07, 0x00, 0x01, 'a', 0xff, 0xff, 0xff, 0xff,
    0x00
  };
  /* TAG_Compound "" -> TAG_Int_Array "a" with length 0x40000001 (overflows 32-bit * 4). */
  const guint8 huge_int_array[] = {
    0x0a, 0x00, 0x00,
    0x0b, 0x00, 0x01, 'a', 0x40, 0x00, 0x00, 0x01,
    0x00
  };
  /* TAG_Compound "" -> TAG_Long_Array "a" with length 0x20000001. */
  const guint8 huge_long_array[] = {
    0x0a, 0x00, 0x00,
    0x0c, 0x00, 0x01, 'a', 0x20, 0x00, 0x00, 0x01,
    0x00
  };
  /* TAG_Compound "" -> TAG_List "a" of TAG_Byte with count 0x7fffffff. */
  const guint8 huge_list[] = {
    0x0a, 0x00, 0x00,
    0x09, 0x00, 0x01, 'a', 0x01, 0x7f, 0xff, 0xff, 0xff,
    0x00
  };
  /* TAG_Compound "" -> TAG_String "a" with length 0xffff exceeding buffer. */
  const guint8 huge_string[] = {
    0x0a, 0x00, 0x00,
    0x08, 0x00, 0x01, 'a', 0xff, 0xff, 'x',
    0x00
  };

  const InvalidNbt cases[] = {
    { neg_byte_array, sizeof (neg_byte_array) },
    { huge_int_array, sizeof (huge_int_array) },
    { huge_long_array, sizeof (huge_long_array) },
    { huge_list, sizeof (huge_list) },
    { huge_string, sizeof (huge_string) },
  };

  assert_invalid_nbt (cases, G_N_ELEMENTS (cases));
}

static void
test_nbt_invalid_tag_types (void)
{
  const guint8 bad_root[] = { 0x7f, 0x00, 0x00 };
  const guint8 bad_child[] = { 0x0a, 0x00, 0x00, 0x7f, 0x00, 0x00, 0x00 };
  const guint8 bad_list_elem[] = {
    0x0a, 0x00, 0x00,
    0x09, 0x00, 0x01, 'l', 0x7f, 0x00, 0x00, 0x00, 0x01,
    0x00
  };

  const InvalidNbt cases[] = {
    { bad_root, sizeof (bad_root) },
    { bad_child, sizeof (bad_child) },
    { bad_list_elem, sizeof (bad_list_elem) },
  };

  assert_invalid_nbt (cases, G_N_ELEMENTS (cases));
}

static void
test_nbt_corrupt_gzip (void)
{
  const guint8 header_only[] = { 0x1f, 0x8b };
  const guint8 corrupt_body[] = { 0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xde, 0xad, 0xbe, 0xef };

  g_autoptr (GError) err1 = NULL;
  g_assert_null (nuvashalauncher_nbt_parse (header_only, sizeof (header_only), &err1));
  g_assert_nonnull (err1);

  g_autoptr (GError) err2 = NULL;
  g_assert_null (nuvashalauncher_nbt_parse (corrupt_body, sizeof (corrupt_body), &err2));
  g_assert_nonnull (err2);
}

static void
test_nbt_mutf8_edge_cases (void)
{
  /* TAG_Compound "" -> TAG_String "s" containing MUTF-8 NUL (C0 80) + U+1F600 (ED A0 BD ED B8 80). */
  const guint8 raw[] = {
    0x0a, 0x00, 0x00,
    0x08, 0x00, 0x01, 's',
    0x00, 0x0a, 'a', 0xc0, 0x80, 0xed, 0xa0, 0xbd, 0xed, 0xb8, 0x80, 'z',
    0x00
  };
  g_autoptr (GError) err = NULL;
  g_autoptr (NuvashaLauncherNbtTag) parsed =
    nuvashalauncher_nbt_parse (raw, sizeof (raw), &err);
  g_assert_no_error (err);
  g_assert_nonnull (parsed);

  const char *s = nuvashalauncher_nbt_compound_get_string (parsed, "s");
  g_assert_nonnull (s);
  g_assert_true (g_utf8_validate (s, -1, NULL));
  g_assert_cmpstr (s, ==, "a\xEF\xBF\xBD\xF0\x9F\x98\x80z");

  g_autoptr (GBytes) encoded = nuvashalauncher_nbt_serialize (parsed, FALSE, &err);
  g_assert_no_error (err);
  gsize size;
  const guint8 *bytes = g_bytes_get_data (encoded, &size);
  g_autoptr (NuvashaLauncherNbtTag) decoded = nuvashalauncher_nbt_parse (bytes, size, &err);
  g_assert_no_error (err);
  g_assert_cmpstr (nuvashalauncher_nbt_compound_get_string (decoded, "s"), ==, s);
}

static guint64
xorshift64 (guint64 *state)
{
  guint64 x = *state;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  *state = x;
  return x;
}

static void
test_nbt_deterministic_fuzz (void)
{
  guint64 rng = 0x5eed123456789abcULL;
  guint8 buf[256];

  for (guint iter = 0; iter < 500; iter++)
    {
      gsize len = (gsize) (xorshift64 (&rng) % sizeof (buf));
      for (gsize i = 0; i < len; i++)
        buf[i] = (guint8) (xorshift64 (&rng) & 0xffu);

      /* Bias half the inputs to start with TAG_Compound or gzip magic. */
      if (len >= 3 && (iter % 3 == 0))
        {
          buf[0] = 0x0a;
          buf[1] = 0x00;
          buf[2] = 0x00;
        }
      else if (len >= 2 && (iter % 3 == 1))
        {
          buf[0] = 0x1f;
          buf[1] = 0x8b;
        }

      g_autoptr (GError) err = NULL;
      g_autoptr (NuvashaLauncherNbtTag) parsed = nuvashalauncher_nbt_parse (buf, len, &err);
      if (parsed != NULL)
        g_assert_no_error (err);
      else
        g_assert_nonnull (err);
    }
}

static void
test_numeric_arrays (void)
{
  /* Deliberately unaligned payloads with known big-endian values. */
  const guint8 raw[] = {
    10, 0, 0,
    11, 0, 1, 'i', 0, 0, 0, 2, 1, 2, 3, 4, 255, 255, 255, 254,
    12, 0, 1, 'l', 0, 0, 0, 2, 1, 2, 3, 4, 5, 6, 7, 8, 128, 0, 0, 0, 0, 0, 0, 0,
    11, 0, 1, 'e', 0, 0, 0, 0,
    12, 0, 1, 'z', 0, 0, 0, 0,
    0
  };
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherNbtTag) root =
    nuvashalauncher_nbt_parse (raw, sizeof raw, &error);
  g_assert_no_error (error);
  g_assert_nonnull (root);
  NuvashaLauncherNbtTag *ints = nuvashalauncher_nbt_compound_get (root, "i");
  NuvashaLauncherNbtTag *longs = nuvashalauncher_nbt_compound_get (root, "l");
  g_assert_cmpuint (ints->v_int_array.len, ==, 2);
  g_assert_cmpuint (longs->v_long_array.len, ==, 2);
  g_assert_cmpint (ints->v_int_array.data[0], ==, 0x01020304);
  g_assert_cmpint (ints->v_int_array.data[1], ==, -2);
  g_assert_cmpint (longs->v_long_array.data[0], ==, G_GINT64_CONSTANT (0x0102030405060708));
  g_assert_cmpint (longs->v_long_array.data[1], ==, G_MININT64);

  g_autoptr (GBytes) bytes = nuvashalauncher_nbt_serialize (root, FALSE, &error);
  g_assert_no_error (error);
  g_assert_cmpmem (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes), raw, sizeof raw);
}

static void
test_string_length (void)
{
  g_autofree char *value = g_strnfill (65536, 'x');
  g_autoptr (NuvashaLauncherNbtTag) root = nuvashalauncher_nbt_tag_new (NUVASHALAUNCHER_NBT_COMPOUND, "");
  nuvashalauncher_nbt_compound_set (root, nuvashalauncher_nbt_new_string ("name", value));
  g_autoptr (GError) error = NULL;
  g_assert_null (nuvashalauncher_nbt_serialize (root, FALSE, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  value[65535] = 0;
  nuvashalauncher_nbt_compound_set (root, nuvashalauncher_nbt_new_string ("name", value));
  g_autoptr (GBytes) encoded = nuvashalauncher_nbt_serialize (root, FALSE, &error);
  g_assert_no_error (error);
  g_assert_nonnull (encoded);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/unit/nbt/string-length", test_string_length);
  g_test_add_func ("/unit/nbt/numeric-arrays", test_numeric_arrays);
  g_test_add_func ("/unit/nbt/roundtrip-uncompressed", test_nbt_roundtrip_uncompressed);
  g_test_add_func ("/unit/nbt/roundtrip-gzip", test_nbt_roundtrip_gzip);
  g_test_add_func ("/unit/nbt/truncated-every-prefix", test_nbt_truncated_every_prefix);
  g_test_add_func ("/unit/nbt/depth-limit", test_nbt_depth_limit);
  g_test_add_func ("/unit/nbt/negative-and-oversized-lengths", test_nbt_negative_and_oversized_lengths);
  g_test_add_func ("/unit/nbt/invalid-tag-types", test_nbt_invalid_tag_types);
  g_test_add_func ("/unit/nbt/corrupt-gzip", test_nbt_corrupt_gzip);
  g_test_add_func ("/unit/nbt/mutf8-edge-cases", test_nbt_mutf8_edge_cases);
  g_test_add_func ("/unit/nbt/deterministic-fuzz", test_nbt_deterministic_fuzz);
  return g_test_run ();
}
