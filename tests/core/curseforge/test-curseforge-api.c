/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "curseforge/curseforge.h"

#include <glib/gstdio.h>
#include <string.h>

static void
test_murmur2_fingerprint (void)
{
  /* Whitespace (tab, LF, CR, space) must be stripped before hashing. */
  const char *inputs[] = { "hello world", "he\tllo\r\n  world " };
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_dir_make_tmp ("fingerprint-XXXXXX", &error);
  g_assert_no_error (error);
  g_autofree char *path = g_build_filename (dir, "input", NULL);

  for (guint i = 0; i < G_N_ELEMENTS (inputs); i++)
    {
      guint32 actual = 0;
      g_assert_true (g_file_set_contents (path, inputs[i], -1, &error));
      g_assert_no_error (error);
      g_assert_true (nuvashalauncher_curseforge_fingerprint_file (path, &actual, &error));
      g_assert_no_error (error);
      g_assert_cmpuint (actual, ==, 2824650221u);
    }
  g_remove (path);
  g_rmdir (dir);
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
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (NuvashaLauncherCurseforgeSearchResult) res =
    nuvashalauncher_curseforge_parse_search (root, &error);
  g_assert_no_error (error);
  g_assert_nonnull (res);
  /* Capped at CurseForge's 10,000 result limit. */
  g_assert_cmpuint (res->total_count, ==, NUVASHALAUNCHER_CURSEFORGE_MAX_RESULTS);
  g_assert_cmpuint (res->projects->len, ==, 1);

  NuvashaLauncherCurseforgeProject *p = g_ptr_array_index (res->projects, 0);
  g_assert_cmpuint (p->mod_id, ==, 238222);
  g_assert_cmpstr (p->name, ==, "Just Enough Items (JEI)");
  g_assert_cmpstr (p->author, ==, "mezz");

  g_autoptr (NuvashaLauncherCatalogProject) converted =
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
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (GPtrArray) files =
    nuvashalauncher_curseforge_parse_files (root, "1.12.2", "forge", &error);
  g_assert_no_error (error);
  g_assert_nonnull (files);
  /* Accepts untagged 1.12.2 (1001) and Forge 1.12.2 (1003), rejects Fabric (1002).
   * Sorted newest-first (by file_id descending when fileDate is absent). */
  g_assert_cmpuint (files->len, ==, 2);

  NuvashaLauncherCurseforgeFile *f0 = g_ptr_array_index (files, 0);
  g_assert_cmpuint (f0->file_id, ==, 1003);
  g_assert_null (f0->download_url); /* Blocked third-party download preserved as NULL */

  NuvashaLauncherCurseforgeFile *f1 = g_ptr_array_index (files, 1);
  g_assert_cmpuint (f1->file_id, ==, 1001);
  g_assert_cmpstr (f1->sha1, ==, "deadbeef");
  g_assert_cmpuint (f1->dependencies->len, ==, 1);
}

static void
test_html_sanitization (void)
{
  const char *raw =
    "<p onclick=\"alert(1)\">Hello</p>"
    "<a href=\"javascript:alert(1)\">bad</a>"
    "<svg onload=\"evil()\"></svg>"
    "<script>evil()</script>"
    "<iframe src=\"https://evil.example/x\"></iframe>"
    "<iframe src=\"https://www.youtube.com/embed/dQw4w9WgXcQ\"></iframe>";
  g_autofree char *clean = nuvashalauncher_curseforge_sanitize_html (raw);
  g_assert_null (strstr (clean, "<script"));
  g_assert_null (strstr (clean, "<svg"));
  g_assert_null (strstr (clean, "onclick"));
  g_assert_null (strstr (clean, "javascript:"));
  g_assert_null (strstr (clean, "evil.example"));
  g_assert_nonnull (strstr (clean, "Hello"));
  /* YouTube embeds are preserved for modrinth-project.c YouTube card rendering. */
  g_assert_nonnull (strstr (clean, "https://www.youtube.com/embed/dQw4w9WgXcQ"));
}

static void
test_streaming_fingerprint_file (void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp ("nuvasha-cf-fp-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (tmp_dir, "big.bin", NULL);
  /* Larger than the 64 KiB streaming chunk size so multi-chunk streaming is exercised. */
  gsize len = 150000;
  g_autofree guint8 *buf = g_malloc (len);
  for (gsize i = 0; i < len; i++)
    buf[i] = (guint8) ((i % 7 == 0) ? ' ' : (i % 13 == 0 ? '\n' : ('A' + (i % 26))));

  g_autoptr (GError) error = NULL;
  g_assert_true (g_file_set_contents (path, (const char *) buf, (gssize) len, &error));
  g_assert_no_error (error);

  const guint32 expected = 2221985336u; /* From the original in-memory implementation. */
  guint32 actual = 0;
  g_assert_true (nuvashalauncher_curseforge_fingerprint_file (path, &actual, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (actual, ==, expected);

  g_remove (path);
  g_rmdir (tmp_dir);
}

static void
test_files_date_sort_and_loader_compat (void)
{
  const char *json =
    "{"
    "  \"data\": ["
    "    {"
    "      \"id\": 3001,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Older Fabric\","
    "      \"fileName\": \"mod-old.jar\","
    "      \"fileDate\": \"2024-01-01T00:00:00Z\","
    "      \"downloadCount\": 10,"
    "      \"downloadUrl\": \"https://edge.forgecdn.net/old.jar\","
    "      \"gameVersions\": [\"1.20.1\", \"Fabric\"]"
    "    },"
    "    {"
    "      \"id\": 3002,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Newer Fabric\","
    "      \"fileName\": \"mod-new.jar\","
    "      \"fileDate\": \"2025-06-15T12:30:00Z\","
    "      \"downloadCount\": 500,"
    "      \"downloadUrl\": \"https://edge.forgecdn.net/new.jar\","
    "      \"gameVersions\": [\"1.20.1\", \"Fabric\"]"
    "    },"
    "    {"
    "      \"id\": 3003,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Forge 1.20.1\","
    "      \"fileName\": \"mod-forge.jar\","
    "      \"fileDate\": \"2025-05-01T00:00:00Z\","
    "      \"downloadUrl\": \"https://edge.forgecdn.net/forge.jar\","
    "      \"gameVersions\": [\"1.20.1\", \"Forge\"]"
    "    },"
    "    {"
    "      \"id\": 3004,"
    "      \"modId\": 238222,"
    "      \"displayName\": \"Control Char\","
    "      \"fileName\": \"bad\\nname.jar\","
    "      \"fileDate\": \"2025-07-01T00:00:00Z\","
    "      \"downloadUrl\": \"https://edge.forgecdn.net/bad.jar\","
    "      \"gameVersions\": [\"1.20.1\", \"Fabric\"]"
    "    }"
    "  ]"
    "}";

  g_autoptr (GError) error = NULL;
  /* Quilt accepts Fabric mods; control-char filename (3004) rejected; newest-first sort puts 3002 before 3001. */
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (GPtrArray) quilt_files =
    nuvashalauncher_curseforge_parse_files (root, "1.20.1", "quilt", &error);
  g_assert_no_error (error);
  g_assert_nonnull (quilt_files);
  g_assert_cmpuint (quilt_files->len, ==, 2);
  NuvashaLauncherCurseforgeFile *f0 = g_ptr_array_index (quilt_files, 0);
  NuvashaLauncherCurseforgeFile *f1 = g_ptr_array_index (quilt_files, 1);
  g_assert_cmpuint (f0->file_id, ==, 3002);
  g_assert_cmpuint (f1->file_id, ==, 3001);
  g_assert_true (f0->has_published_usec);
  g_assert_cmpuint (f0->downloads, ==, 500);

  g_autoptr (NuvashaLauncherCatalogVersion) v =
    nuvashalauncher_curseforge_file_to_modrinth_version (f0);
  g_assert_cmpint (v->provider, ==, NUVASHALAUNCHER_PROVIDER_CURSEFORGE);
  g_assert_null (v->version_number);
  g_assert_cmpstr (v->date_published, ==, "2025-06-15T12:30:00Z");
  g_assert_true (v->has_published_usec);
  g_assert_cmpuint (v->downloads, ==, 500);

  /* NeoForge on 1.20.1 accepts Forge mods. */
  g_autoptr (GPtrArray) nf_files =
    nuvashalauncher_curseforge_parse_files (root, "1.20.1", "neoforge", &error);
  g_assert_no_error (error);
  g_assert_nonnull (nf_files);
  g_assert_cmpuint (nf_files->len, ==, 1);
  g_assert_cmpuint (((NuvashaLauncherCurseforgeFile *) g_ptr_array_index (nf_files, 0))->file_id, ==, 3003);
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
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (GPtrArray) files =
    nuvashalauncher_curseforge_parse_files (root, NULL, NULL, &error);
  g_assert_no_error (error);
  g_assert_nonnull (files);
  /* Unsafe ../evil.jar must be skipped. */
  g_assert_cmpuint (files->len, ==, 1);

  NuvashaLauncherCurseforgeFile *f = g_ptr_array_index (files, 0);
  g_autoptr (NuvashaLauncherCatalogVersion) v =
    nuvashalauncher_curseforge_file_to_modrinth_version (f);
  g_assert_nonnull (v);
  g_assert_cmpstr (v->version_id, ==, "2001");
  g_assert_cmpstr (v->project_id, ==, "238222");
  g_assert_cmpstr (v->version_type, ==, "beta");
  g_assert_cmpuint (v->files->len, ==, 1);
  NuvashaLauncherCatalogFile *mf = g_ptr_array_index (v->files, 0);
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
test_parse_fingerprints (void)
{
  const char *json =
    "{\"data\":{\"exactMatches\":[null,{},"
    "{\"file\":false},{\"file\":{\"id\":1e100,\"fileName\":\"invalid.jar\"}},"
    "{\"file\":{\"id\":123,\"modId\":42,\"fileName\":\"mod.jar\",\"fileFingerprint\":99}}]}}";
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (GPtrArray) matches =
    nuvashalauncher_curseforge_parse_fingerprints (root, &error);

  g_assert_no_error (error);
  g_assert_cmpuint (matches->len, ==, 1);
  NuvashaLauncherCurseforgeFingerprintMatch *match = g_ptr_array_index (matches, 0);
  g_assert_cmpuint (match->mod_id, ==, 42);
  g_assert_cmpuint (match->file->file_id, ==, 123);
  g_assert_cmpuint (match->fingerprint, ==, 99);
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
  g_autoptr (JsonNode) root = json_from_string (json, NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) cats = nuvashalauncher_curseforge_parse_categories (root, 6, &error);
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

static void
test_class_id_routing (void)
{
  g_assert_cmpstr (nuvashalauncher_curseforge_folder_for_class_id (6), ==, "mods");
  g_assert_cmpstr (nuvashalauncher_curseforge_folder_for_class_id (12), ==, "resourcepacks");
  g_assert_cmpstr (nuvashalauncher_curseforge_folder_for_class_id (6552), ==, "shaderpacks");
  g_assert_cmpstr (nuvashalauncher_curseforge_folder_for_class_id (6945), ==, "datapacks");
  g_assert_cmpstr (nuvashalauncher_curseforge_folder_for_class_id (99999), ==, "mods");

  g_assert_cmpint (nuvashalauncher_curseforge_content_type_for_class_id (6), ==, NUVASHALAUNCHER_CONTENT_MOD);
  g_assert_cmpint (nuvashalauncher_curseforge_content_type_for_class_id (12), ==, NUVASHALAUNCHER_CONTENT_RESOURCE_PACK);
  g_assert_cmpint (nuvashalauncher_curseforge_content_type_for_class_id (6552), ==, NUVASHALAUNCHER_CONTENT_SHADER_PACK);
  g_assert_cmpint (nuvashalauncher_curseforge_content_type_for_class_id (6945), ==, NUVASHALAUNCHER_CONTENT_DATAPACK);
  g_assert_cmpint (nuvashalauncher_curseforge_content_type_for_class_id (0), ==, NUVASHALAUNCHER_CONTENT_MOD);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/curseforge/class-id-routing", test_class_id_routing);
  g_test_add_func ("/curseforge/murmur2", test_murmur2_fingerprint);
  g_test_add_func ("/curseforge/legacy-mc-version", test_legacy_mc_version_detection);
  g_test_add_func ("/curseforge/search-parse", test_search_parse_and_pagination_cap);
  g_test_add_func ("/curseforge/legacy-forge-files", test_legacy_forge_file_filtering_and_blocked_url);
  g_test_add_func ("/curseforge/html-sanitization", test_html_sanitization);
  g_test_add_func ("/curseforge/streaming-fingerprint", test_streaming_fingerprint_file);
  g_test_add_func ("/curseforge/date-sort-and-loader-compat", test_files_date_sort_and_loader_compat);
  g_test_add_func ("/curseforge/file-to-modrinth-and-unsafe-filename",
                   test_file_to_modrinth_version_and_unsafe_filename);
  g_test_add_func ("/curseforge/parse-fingerprints", test_parse_fingerprints);
  g_test_add_func ("/curseforge/parse-categories", test_parse_categories);
  return g_test_run ();
}
