/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "curseforge/curseforge.h"

#include <string.h>

static void
test_murmur2_fingerprint (void)
{
  /* Whitespace (tab, LF, CR, space) must be stripped before hashing. */
  const char *a = "hello world";
  const char *b = "he\tllo\r\n  world ";
  guint32 ha = nuvashalauncher_curseforge_fingerprint_bytes ((const guint8 *) a, strlen (a));
  guint32 hb = nuvashalauncher_curseforge_fingerprint_bytes ((const guint8 *) b, strlen (b));
  g_assert_cmpuint (ha, ==, hb);
  g_assert_cmpuint (ha, !=, 0);
}

static void
test_legacy_mc_version_detection (void)
{
  g_assert_true (nuvashalauncher_curseforge_mc_version_is_legacy ("1.12.2"));
  g_assert_true (nuvashalauncher_curseforge_mc_version_is_legacy ("1.7.10"));
  g_assert_true (nuvashalauncher_curseforge_mc_version_is_legacy ("1.13.2"));
  g_assert_false (nuvashalauncher_curseforge_mc_version_is_legacy ("1.14.4"));
  g_assert_false (nuvashalauncher_curseforge_mc_version_is_legacy ("1.20.1"));
  g_assert_false (nuvashalauncher_curseforge_mc_version_is_legacy ("1.21.4"));
}

static void
test_search_parse_and_pagination_cap (void)
{
  const char *json =
    "{"
    "  \"data\": ["
    "    {"
    "      \"id\": 238222,"
    "      \"slug\": \"jei\","
    "      \"name\": \"Just Enough Items (JEI)\","
    "      \"summary\": \"View Items and Recipes\","
    "      \"downloadCount\": 250000000,"
    "      \"authors\": [{ \"name\": \"mezz\" }],"
    "      \"logo\": { \"thumbnailUrl\": \"https://media.forgecdn.net/jei.png\" },"
    "      \"links\": { \"websiteUrl\": \"https://www.curseforge.com/minecraft/mc-mods/jei\" },"
    "      \"categories\": [{ \"name\": \"Map and Information\" }]"
    "    }"
    "  ],"
    "  \"pagination\": { \"index\": 0, \"pageSize\": 20, \"totalCount\": 50000 }"
    "}";

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) res =
    nuvashalauncher_curseforge_parse_search (json, -1, &error);
  g_assert_no_error (error);
  g_assert_nonnull (res);
  /* Capped at CurseForge's 10,000 result limit. */
  g_assert_cmpuint (res->total_count, ==, NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS);
  g_assert_cmpuint (res->projects->len, ==, 1);

  NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (res->projects, 0);
  g_assert_cmpuint (p->mod_id, ==, 238222);
  g_assert_cmpstr (p->name, ==, "Just Enough Items (JEI)");
  g_assert_cmpstr (p->author, ==, "mezz");

  g_autoptr (NuvashaLauncherModrinthProject) converted =
    nuvashalauncher_curseforge_project_to_modrinth (p);
  g_assert_cmpstr (converted->project_id, ==, "238222");
  g_assert_cmpstr (converted->title, ==, "Just Enough Items (JEI)");
}

static void
test_legacy_forge_file_filtering_and_blocked_url (void)
{
  const char *json =
    "{"
    "  \"data\": ["
    "    {"
    "      \"id\": 1001,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"jei-1.12.2-untagged\","
    "      \"fileName\": \"jei_1.12.2-4.16.1.jar\","
    "      \"downloadUrl\": \"https://edge.forgecdn.net/jei.jar\","
    "      \"fileFingerprint\": 123456,"
    "      \"releaseType\": 1,"
    "      \"hashes\": [{ \"algo\": 1, \"value\": \"deadbeef\" }],"
    "      \"gameVersions\": [\"1.12.2\"],"
    "      \"dependencies\": [{ \"modId\": 999, \"relationType\": 3 }]"
    "    },"
    "    {"
    "      \"id\": 1002,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"jei-1.12.2-fabric-wrong\","
    "      \"fileName\": \"jei_1.12.2-fabric.jar\","
    "      \"downloadUrl\": null,"
    "      \"gameVersions\": [\"1.12.2\", \"Fabric\"]"
    "    },"
    "    {"
    "      \"id\": 1003,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"jei-1.12.2-blocked\","
    "      \"fileName\": \"jei_blocked.jar\","
    "      \"downloadUrl\": null,"
    "      \"gameVersions\": [\"1.12.2\", \"Forge\"]"
    "    }"
    "  ]"
    "}";

  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) files =
    nuvashalauncher_curseforge_parse_files (json, -1, "1.12.2", "forge", &error);
  g_assert_no_error (error);
  g_assert_nonnull (files);
  /* Accepts untagged 1.12.2 (1001) and Forge 1.12.2 (1003), rejects Fabric (1002). */
  g_assert_cmpuint (files->len, ==, 2);

  NuvashaLauncherCurseforgeFile *f0 = g_ptr_array_index (files, 0);
  g_assert_cmpuint (f0->file_id, ==, 1001);
  g_assert_cmpstr (f0->sha1, ==, "deadbeef");
  g_assert_cmpuint (f0->dependencies->len, ==, 1);

  NuvashaLauncherCurseforgeFile *f1 = g_ptr_array_index (files, 1);
  g_assert_cmpuint (f1->file_id, ==, 1003);
  g_assert_null (f1->download_url); /* Blocked third-party download preserved as NULL */
}

static void
test_html_sanitization (void)
{
  const char *raw = "<p onclick=\"alert(1)\">Hello</p><script>evil()</script><iframe src=\"x\"></iframe>";
  g_autofree char *clean = nuvashalauncher_curseforge_sanitize_html (raw);
  g_assert_null (strstr (clean, "<script"));
  g_assert_null (strstr (clean, "<iframe"));
  g_assert_null (strstr (clean, "onclick"));
  g_assert_nonnull (strstr (clean, "Hello"));
}

static void
test_file_to_modrinth_version_and_unsafe_filename (void)
{
  const char *json =
    "{"
    "  \"data\": ["
    "    {"
    "      \"id\": 2001,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Safe File\","
    "      \"fileName\": \"safe-mod.jar\","
    "      \"downloadUrl\": \"https://edge.forgecdn.net/safe.jar\","
    "      \"releaseType\": 2,"
    "      \"hashes\": [{ \"algo\": 1, \"value\": \"cafebabe\" }],"
    "      \"gameVersions\": [\"1.20.1\", \"NeoForge\", \"Forge\"],"
    "      \"dependencies\": ["
    "        { \"modId\": 111, \"relationType\": 3 },"
    "        { \"modId\": 222, \"relationType\": 2 },"
    "        { \"modId\": 333, \"relationType\": 5 }"
    "      ]"
    "    },"
    "    {"
    "      \"id\": 2002,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Traversal\","
    "      \"fileName\": \"../evil.jar\","
    "      \"downloadUrl\": \"https://edge.forgecdn.net/evil.jar\","
    "      \"gameVersions\": [\"1.20.1\", \"Forge\"]"
    "    }"
    "  ]"
    "}";

  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) files =
    nuvashalauncher_curseforge_parse_files (json, -1, NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (files);
  /* Unsafe ../evil.jar must be skipped. */
  g_assert_cmpuint (files->len, ==, 1);

  NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (files, 0);
  g_autoptr (NuvashaLauncherModrinthVersion) v =
    nuvashalauncher_curseforge_file_to_modrinth_version (f);
  g_assert_nonnull (v);
  g_assert_cmpstr (v->version_id, ==, "2001");
  g_assert_cmpstr (v->project_id, ==, "238222");
  g_assert_cmpstr (v->version_type, ==, "beta");
  g_assert_cmpuint (v->files->len, ==, 1);
  NuvashaLauncherModrinthFile *mf = g_ptr_array_index (v->files, 0);
  g_assert_cmpstr (mf->filename, ==, "safe-mod.jar");
  g_assert_cmpstr (mf->sha1, ==, "cafebabe");

  /* Loaders routed to loaders[], MC versions routed to game_versions[]. */
  g_assert_cmpuint (v->game_versions->len, ==, 1);
  g_assert_cmpstr ((const char *) g_ptr_array_index (v->game_versions, 0), ==, "1.20.1");
  g_assert_cmpuint (v->loaders->len, ==, 2);
  g_assert_cmpstr ((const char *) g_ptr_array_index (v->loaders, 0), ==, "neoforge");
  g_assert_cmpstr ((const char *) g_ptr_array_index (v->loaders, 1), ==, "forge");

  /* Required, optional, incompatible dependencies mapped. */
  g_assert_cmpuint (v->dependencies->len, ==, 3);
}

static void
test_parse_categories (void)
{
  const char *json =
    "{"
    "  \"data\": ["
    "    { \"id\": 423, \"name\": \"Technology\", \"slug\": \"technology\", \"classId\": 6 },"
    "    { \"id\": 423, \"name\": \"Technology Dup\", \"slug\": \"technology\", \"classId\": 6 },"
    "    { \"id\": 424, \"name\": \"Adventure\", \"slug\": \"adventure\", \"classId\": 6 },"
    "    { \"id\": 999, \"name\": \"Other\", \"slug\": \"other\", \"classId\": 12 }"
    "  ]"
    "}";
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cats = nuvashalauncher_curseforge_parse_categories (json, -1, 6, &error);
  g_assert_no_error (error);
  g_assert_nonnull (cats);
  g_assert_cmpuint (cats->len, ==, 2);
  /* Sorted alphabetically by name; duplicate IDs and other classIds dropped. */
  NuvashaLauncherCurseforgeCategory *c0 = g_ptr_array_index (cats, 0);
  NuvashaLauncherCurseforgeCategory *c1 = g_ptr_array_index (cats, 1);
  g_assert_cmpuint (c0->id, ==, 424);
  g_assert_cmpstr (c0->name, ==, "Adventure");
  g_assert_cmpuint (c1->id, ==, 423);
  g_assert_cmpstr (c1->name, ==, "Technology");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/curseforge/murmur2", test_murmur2_fingerprint);
  g_test_add_func ("/curseforge/legacy-mc-version", test_legacy_mc_version_detection);
  g_test_add_func ("/curseforge/search-parse", test_search_parse_and_pagination_cap);
  g_test_add_func ("/curseforge/legacy-forge-files", test_legacy_forge_file_filtering_and_blocked_url);
  g_test_add_func ("/curseforge/html-sanitization", test_html_sanitization);
  g_test_add_func ("/curseforge/file-to-modrinth-and-unsafe-filename",
                   test_file_to_modrinth_version_and_unsafe_filename);
  g_test_add_func ("/curseforge/parse-categories", test_parse_categories);
  return g_test_run ();
}
