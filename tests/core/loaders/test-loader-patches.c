/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "instance/instance.h"
#include "loaders/loader-patches.h"
#include "loaders/loaders.h"
#include "minecraft/minecraft-resolve.h"
#include "minecraft/minecraft-versions.h"

#include <glib/gstdio.h>
#include <string.h>

static void
test_custom_loader_enum (void)
{
  NuvashaLauncherLoader parsed = NUVASHALAUNCHER_LOADER_VANILLA;

  g_assert_cmpstr (nuvashalauncher_loader_to_string (NUVASHALAUNCHER_LOADER_CUSTOM), ==, "custom");
  g_assert_true (nuvashalauncher_loader_from_string ("custom", &parsed));
  g_assert_cmpint (parsed, ==, NUVASHALAUNCHER_LOADER_CUSTOM);
  g_assert_true (nuvashalauncher_loader_is_supported (NUVASHALAUNCHER_LOADER_CUSTOM));
  g_assert_cmpstr (nuvashalauncher_loader_display_name (NUVASHALAUNCHER_LOADER_CUSTOM), ==, "Custom");
}

static void
test_prism_patch_parse_and_apply (void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp ("nuvasha-patches-test-XXXXXX", NULL);
  g_assert_nonnull (tmp_dir);

  g_autofree char *patches_dir = g_build_filename (tmp_dir, "patches", NULL);
  g_autofree char *libs_dir = g_build_filename (tmp_dir, "libraries", NULL);
  g_assert_cmpint (g_mkdir_with_parents (patches_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (libs_dir, 0755), ==, 0);

  /* Create a dummy local library jar. */
  g_autofree char *local_jar = g_build_filename (libs_dir, "cleanroom-local-1.0.jar", NULL);
  g_assert_true (g_file_set_contents (local_jar, "PK", 2, NULL));

  /* Write a Prism-style Cleanroom patch. */
  const char *patch_json =
    "{"
    "  \"formatVersion\": 1,"
    "  \"uid\": \"com.cleanroommc.cleanroom\","
    "  \"name\": \"Cleanroom\","
    "  \"version\": \"0.3.20-alpha\","
    "  \"mainClass\": \"top.outlands.foundation.boot.Launcher\","
    "  \"compatibleJavaMajors\": [21, 22],"
    "  \"+tweakers\": [\"net.minecraftforge.fml.common.launcher.FMLTweaker\"],"
    "  \"arguments\": {\"jvm\": [\"-Dstandard=true\"]},"
    "  \"+jvmArgs\": [null, {}, 4, \"\", \"-Dcleanroom.test=true\"],"
    "  \"libraries\": ["
    "    {"
    "      \"name\": \"com.cleanroommc:cleanroom:0.3.20-alpha\","
    "      \"url\": \"https://repo.cleanroommc.com/releases\""
    "    },"
    "    {"
    "      \"name\": \"com.example:cleanroom-local:1.0\","
    "      \"MMC-hint\": \"local\","
    "      \"MMC-filename\": \"cleanroom-local-1.0.jar\""
    "    }"
    "  ]"
    "}";

  g_autofree char *patch_path = g_build_filename (patches_dir, "com.cleanroommc.cleanroom.json", NULL);
  g_assert_true (g_file_set_contents (patch_path, patch_json, -1, NULL));

  /* Base vanilla 1.12.2-like version description. */
  const char *vanilla_json =
    "{"
    "  \"id\": \"1.12.2\","
    "  \"type\": \"release\","
    "  \"mainClass\": \"net.minecraft.client.main.Main\","
    "  \"minecraftArguments\": \"--username ${auth_player_name}\","
    "  \"javaVersion\": { \"component\": \"jre-legacy\", \"majorVersion\": 8 },"
    "  \"libraries\": []"
    "}";

  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) vanilla =
    nuvashalauncher_version_description_new_from_json (vanilla_json, -1, &error);
  g_assert_no_error (error);
  g_assert_nonnull (vanilla);

  /* Verify patches listing. */
  g_autoptr (GPtrArray) patches = nuvashalauncher_loader_patches_list (tmp_dir);
  g_assert_cmpuint (patches->len, ==, 1);
  NuvashaLauncherPatchInfo *info = g_ptr_array_index (patches, 0);
  g_assert_cmpstr (info->uid, ==, "com.cleanroommc.cleanroom");
  g_assert_cmpstr (info->name, ==, "Cleanroom");
  g_assert_cmpstr (info->version, ==, "0.3.20-alpha");

  /* Apply patches onto vanilla. */
  g_autoptr (NuvashaLauncherVersionDescription) merged =
    nuvashalauncher_loader_patches_apply (vanilla, tmp_dir, &error);
  g_assert_no_error (error);
  g_assert_nonnull (merged);

  g_assert_cmpstr (merged->main_class, ==, "top.outlands.foundation.boot.Launcher");
  g_assert_nonnull (merged->java_version);
  g_assert_cmpint (merged->java_version->major_version, ==, 21);

  /* Verify resolved library files include both remote Maven and local jar. */
  g_autoptr (NuvashaLauncherRuleContext) ctx = nuvashalauncher_rule_context_new ();
  g_autoptr (GPtrArray) files =
    nuvashalauncher_resolve_library_files (merged, ctx, "/tmp/shared-libs");
  g_assert_cmpuint (files->len, ==, 2);

  NuvashaLauncherResolveFile *remote = g_ptr_array_index (files, 0);
  g_assert_cmpstr (remote->url, ==,
                   "https://repo.cleanroommc.com/releases/com/cleanroommc/cleanroom/0.3.20-alpha/cleanroom-0.3.20-alpha.jar");

  NuvashaLauncherResolveFile *local = g_ptr_array_index (files, 1);
  g_assert_null (local->url);
  g_assert_cmpstr (local->path, ==, local_jar);

  /* Verify game arguments contain the tweaker and JVM args contain +jvmArgs. */
  g_autoptr (GPtrArray) game_args = nuvashalauncher_resolve_game_arguments (merged, ctx);
  gboolean found_tweaker = FALSE;
  for (guint i = 0; i + 1 < game_args->len; i++)
    {
      if (g_strcmp0 (g_ptr_array_index (game_args, i), "--tweakClass") == 0 &&
          g_strcmp0 (g_ptr_array_index (game_args, i + 1),
                     "net.minecraftforge.fml.common.launcher.FMLTweaker") == 0)
        found_tweaker = TRUE;
    }
  g_assert_true (found_tweaker);

  g_autoptr (GPtrArray) jvm_args = nuvashalauncher_resolve_jvm_arguments (merged, ctx);
  g_assert_cmpuint (jvm_args->len, ==, 2);
  g_assert_cmpstr (g_ptr_array_index (jvm_args, 0), ==, "-Dstandard=true");
  g_assert_cmpstr (g_ptr_array_index (jvm_args, 1), ==, "-Dcleanroom.test=true");

  g_autofree char *second = g_build_filename (patches_dir, "second.json", NULL);
  g_assert_true (g_file_set_contents (second,
    "{\"uid\":\"second\",\"name\":\"Second\",\"compatibleJavaMajors\":[22,23]}", -1, &error));
  g_autoptr (NuvashaLauncherVersionDescription) common =
    nuvashalauncher_loader_patches_apply (vanilla, tmp_dir, &error);
  g_assert_no_error (error);
  g_assert_nonnull (common);
  g_assert_cmpint (common->java_version->major_version, ==, 22);
  g_assert_true (g_file_set_contents (second,
    "{\"uid\":\"second\",\"name\":\"Second\",\"compatibleJavaMajors\":[17]}", -1, &error));
  g_assert_null (nuvashalauncher_loader_patches_apply (vanilla, tmp_dir, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_assert_nonnull (strstr (error->message, "Cleanroom"));
  g_assert_nonnull (strstr (error->message, "Second"));
  g_clear_error (&error);
  g_remove (second);
  g_remove (patch_path);
  g_autofree char *mixed = g_build_filename (patches_dir, "my.patch.JsON", NULL);
  g_assert_true (g_file_set_contents (mixed, "{}", -1, &error));
  g_assert_no_error (error);
  g_autoptr (GPtrArray) fallback = nuvashalauncher_loader_patches_list (tmp_dir);
  g_assert_cmpuint (fallback->len, ==, 1);
  NuvashaLauncherPatchInfo *item = g_ptr_array_index (fallback, 0);
  g_assert_cmpstr (item->uid, ==, "my.patch");
  /* Broken patches remain visible for repair, but cannot be launched. */
  g_assert_true (g_file_set_contents (mixed, "{", -1, &error));
  g_autoptr (GPtrArray) broken = nuvashalauncher_loader_patches_list (tmp_dir);
  g_assert_cmpuint (broken->len, ==, 1);
  g_assert_null (nuvashalauncher_loader_patches_apply (vanilla, tmp_dir, &error));
  g_assert_nonnull (error);
  g_remove (mixed);
  g_remove (local_jar);
  g_rmdir (patches_dir);
  g_rmdir (libs_dir);
  g_rmdir (tmp_dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/loaders/custom-enum", test_custom_loader_enum);
  g_test_add_func ("/loaders/prism-patch-parse-and-apply", test_prism_patch_parse_and_apply);
  return g_test_run ();
}
