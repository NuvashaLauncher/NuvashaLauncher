/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "test-modpack-common.h"

#include "modpack/modpack-curseforge.h"
#include "modpack/modpack-prism.h"
#include "util/fs.h"

#include <glib.h>
#include <string.h>

static void
test_cf_manifest_loader_normalization (void)
{
  g_autoptr (GError) error = NULL;

  /* Forge 1.20.1 gets "<mc>-" prefix for Nuvasha's internal format. */
  const char *forge_json =
    "{"
    "  \"manifestType\": \"minecraftModpack\","
    "  \"manifestVersion\": 1,"
    "  \"name\": \"Forge Pack\","
    "  \"version\": \"2.0\","
    "  \"author\": \"Alice\","
    "  \"overrides\": \"custom_overrides\","
    "  \"minecraft\": {"
    "    \"version\": \"1.20.1\","
    "    \"recommendedRam\": 4096,"
    "    \"modLoaders\": ["
    "      { \"id\": \"forge-47.1.0\", \"primary\": false },"
    "      { \"id\": \"forge-47.2.0\", \"primary\": true }"
    "    ]"
    "  },"
    "  \"files\": ["
    "    { \"projectID\": 238222, \"fileID\": 5101366, \"required\": true },"
    "    { \"projectID\": 306612, \"fileID\": 5200000, \"required\": false }"
    "  ]"
    "}";

  g_autoptr (NuvashaLauncherCfModpack) forge =
    nuvashalauncher_cf_modpack_parse_manifest (forge_json, &error);
  g_assert_no_error (error);
  g_assert_nonnull (forge);
  g_assert_cmpstr (forge->name, ==, "Forge Pack");
  g_assert_cmpstr (forge->version, ==, "2.0");
  g_assert_cmpstr (forge->author, ==, "Alice");
  g_assert_cmpstr (forge->overrides_dir, ==, "custom_overrides");
  g_assert_cmpstr (forge->minecraft_version, ==, "1.20.1");
  g_assert_cmpint (forge->loader, ==, NUVASHALAUNCHER_LOADER_FORGE);
  g_assert_cmpstr (forge->loader_version, ==, "1.20.1-47.2.0");
  g_assert_cmpuint (forge->recommended_ram, ==, 4096);
  g_assert_cmpuint (forge->files->len, ==, 2);

  g_autoptr (GPtrArray) available = g_ptr_array_new ();
  guint optional = 0;
  g_assert_false (nuvashalauncher_cf_modpack_check_files (forge, available, &optional, &error));
  g_assert_nonnull (strstr (error->message, "5101366"));
  g_clear_error (&error);
  NuvashaLauncherCurseforgeFile required = {
    .file_id = 5101366, .mod_id = 238222, .file_name = "mod.jar", .download_url = "https://example.org/mod.jar"
  };
  g_ptr_array_add (available, &required);
  optional = 0;
  g_assert_true (nuvashalauncher_cf_modpack_check_files (forge, available, &optional, &error));
  g_assert_cmpuint (optional, ==, 1);
  g_assert_cmpuint (available->len, ==, 1);

  NuvashaLauncherCfModpackFile *f0 = g_ptr_array_index (forge->files, 0);
  g_assert_cmpuint (f0->project_id, ==, 238222);
  g_assert_cmpuint (f0->file_id, ==, 5101366);
  g_assert_true (f0->required);
  NuvashaLauncherCfModpackFile *f1 = g_ptr_array_index (forge->files, 1);
  g_assert_false (f1->required);

  /* Only NeoForge for 1.20.1 needs the Minecraft version prefix. */
  const struct {
    const char *game;
    const char *id;
    NuvashaLauncherLoader loader;
    const char *version;
  } cases[] = {
    { "1.20.1", "neoforge-47.1.106", NUVASHALAUNCHER_LOADER_NEOFORGE, "1.20.1-47.1.106" },
    { "1.21.1", "neoforge-21.1.72", NUVASHALAUNCHER_LOADER_NEOFORGE, "21.1.72" },
    { "1.20.4", "fabric-0.15.11", NUVASHALAUNCHER_LOADER_FABRIC, "0.15.11" },
    { "1.20.1", "quilt-0.25.0", NUVASHALAUNCHER_LOADER_QUILT, "0.25.0" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *json = g_strdup_printf (
        "{\"manifestType\":\"minecraftModpack\",\"name\":\"Pack\",\"minecraft\":{\"version\":\"%s\","
        "\"modLoaders\":[{\"id\":\"%s\",\"primary\":true}]}}", cases[i].game, cases[i].id);
      g_autoptr (NuvashaLauncherCfModpack) pack =
        nuvashalauncher_cf_modpack_parse_manifest (json, &error);
      g_assert_no_error (error);
      g_assert_nonnull (pack);
      g_assert_cmpint (pack->loader, ==, cases[i].loader);
      g_assert_cmpstr (pack->loader_version, ==, cases[i].version);
    }

  /* Missing minecraft.version is rejected. */
  const char *bad_json =
    "{\"manifestType\":\"minecraftModpack\",\"name\":\"NoMC\",\"minecraft\":{\"version\":\"\"}}";
  g_autoptr (NuvashaLauncherCfModpack) p_bad =
    nuvashalauncher_cf_modpack_parse_manifest (bad_json, &error);
  g_assert_null (p_bad);
  g_assert_nonnull (error);
  g_clear_error (&error);
}

static void
test_cf_export_roundtrip (void)
{
  g_autofree char *tmp = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (tmp, "inst", NULL);
  g_autofree char *mods_dir = g_build_filename (inst_dir, "mods", NULL);
  g_autofree char *cfg_dir = g_build_filename (inst_dir, "config", NULL);
  g_autofree char *dest_zip = g_build_filename (tmp, "out.zip", NULL);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir_with_parents (mods_dir, 0755), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (cfg_dir, 0755), ==, 0);

  g_autofree char *cf_jar = g_build_filename (mods_dir, "jei.jar", NULL);
  g_autofree char *local_jar = g_build_filename (mods_dir, "local.jar", NULL);
  g_autofree char *cfg_file = g_build_filename (cfg_dir, "test.toml", NULL);
  g_assert_true (g_file_set_contents (cf_jar, "cf-mod-bytes", -1, &error));
  g_assert_true (g_file_set_contents (local_jar, "local-mod-bytes", -1, &error));
  g_assert_true (g_file_set_contents (cfg_file, "key = true\n", -1, &error));

  /* Index jei.jar as a CurseForge mod. */
  NuvashaLauncherContentIndexEntry entry = { 0 };
  entry.filename = (char *) "jei.jar";
  entry.provider = (char *) "curseforge";
  entry.project_id = (char *) "238222";
  entry.version_id = (char *) "5101366";
  entry.project_name = (char *) "JEI <Test> & Co";
  entry.authors = (char *) "mezz";
  g_assert_true (index_update_now (inst_dir, NUVASHALAUNCHER_CONTENT_MOD, &entry, &error));
  g_assert_no_error (error);

  NuvashaLauncherCfExportParams params = {
    .name = "Exported Pack",
    .directory = inst_dir,
    .mc_version = "1.20.1",
    .loader = NUVASHALAUNCHER_LOADER_NEOFORGE,
    .loader_version = "1.20.1-47.1.106",
    .memory_mib = 3072,
    .pack_version = "1.2.3",
    .author = "Tester",
  };
  g_assert_true (nuvashalauncher_cf_modpack_export_zip_params (&params, dest_zip, NULL, &error));
  g_assert_no_error (error);
  g_assert_true (nuvashalauncher_modpack_is_curseforge_zip (dest_zip));

  /* Read back the exported zip manifest. */
  g_autoptr (NuvashaLauncherCfModpack) parsed =
    nuvashalauncher_cf_modpack_read_zip (dest_zip, &error);
  g_assert_no_error (error);
  g_assert_nonnull (parsed);
  g_assert_cmpstr (parsed->name, ==, "Exported Pack");
  g_assert_cmpstr (parsed->version, ==, "1.2.3");
  g_assert_cmpstr (parsed->author, ==, "Tester");
  g_assert_cmpstr (parsed->minecraft_version, ==, "1.20.1");
  g_assert_cmpint (parsed->loader, ==, NUVASHALAUNCHER_LOADER_NEOFORGE);
  g_assert_cmpstr (parsed->loader_version, ==, "1.20.1-47.1.106");
  g_assert_cmpuint (parsed->recommended_ram, ==, 3072);
  g_assert_cmpuint (parsed->files->len, ==, 1);

  NuvashaLauncherCfModpackFile *f = g_ptr_array_index (parsed->files, 0);
  g_assert_cmpuint (f->project_id, ==, 238222);
  g_assert_cmpuint (f->file_id, ==, 5101366);

  /* Extract overrides and verify local.jar + config/test.toml were bundled, while jei.jar was not. */
  g_autofree char *extract_dir = g_build_filename (tmp, "extracted", NULL);
  g_assert_true (nuvashalauncher_cf_modpack_extract_overrides_collect (
    dest_zip, parsed->overrides_dir, extract_dir, NULL, &error));
  g_assert_no_error (error);

  g_autofree char *ext_local = g_build_filename (extract_dir, "mods", "local.jar", NULL);
  g_autofree char *ext_jei = g_build_filename (extract_dir, "mods", "jei.jar", NULL);
  g_autofree char *ext_cfg = g_build_filename (extract_dir, "config", "test.toml", NULL);
  g_assert_true (g_file_test (ext_local, G_FILE_TEST_IS_REGULAR));
  g_assert_false (g_file_test (ext_jei, G_FILE_TEST_EXISTS));
  g_assert_true (g_file_test (ext_cfg, G_FILE_TEST_IS_REGULAR));

  remove_recursive (tmp);
}

static void
prism_result_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  GAsyncResult **completed = data;
  *completed = g_object_ref (result);
}

enum
{
  PRISM_TEST_ASYNC = 1,
  PRISM_TEST_ROOT = 2
};

static void
test_prism_zip_import (gconstpointer data)
{
  g_autofree char *tmp = make_tmp_dir ();
  g_autofree char *data_dir = g_build_filename (tmp, "data", NULL);
  g_autofree char *instances_root = g_build_filename (data_dir, "instances", NULL);
  g_autofree char *zip_path = g_build_filename (tmp, "prism-export.zip", NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherInstanceManager) manager = manager_new (data_dir);

  g_assert_false (nuvashalauncher_modpack_is_prism_zip (zip_path));
  g_assert_false (nuvashalauncher_modpack_is_curseforge_zip (zip_path));
  g_assert_null (nuvashalauncher_modpack_import_prism_zip (
    manager, zip_path, instances_root, &error));
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_ARCHIVE);
  g_clear_error (&error);

  const char *mmc_pack =
    "{"
    "  \"formatVersion\": 1,"
    "  \"components\": ["
    "    { \"uid\": \"net.minecraft\", \"version\": \"1.20.1\" },"
    "    { \"uid\": \"net.neoforged\", \"version\": \"47.1.106\" }"
    "  ]"
    "}";
  const char *instance_cfg =
    "[General]\n"
    "name=Prism Exported Pack\n"
    "OverrideMemory=true\n"
    "ManagedPackType=modrinth\n"
    "ManagedPackName=Test Collection\n"
    "ManagedPackID=collection\n"
    "ManagedPackVersionID=v1\n"
    "ManagedPackVersionName=First release\n"
    "MaxMemAlloc=9999999\n"
    "OverrideJavaArgs=true\n"
    "JvmArgs=-XX:+UseG1GC\n";
  const char *pw_toml =
    "name = \"JEI\"\n"
    "filename = \"jei.jar\"\n"
    "[download]\n"
    "url = \"https://edge.forgecdn.net/jei.jar\"\n"
    "hash-format = \"sha1\"\n"
    "hash = \"deadbeef\"\n"
    "[update.curseforge]\n"
    "project-id = 238222\n"
    "file-id = 5101366\n";

  ZipEntry entries[] = {
    { "MyPack/mmc-pack.json", mmc_pack, strlen (mmc_pack), AE_IFREG, NULL },
    { "MyPack/instance.cfg", instance_cfg, strlen (instance_cfg), AE_IFREG, NULL },
    { "MyPack/minecraft/mods/jei.jar", "jarbytes", 8, AE_IFREG, NULL },
    { "MyPack/minecraft/mods/.index/jei.pw.toml", pw_toml, strlen (pw_toml), AE_IFREG, NULL },
    { "MyPack/minecraft/options.txt", "fov:80\n", 7, AE_IFREG, NULL },
  };
  if (GPOINTER_TO_INT (data) & PRISM_TEST_ROOT)
    for (guint i = 0; i < G_N_ELEMENTS (entries); i++)
      entries[i].name += strlen ("MyPack/");
  zip_write (zip_path, entries, G_N_ELEMENTS (entries));

  g_assert_true (nuvashalauncher_modpack_is_prism_zip (zip_path));
  g_assert_false (nuvashalauncher_modpack_is_curseforge_zip (zip_path));

  g_autofree char *sentinel = g_build_filename (instances_root, "keep.txt", NULL);
  g_assert_cmpint (g_mkdir_with_parents (instances_root, 0700), ==, 0);
  g_assert_true (g_file_set_contents (sentinel, "existing", -1, &error));
  nuvashalauncher_modpack_set_content_limit (1);
  g_assert_null (nuvashalauncher_modpack_import_prism_zip (manager, zip_path, instances_root, &error));
  nuvashalauncher_modpack_set_content_limit (0);
  g_assert_nonnull (strstr (error->message, "limit"));
  g_clear_error (&error);
  g_assert_cmpuint (manager_count (manager), ==, 0);
  g_autoptr (GDir) remaining = g_dir_open (instances_root, 0, &error);
  g_assert_cmpstr (g_dir_read_name (remaining), ==, "keep.txt");
  g_assert_null (g_dir_read_name (remaining));

  g_autoptr (NuvashaLauncherInstance) inst = NULL;
  if (GPOINTER_TO_INT (data) & PRISM_TEST_ASYNC)
    {
      for (guint pass = 0; pass < 2; pass++)
        {
          g_autoptr (GCancellable) cancel = g_cancellable_new ();
          g_autoptr (GAsyncResult) completed = NULL;
          if (pass == 0)
            g_cancellable_cancel (cancel);
          nuvashalauncher_modpack_import_prism_zip_async (
            manager, zip_path, instances_root, cancel, prism_result_ready, &completed);
          while (completed == NULL)
            g_main_context_iteration (NULL, TRUE);
          inst = nuvashalauncher_modpack_import_prism_zip_finish (manager, completed, &error);
          if (pass == 0)
            {
              g_assert_null (inst);
              g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
              g_clear_error (&error);
              g_assert_cmpuint (manager_count (manager), ==, 0);
            }
        }
    }
  else
    inst = nuvashalauncher_modpack_import_prism_zip (manager, zip_path, instances_root, &error);
  g_assert_no_error (error);
  g_assert_nonnull (inst);

  g_autofree char *name = NULL;
  g_autofree char *mc_ver = NULL;
  g_autofree char *loader_ver = NULL;
  g_autofree char *jvm_args = NULL;
  g_autofree char *dir = NULL;
  NuvashaLauncherLoader loader = NUVASHALAUNCHER_LOADER_VANILLA;
  guint mem = 0;

  g_object_get (inst,
                "name", &name,
                "minecraft-version", &mc_ver,
                "loader", &loader,
                "loader-version", &loader_ver,
                "memory-mib", &mem,
                "jvm-args", &jvm_args,
                "directory", &dir,
                NULL);

  g_assert_cmpstr (name, ==, "Prism Exported Pack");
  g_assert_cmpstr (mc_ver, ==, "1.20.1");
  g_assert_cmpint (loader, ==, NUVASHALAUNCHER_LOADER_NEOFORGE);
  g_assert_cmpstr (loader_ver, ==, "1.20.1-47.1.106");
  /* Out-of-range MaxMemAlloc (9999999 > 1048576) must be ignored (stays 0). */
  g_assert_cmpuint (mem, ==, 0);
  g_assert_cmpstr (jvm_args, ==, "-XX:+UseG1GC");

  g_autofree char *opt_path = g_build_filename (dir, "options.txt", NULL);
  g_assert_true (g_file_test (opt_path, G_FILE_TEST_IS_REGULAR));

  g_autoptr (NuvashaLauncherModpackMetadata) meta = nuvashalauncher_modpack_metadata_read (dir);
  g_assert_nonnull (meta);
  g_assert_cmpstr (meta->provider, ==, "Modrinth");
  g_assert_cmpstr (meta->project_id, ==, "collection");
  g_assert_cmpstr (meta->version_id, ==, "v1");
  g_assert_cmpstr (meta->version_name, ==, "First release");

  /* .pw.toml must have been imported into Nuvasha's .index.json. */
  g_autoptr (GPtrArray) idx =
    nuvashalauncher_content_index_load_sync (dir, NUVASHALAUNCHER_CONTENT_MOD, &error);
  g_assert_no_error (error);
  g_assert_nonnull (idx);
  g_assert_cmpuint (idx->len, ==, 1);
  NuvashaLauncherContentIndexEntry *e = g_ptr_array_index (idx, 0);
  g_assert_cmpstr (e->filename, ==, "jei.jar");
  g_assert_cmpstr (e->provider, ==, "CurseForge");
  g_assert_cmpstr (e->project_id, ==, "238222");
  g_assert_cmpstr (e->version_id, ==, "5101366");

  remove_recursive (tmp);
}

static void
test_cf_manifest_limit (void)
{
  g_autofree char *tmp = make_tmp_dir ();
  g_autofree char *path = g_build_filename (tmp, "limit.zip", NULL);
  g_autoptr (GError) error = NULL;
  const char *json =
    "{\"manifestType\":\"minecraftModpack\",\"name\":\"Limit\",\"minecraft\":{\"version\":\"1.20.1\"}}";
  const gsize limit = 4 * 1024 * 1024;
  g_autofree char *text = g_strnfill (limit + 1, ' ');
  memcpy (text, json, strlen (json));
  ZipEntry entry = { "manifest.json", text, limit, AE_IFREG, NULL };

  zip_write (path, &entry, 1);
  g_autoptr (NuvashaLauncherCfModpack) pack = nuvashalauncher_cf_modpack_read_zip (path, &error);
  g_assert_no_error (error);
  g_assert_nonnull (pack);

  entry.size++;
  zip_write (path, &entry, 1);
  g_assert_null (nuvashalauncher_cf_modpack_read_zip (path, &error));
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_BOMB);
  remove_recursive (tmp);
}

static void
test_cf_hardening_and_atomic_export (void)
{
  g_autofree char *tmp = make_tmp_dir ();
  g_autofree char *zip_path = g_build_filename (tmp, "bad-override.zip", NULL);
  g_autofree char *extract_dir = g_build_filename (tmp, "ext", NULL);
  g_autoptr (GError) error = NULL;

  /* Reserved .index.json inside overrides/ must be rejected with ERROR_PATH. */
  const char *manifest =
    "{\"manifestType\":\"minecraftModpack\",\"name\":\"Bad\",\"minecraft\":{\"version\":\"1.20.1\"}}";
  const ZipEntry bad_entries[] = {
    { "manifest.json", manifest, strlen (manifest), AE_IFREG, NULL },
    { "overrides/mods/.index.json", "{}", 2, AE_IFREG, NULL },
  };
  zip_write (zip_path, bad_entries, G_N_ELEMENTS (bad_entries));
  g_assert_false (nuvashalauncher_cf_modpack_extract_overrides_collect (zip_path, "overrides", extract_dir, NULL, &error));
  g_assert_error (error, NUVASHALAUNCHER_MODPACK_ERROR, NUVASHALAUNCHER_MODPACK_ERROR_PATH);
  g_clear_error (&error);

  /* Atomic export preserves existing destination file when cancelled. */
  g_autofree char *inst_dir = g_build_filename (tmp, "inst", NULL);
  g_autofree char *mods_dir = g_build_filename (inst_dir, "mods", NULL);
  g_autofree char *dest_zip = g_build_filename (inst_dir, "existing.zip", NULL);
  g_assert_cmpint (g_mkdir_with_parents (mods_dir, 0755), ==, 0);
  g_assert_true (g_file_set_contents (dest_zip, "keep-me", -1, &error));

  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  g_cancellable_cancel (cancel);
  NuvashaLauncherCfExportParams params = {
    .name = "CancelTest",
    .directory = inst_dir,
    .mc_version = "1.20.1",
    .loader = NUVASHALAUNCHER_LOADER_VANILLA,
  };
  g_assert_false (nuvashalauncher_cf_modpack_export_zip_params (&params, dest_zip, cancel, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error (&error);

  g_autofree char *preserved = NULL;
  g_assert_true (g_file_get_contents (dest_zip, &preserved, NULL, &error));
  g_assert_cmpstr (preserved, ==, "keep-me");

  const char *private_files[] = { "servers.dat", "servers.dat_old", "natives", ".hidden" };
  for (guint i = 0; i < G_N_ELEMENTS (private_files); i++)
    {
      g_autofree char *path = g_build_filename (inst_dir, private_files[i], NULL);
      g_assert_true (g_file_set_contents (path, "private", -1, &error));
    }

  /* Stale .index.json size mismatch falls back to overrides/ instead of manifest.json. */
  g_autofree char *cf_jar = g_build_filename (mods_dir, "modified.jar", NULL);
  g_assert_true (g_file_set_contents (cf_jar, "modified-bytes-longer", -1, &error));
  NuvashaLauncherContentIndexEntry entry = { 0 };
  entry.filename = (char *) "modified.jar";
  entry.size = 5; /* does not match on-disk length */
  entry.provider = (char *) "CurseForge";
  entry.project_id = (char *) "238222";
  entry.version_id = (char *) "5101366";
  g_assert_true (index_update_now (inst_dir, NUVASHALAUNCHER_CONTENT_MOD, &entry, &error));

  g_assert_true (nuvashalauncher_cf_modpack_export_zip_params (&params, dest_zip, NULL, &error));
  g_assert_no_error (error);
  g_autoptr (NuvashaLauncherCfModpack) parsed = nuvashalauncher_cf_modpack_read_zip (dest_zip, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (parsed->files->len, ==, 0);

  g_autofree char *ext2 = g_build_filename (tmp, "ext2", NULL);
  g_assert_true (nuvashalauncher_cf_modpack_extract_overrides_collect (dest_zip, "overrides", ext2, NULL, &error));
  g_autofree char *ext_mod = g_build_filename (ext2, "mods", "modified.jar", NULL);
  g_autofree char *ext_self = g_build_filename (ext2, "existing.zip", NULL);
  g_assert_true (g_file_test (ext_mod, G_FILE_TEST_IS_REGULAR));
  /* Self-inclusion guard: dest_zip inside inst_dir was NOT bundled into overrides/. */
  g_assert_false (g_file_test (ext_self, G_FILE_TEST_EXISTS));
  for (guint i = 0; i < G_N_ELEMENTS (private_files); i++)
    {
      g_autofree char *path = g_build_filename (ext2, private_files[i], NULL);
      g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
    }

  remove_recursive (tmp);
}

static void
on_cf_test_progress (guint64 done, guint64 total, const char *detail G_GNUC_UNUSED, gpointer user_data)
{
  guint *calls = user_data;
  (*calls)++;
  g_assert_cmpuint (done, <=, total);
}

static void
test_cf_extract_collect_and_progress (void)
{
  g_autofree char *tmp = make_tmp_dir ();
  g_autofree char *inst_dir = g_build_filename (tmp, "inst", NULL);
  g_autofree char *cfg_dir = g_build_filename (inst_dir, "config", NULL);
  g_autofree char *dest_zip = g_build_filename (tmp, "prog.zip", NULL);
  g_autofree char *ext_dir = g_build_filename (tmp, "ext", NULL);
  g_autoptr (GError) error = NULL;

  g_assert_cmpint (g_mkdir_with_parents (cfg_dir, 0755), ==, 0);
  g_autofree char *cfg_file = g_build_filename (cfg_dir, "a.toml", NULL);
  g_assert_true (g_file_set_contents (cfg_file, "x=1\n", -1, &error));

  guint progress_calls = 0;
  NuvashaLauncherCfExportParams params = {
    .name = "ProgPack",
    .directory = inst_dir,
    .mc_version = "1.20.1",
    .loader = NUVASHALAUNCHER_LOADER_VANILLA,
    .progress = on_cf_test_progress,
    .progress_data = &progress_calls,
  };
  g_assert_true (nuvashalauncher_cf_modpack_export_zip_params (&params, dest_zip, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpuint (progress_calls, >=, 2);

  g_autoptr (GPtrArray) extracted = NULL;
  g_assert_true (nuvashalauncher_cf_modpack_extract_overrides_collect (
    dest_zip, "overrides", ext_dir, &extracted, &error));
  g_assert_no_error (error);
  g_assert_nonnull (extracted);
  g_assert_cmpuint (extracted->len, ==, 1);
  g_assert_cmpstr ((const char *) g_ptr_array_index (extracted, 0), ==, "config/a.toml");

  remove_recursive (tmp);
}

static void
test_cf_owned_paths (void)
{
  NuvashaLauncherCurseforgeFile mod = { .file_name = "a.jar", .mod_id = 1 };
  NuvashaLauncherCurseforgeFile pack = { .file_name = "b.zip", .mod_id = 2 };
  guint blocked = 0;
  g_assert_false (nuvashalauncher_cf_modpack_can_download (&mod, &blocked));
  NuvashaLauncherCurseforgeFile unnamed = { .download_url = "https://example.org/mod" };
  g_assert_false (nuvashalauncher_cf_modpack_can_download (&unnamed, &blocked));
  g_assert_cmpuint (blocked, ==, 2);

  g_autoptr (GPtrArray) files = g_ptr_array_new ();
  g_ptr_array_add (files, &mod);
  g_ptr_array_add (files, &pack);
  g_ptr_array_add (files, &mod);
  g_autoptr (GPtrArray) overrides = g_ptr_array_new ();
  g_ptr_array_add (overrides, "mods/a.jar");
  g_ptr_array_add (overrides, "config/example.txt");
  g_autoptr (GHashTable) classes = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_hash_table_insert (classes, GUINT_TO_POINTER (2), GUINT_TO_POINTER (12));

  g_autoptr (GPtrArray) paths = nuvashalauncher_cf_modpack_paths (files, classes, overrides);
  g_assert_cmpuint (paths->len, ==, 3);
  g_assert_cmpstr (g_ptr_array_index (paths, 0), ==, "mods/a.jar");
  g_assert_cmpstr (g_ptr_array_index (paths, 1), ==, "resourcepacks/b.zip");
  g_assert_cmpstr (g_ptr_array_index (paths, 2), ==, "config/example.txt");
}

static void
manual_ready (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer data)
{
  GAsyncResult **out = data;
  *out = g_object_ref (result);
}

static void
test_manual_file (void)
{
  g_autofree char *root = nuvashalauncher_data_get_root_directory ();
  g_autofree char *dir = g_build_filename (root, "curseforge", NULL);
  g_autofree char *path = g_build_filename (dir, "example.jar", NULL);
  g_autofree char *dest = g_build_filename (root, "mods", "example.jar", NULL);
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "right", -1);
  NuvashaLauncherCurseforgeFile file = { .file_name = "example.jar", .sha1 = hash };
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  guint blocked = 0;
  for (int i = 0; i < 2; i++)
    {
      g_assert_true (g_file_set_contents (path, i ? "right" : "wrong", -1, NULL));
      g_assert_true (nuvashalauncher_cf_modpack_can_download (&file, &blocked));
      GAsyncResult *result = NULL;
      NuvashaLauncherTaskScope *scope = nuvashalauncher_cf_modpack_fetch_async (
        NULL, &file, dest, 10, manual_ready, &result);
      while (!result)
        g_main_context_iteration (NULL, TRUE);
      g_autoptr (GError) error = NULL;
      gboolean ok = nuvashalauncher_download_file_finish (result, &error);
      g_object_unref (result);
      nuvashalauncher_task_scope_unref (scope);
      if (i)
        {
          g_assert_no_error (error);
          g_assert_true (ok);
          g_assert_true (nuvashalauncher_fs_file_matches_sha1 (dest, hash));
        }
      else
        {
          g_assert_false (ok);
          g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
          g_assert_false (g_file_test (dest, G_FILE_TEST_EXISTS));
        }
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/modpack/curseforge/manual-file", test_manual_file);
  g_test_add_func ("/modpack/curseforge/owned-paths", test_cf_owned_paths);
  g_test_add_func ("/modpack/curseforge/manifest-loader-normalization",
                   test_cf_manifest_loader_normalization);
  g_test_add_func ("/modpack/curseforge/export-roundtrip", test_cf_export_roundtrip);
  g_test_add_func ("/modpack/curseforge/hardening-and-atomic-export",
                   test_cf_hardening_and_atomic_export);
  g_test_add_func ("/modpack/curseforge/extract-collect-and-progress",
                   test_cf_extract_collect_and_progress);
  g_test_add_data_func ("/modpack/prism/root", GINT_TO_POINTER (PRISM_TEST_ROOT),
                        test_prism_zip_import);
  g_test_add_data_func ("/modpack/prism/root-async", GINT_TO_POINTER (PRISM_TEST_ROOT | PRISM_TEST_ASYNC),
                        test_prism_zip_import);
  g_test_add_data_func ("/modpack/prism/import-zip", NULL, test_prism_zip_import);
  g_test_add_data_func ("/modpack/prism/cancel-and-retry", GINT_TO_POINTER (PRISM_TEST_ASYNC),
                        test_prism_zip_import);
  g_test_add_func ("/modpack/curseforge/manifest-limit", test_cf_manifest_limit);
  return g_test_run ();
}
