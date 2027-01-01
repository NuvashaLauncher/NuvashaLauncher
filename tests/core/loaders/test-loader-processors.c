#include "test-modpack-common.h"
#include "loaders/loaders-private.h"

#include <sys/stat.h>

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherTaskScope *scope;
  NuvashaLauncherLoaderInstall *install;
  GError *error;
} ProcessorWait;

static void
processor_finished (GObject *source G_GNUC_UNUSED, GAsyncResult *result,
                    gpointer user_data)
{
  ProcessorWait *wait = user_data;

  wait->install = g_task_propagate_pointer (G_TASK (result), &wait->error);
  nuvashalauncher_task_scope_unref (wait->scope);
  wait->scope = NULL;
  g_main_loop_quit (wait->loop);
}

static void
write_processor_jar (const char *libraries)
{
  g_autofree char *artifact_dir = g_build_filename (
    libraries, "net/minecraftforge/forge/47.2.0", NULL);
  g_autofree char *artifact = g_build_filename (artifact_dir, "forge-47.2.0.jar", NULL);
  const ZipEntry entries[] = {
    ZIP_FILE ("META-INF/MANIFEST.MF",
              "Manifest-Version: 1.0\r\n"
              "Main-Class: example.Processor\r\n\r\n")
  };

  g_assert_cmpint (g_mkdir_with_parents (artifact_dir, 0700), ==, 0);
  zip_write (artifact, entries, G_N_ELEMENTS (entries));
}

static void
execute_processor (ProcessorWait *wait, const char *java, const char *libraries,
                   const char *patched, const char *script, const char *json)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) description = NULL;
  g_autoptr (GPtrArray) processors = NULL;
  g_autoptr (GPtrArray) pending = NULL;
  g_autoptr (GHashTable) variables = NULL;
  InstallRequest *request = g_new0 (InstallRequest, 1);
  g_assert_true (g_file_set_contents (java, script, -1, &error));
  g_assert_no_error (error);
  g_assert_cmpint (chmod (java, 0700), ==, 0);

  parser = json_parser_new ();
  g_assert_true (json_parser_load_from_data (parser, json, -1, &error));
  g_assert_no_error (error);
  description = nuvashalauncher_version_description_new_from_json (
    "{\"id\":\"1.20.1\",\"type\":\"release\","
    "\"mainClass\":\"example.Main\"}", -1, &error);
  g_assert_no_error (error);
  g_assert_nonnull (description);

  processors = g_ptr_array_new ();
  g_ptr_array_add (processors,
                   json_array_get_element (
                     json_node_get_array (json_object_get_member (
                       json_node_get_object (json_parser_get_root (parser)),
                       "processors")), 0));
  pending = g_ptr_array_new ();
  variables = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_hash_table_insert (variables, g_strdup ("PATCHED"), g_strdup (patched));

  wait->loop = g_main_loop_new (NULL, FALSE);
  wait->scope = nuvashalauncher_task_scope_new (NULL, NULL,
                                               processor_finished, wait);
  request->scope = nuvashalauncher_task_scope_ref (wait->scope);
  request->loader = NUVASHALAUNCHER_LOADER_FORGE;
  request->stage = STAGE_RUN;
  request->index = 0;
  request->loader_version = g_strdup ("47.2.0");
  request->java = g_strdup (java);
  request->libraries_dir = g_strdup (libraries);
  request->patched_jar = g_strdup (patched);
  request->processors = g_steal_pointer (&processors);
  request->pending = g_steal_pointer (&pending);
  request->variables = g_steal_pointer (&variables);
  request->description = g_object_ref (description);

  stage_run (request);
  g_main_loop_run (wait->loop);

  g_assert_null (wait->scope);
}

static void
run_processor_fixture (gboolean succeed)
{
  g_autofree char *directory = make_tmp_dir ();
  g_autofree char *libraries = g_build_filename (directory, "libraries", NULL);
  g_autofree char *patched = g_build_filename (directory, "patched.jar", NULL);
  g_autofree char *java = g_build_filename (directory, "java", NULL);
  g_autofree char *script = NULL;
  g_autofree char *json = NULL;
  ProcessorWait wait = { 0 };
  write_processor_jar (libraries);

  script = g_strdup_printf (
    "#!/bin/sh\n"
    "if test \"%s\" = success; then cp \"$2\" \"$4\"; else "
    "printf 'early processor output\\n' >&2; "
    "head -c 262144 /dev/zero | tr '\\000' x >&2; "
    "printf '\\nfinal processor failure\\n' >&2; exit 7; fi\n",
    succeed ? "success" : "failure");
  json = g_strdup_printf (
    "{\"id\":\"forge-47.2.0-1.20.1\",\"type\":\"release\","
    "\"mainClass\":\"example.Main\",\"processors\":[{"
    "\"jar\":\"net.minecraftforge:forge:47.2.0\","
    "\"args\":[\"{PATCHED}\"]}]}" );
  execute_processor (&wait, java, libraries, patched, script, json);
  if (succeed)
    {
      g_assert_no_error (wait.error);
      g_assert_nonnull (wait.install);
      g_assert_cmpstr (wait.install->client_jar, ==, patched);
      {
        g_autofree char *dists =
          nuvashalauncher_loader_jar_manifest_attribute (patched, "Minecraft-Dists");

        g_assert_cmpstr (dists, ==, "client");
      }
      nuvashalauncher_loader_install_free (wait.install);
    }
  else
    {
      g_assert_null (wait.install);
      g_assert_error (wait.error, NUVASHALAUNCHER_LOADERS_ERROR,
                      NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER);
      g_assert_nonnull (strstr (wait.error->message, "final processor failure"));
      g_assert_null (strstr (wait.error->message, "early processor output"));
    }

  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
  remove_recursive (directory);
}

static void
test_processor_success (void)
{
  run_processor_fixture (TRUE);
  g_print ("ok - a processor receives its classpath and patches the client\n");
}

static void
test_processor_failure_reports_output (void)
{
  run_processor_fixture (FALSE);
  g_print ("ok - a failed processor reports its final output\n");
}

static void
run_profile_fixture (const char *profile, gboolean valid_profile)
{
  g_autofree char *directory = make_tmp_dir ();
  g_autofree char *installer = g_build_filename (directory, "installer.jar", NULL);
  g_autofree char *root = g_build_filename (directory, "loader", NULL);
  g_autofree char *libraries = g_build_filename (directory, "libraries", NULL);
  g_autofree char *data_dir = g_build_filename (directory, "data", NULL);
  g_autofree char *version = g_strdup (
    "{\"id\":\"forge-47.2.0-1.20.1\",\"type\":\"release\","
    "\"mainClass\":\"example.Main\",\"libraries\":[]}");
  const ZipEntry entries[] = {
    { "install_profile.json", profile, strlen (profile), AE_IFREG, NULL },
    { "version.json", version, strlen (version), AE_IFREG, NULL },
  };
  g_autoptr (GError) error = NULL;
  InstallRequest *request = g_new0 (InstallRequest, 1);
  ProcessorWait wait = { 0 };

  zip_write (installer, entries, G_N_ELEMENTS (entries));
  g_assert_cmpint (g_mkdir_with_parents (root, 0700), ==, 0);
  g_assert_cmpint (g_mkdir_with_parents (libraries, 0700), ==, 0);

  wait.loop = g_main_loop_new (NULL, FALSE);
  wait.scope = nuvashalauncher_task_scope_new (NULL, NULL,
                                               processor_finished, &wait);
  request->scope = nuvashalauncher_task_scope_ref (wait.scope);
  request->loader = NUVASHALAUNCHER_LOADER_FORGE;
  request->stage = STAGE_INSTALLER;
  request->loader_version = g_strdup ("47.2.0");
  request->game_version = g_strdup ("1.20.1");
  request->data_dir = g_strdup (data_dir);
  request->root = g_strdup (root);
  request->libraries_dir = g_strdup (libraries);
  request->installer = g_strdup (installer);
  request->pending = g_ptr_array_new_with_free_func (g_free);

  install_step_done (request);
  g_main_loop_run (wait.loop);

  g_assert_null (wait.scope);
  g_assert_null (wait.install);
  if (valid_profile)
    {
      g_assert_error (wait.error, NUVASHALAUNCHER_LOADERS_ERROR,
                      NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER);
      g_assert_nonnull (strstr (wait.error->message,
                                "says nothing about {MISSING}"));
    }
  else
    {
      g_assert_nonnull (wait.error);
      g_assert_nonnull (strstr (wait.error->message, "Parse error"));
    }

  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
  remove_recursive (directory);
}

static void
test_profile_transformation_and_variable_failure (void)
{
  run_profile_fixture (
    "{\"processors\":[{\"sides\":[\"client\"],"
    "\"args\":[\"{MISSING}\"]}],\"json\":\"/version.json\"}", TRUE);
  g_print ("ok - loader profiles transform before processor variables resolve\n");
}

static void
test_malformed_install_profile_fails_cleanly (void)
{
  run_profile_fixture ("not json", FALSE);
  g_print ("ok - malformed loader profiles fail without continuing\n");
}

static void
test_builtin_installer_variables (void)
{
  run_profile_fixture (
    "{\"data\":{\"CUSTOM\":{\"client\":\"custom_val\"}},"
    "\"processors\":[{\"sides\":[\"client\"],"
    "\"args\":[\"{ROOT}\",\"{INSTALLER}\",\"{SIDE}\",\"{VERSION_NAME}\",\"{CUSTOM}\",\"{MISSING}\"]}],"
    "\"json\":\"/version.json\"}", TRUE);
}

static void
test_processor_bracket_coordinate_argument (void)
{
  g_autofree char *directory = make_tmp_dir ();
  g_autofree char *libraries = g_build_filename (directory, "libraries", NULL);
  g_autofree char *mcp_dir = g_build_filename (
    libraries, "de/oceanlabs/mcp/mcp_config/1.20.1-20230612.114412", NULL);
  g_autofree char *mcp_zip = g_build_filename (
    mcp_dir, "mcp_config-1.20.1-20230612.114412.zip", NULL);
  g_autofree char *patched = g_build_filename (directory, "patched.jar", NULL);
  g_autofree char *captured = g_build_filename (directory, "captured.txt", NULL);
  g_autofree char *java = g_build_filename (directory, "java", NULL);
  g_autofree char *script = NULL;
  g_autofree char *json = NULL;
  g_autofree char *contents = NULL;
  g_autoptr (GError) error = NULL;
  ProcessorWait wait = { 0 };
  write_processor_jar (libraries);
  g_assert_cmpint (g_mkdir_with_parents (mcp_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (mcp_zip, "zip", -1, &error));
  g_assert_no_error (error);

  script = g_strdup_printf (
    "#!/bin/sh\n"
    "printf '%%s' \"$4\" > \"%s\"\n"
    "cp \"$2\" \"$5\"\n",
    captured);
  json = g_strdup (
    "{\"id\":\"forge-47.2.0-1.20.1\",\"type\":\"release\","
    "\"mainClass\":\"example.Main\",\"processors\":[{"
    "\"jar\":\"net.minecraftforge:forge:47.2.0\","
    "\"args\":[\"[de.oceanlabs.mcp:mcp_config:1.20.1-20230612.114412@zip]\",\"{PATCHED}\"]}]}");
  execute_processor (&wait, java, libraries, patched, script, json);
  g_assert_no_error (wait.error);
  g_assert_nonnull (wait.install);
  g_assert_true (g_file_get_contents (captured, &contents, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (contents, ==, mcp_zip);

  nuvashalauncher_loader_install_free (wait.install);
  g_clear_error (&wait.error);
  g_main_loop_unref (wait.loop);
  remove_recursive (directory);
}

static void
test_write_manifest_attribute_creates_missing_manifest (void)
{
  g_autofree char *directory = make_tmp_dir ();
  g_autofree char *jar = g_build_filename (directory, "patched-no-manifest.jar", NULL);
  g_autofree char *dists = NULL;
  g_autoptr (GError) error = NULL;
  const ZipEntry entries[] = {
    ZIP_FILE ("net/minecraft/client/Main.class", "classbytes")
  };

  zip_write (jar, entries, G_N_ELEMENTS (entries));
  g_assert_null (nuvashalauncher_loader_jar_manifest_attribute (jar, "Minecraft-Dists"));

  g_assert_true (nuvashalauncher_loader_write_jar_manifest_attribute (
    jar, "Minecraft-Dists", "client", &error));
  g_assert_no_error (error);

  dists = nuvashalauncher_loader_jar_manifest_attribute (jar, "Minecraft-Dists");
  g_assert_cmpstr (dists, ==, "client");

  remove_recursive (directory);
}

static void
check_transfer_progress (const char *stage G_GNUC_UNUSED, guint done, guint total, gpointer data)
{
  guint *completed = data;
  /* Two files followed by verified installation completion. */
  g_assert_cmpuint (total, ==, 3);
  g_assert_cmpuint (done, ==, *completed + 1);
  *completed = done;
}

static void
test_unpack_completion (gconstpointer data)
{
  const char *mode = data;
  gboolean single = g_str_equal (mode, "single");
  gboolean missing = g_str_equal (mode, "missing");
  gboolean corrupt = g_str_equal (mode, "corrupt");
  gboolean cancelled = g_str_equal (mode, "cancelled");
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *installer = g_build_filename (root, "installer.jar", NULL);
  g_autofree char *first = g_build_filename (root, "libraries", "one.jar", NULL);
  g_autofree char *second = g_build_filename (root, "libraries", "two.jar", NULL);
  const ZipEntry entries[] = {
    ZIP_FILE ("maven/first", "first"),
    ZIP_FILE ("maven/second", "second"),
  };
  zip_write (installer, entries, G_N_ELEMENTS (entries));

  ProcessorWait wait = { 0 };
  wait.loop = g_main_loop_new (NULL, FALSE);
  wait.scope = nuvashalauncher_task_scope_new (NULL, NULL, processor_finished, &wait);
  InstallRequest *request = g_new0 (InstallRequest, 1);
  request->scope = nuvashalauncher_task_scope_ref (wait.scope);
  request->description = g_object_new (NUVASHALAUNCHER_TYPE_VERSION_DESCRIPTION, NULL);
  request->stage = STAGE_LEGACY_ARTIFACT;
  request->installer = g_strdup (installer);
  request->client_jar = g_strdup (first);
  request->pending = g_ptr_array_new_with_free_func (install_file_free);
  g_autofree char *sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "first", -1);
  guint completed = 0;
  gboolean cached = g_str_equal (mode, "cached");
  if (cached)
    {
      g_autofree char *dir = g_path_get_dirname (first);
      g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
      g_assert_true (g_file_set_contents (first, "first", -1, NULL));
      g_assert_true (g_file_set_contents (second, "second", -1, NULL));
      g_autofree char *other_sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "second", -1);
      request->progress = check_transfer_progress;
      request->progress_data = &completed;
      queue_file (request, FILE_FETCH, "https://example.invalid/one", NULL, first, sha1, FALSE);
      queue_file (request, FILE_FETCH, "https://example.invalid/two", NULL, second, other_sha1, FALSE);
    }
  else
    {
      queue_file (request, FILE_UNPACK, NULL, "maven/first", first, sha1, FALSE);
      if (!single)
        queue_file (request, FILE_UNPACK, NULL, missing ? "missing" : "maven/second",
                    second, corrupt ? sha1 : "", FALSE);
    }
  if (cancelled)
    g_cancellable_cancel (nuvashalauncher_task_scope_get_cancellable (request->scope));
  drain_pending (request);
  g_main_loop_run (wait.loop);
  g_main_loop_unref (wait.loop);
  if (cached)
    g_assert_cmpuint (completed, ==, 3);
  if (missing || corrupt || cancelled)
    {
      g_assert_null (wait.install);
      if (cancelled)
        g_assert_error (wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      else if (corrupt)
        g_assert_error (wait.error, NUVASHALAUNCHER_LOADERS_ERROR,
                        NUVASHALAUNCHER_LOADERS_ERROR_GENERATION);
      else
        g_assert_error (wait.error, NUVASHALAUNCHER_LOADERS_ERROR,
                        NUVASHALAUNCHER_LOADERS_ERROR_INSTALLER);
      g_clear_error (&wait.error);
      g_assert_false (g_file_test (second, G_FILE_TEST_EXISTS));
    }
  else
    {
      g_assert_no_error (wait.error);
      g_assert_nonnull (wait.install);
      g_assert_cmpstr (wait.install->client_jar, ==, first);
      g_autofree char *contents = NULL;
      g_assert_true (g_file_get_contents (first, &contents, NULL, NULL));
      g_assert_cmpstr (contents, ==, "first");
      if (!single)
        {
          g_autofree char *other = NULL;
          g_assert_true (g_file_get_contents (second, &other, NULL, NULL));
          g_assert_cmpstr (other, ==, "second");
        }
      nuvashalauncher_loader_install_free (wait.install);
    }
  remove_recursive (root);
}

static void
test_cached_installer (gconstpointer data)
{
  const char *scenario = data;
  gboolean neo = g_str_equal (scenario, "server-only");
  gboolean spec_zero = g_str_equal (scenario, "spec-zero");
  g_autofree char *root = make_tmp_dir ();
  g_autofree char *client_dir = g_build_filename (root, "versions", "1.12.2", NULL);
  g_autofree char *client = g_build_filename (client_dir, "1.12.2.jar", NULL);
  g_assert_cmpint (g_mkdir_with_parents (client_dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (client, "vanilla", -1, NULL));
  g_autofree char *sha1 = g_compute_checksum_for_string (G_CHECKSUM_SHA1, "vanilla", -1);
  g_autofree char *game = g_strdup_printf (
    "{\"id\":\"1.12.2\",\"type\":\"release\",\"mainClass\":\"example.Main\","
    "\"downloads\":{\"client\":{\"url\":\"http://127.0.0.1:1/client.jar\","
    "\"size\":7,\"sha1\":\"%s\"}}}", sha1);
  g_autoptr (GError) error = NULL;
  g_autoptr (NuvashaLauncherVersionDescription) document =
    nuvashalauncher_version_description_new_from_json (game, -1, &error);
  g_assert_no_error (error);

  const char *version = "1.12.2-14.23.5";
  const char *provider = neo ? "neoforge" : "forge";
  g_autofree char *dir = g_build_filename (root, "loaders", provider, version, NULL);
  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_autofree char *filename = g_strdup_printf ("%s-%s-installer.jar", provider, version);
  g_autofree char *jar = g_build_filename (dir, filename, NULL);
  const char *info =
    "{\"id\":\"legacy\",\"type\":\"release\",\"inheritsFrom\":\"1.12.2\","
    "\"mainClass\":\"net.minecraft.launchwrapper.Launch\","
    "\"libraries\":[{\"name\":\"net.minecraftforge:forge:1.12.2-14.23.5\"}]}";
  g_autofree char *embedded = g_strdup_printf (
    "{\"install\":{\"path\":\"net.minecraftforge:forge:1.12.2-14.23.5\","
    "\"filePath\":\"forge.jar\",\"minecraft\":\"%s\"},\"versionInfo\":%s}",
    g_str_equal (scenario, "wrong-game") ? "1.7.10" : "1.12.2", info);
  const char *profile = embedded;
  if (spec_zero)
    profile = "{\"spec\":0,\"path\":\"net.minecraftforge:forge:1.12.2-14.23.5\",\"json\":\"/version.json\"}";
  else if (neo)
    profile = "{\"processors\":[{\"sides\":[\"server\"]}]}";
  else if (g_str_equal (scenario, "bad-json"))
    profile = "{";
  else if (g_str_equal (scenario, "invalid-root"))
    profile = "[]";
  const char *relative = "net/minecraftforge/forge/1.12.2-14.23.5/forge-1.12.2-14.23.5.jar";
  g_autofree char *entry = g_strconcat ("maven/", relative, NULL);
  ZipEntry files[] = {
    { "install_profile.json", profile, strlen (profile), AE_IFREG, NULL },
    { "version.json", info, strlen (info), AE_IFREG, NULL },
    { spec_zero ? entry : "forge.jar", "payload", 7, AE_IFREG, NULL },
  };
  zip_write (jar, files, G_N_ELEMENTS (files));
  ProcessorWait wait = { .loop = g_main_loop_new (NULL, FALSE) };
  wait.scope = nuvashalauncher_loaders_install_async (
    neo ? NUVASHALAUNCHER_LOADER_NEOFORGE : NUVASHALAUNCHER_LOADER_FORGE,
    "1.12.2", spec_zero ? "14.23.5" : version, document, "/bin/false", root,
    NULL, NULL, processor_finished, &wait);
  g_main_loop_run (wait.loop);
  g_main_loop_unref (wait.loop);
  g_autofree char *artifact = g_build_filename (root, "libraries", relative, NULL);
  if (spec_zero || g_str_equal (scenario, "embedded"))
    {
      g_assert_no_error (wait.error);
      g_assert_nonnull (wait.install);
      g_assert_cmpstr (wait.install->client_jar, ==, client);
      g_assert_cmpstr (wait.install->description->main_class, ==, "net.minecraft.launchwrapper.Launch");
      g_autofree char *contents = NULL;
      g_assert_true (g_file_get_contents (artifact, &contents, NULL, NULL));
      g_assert_cmpstr (contents, ==, "payload");
      nuvashalauncher_loader_install_free (wait.install);
    }
  else
    {
      g_assert_null (wait.install);
      g_assert_nonnull (wait.error);
      if (g_str_equal (scenario, "bad-json") || g_str_equal (scenario, "invalid-root"))
        g_assert_false (g_file_test (jar, G_FILE_TEST_EXISTS));
      else
        g_assert_error (wait.error, NUVASHALAUNCHER_LOADERS_ERROR,
                        NUVASHALAUNCHER_LOADERS_ERROR_GENERATION);
      g_assert_false (g_file_test (artifact, G_FILE_TEST_EXISTS));
      g_clear_error (&wait.error);
    }
  remove_recursive (root);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  const char *profiles[] = { "embedded", "spec-zero", "bad-json", "invalid-root", "wrong-game", "server-only" };
  for (guint i = 0; i < G_N_ELEMENTS (profiles); i++)
    {
      g_autofree char *path = g_strdup_printf ("/loaders/cached/%s", profiles[i]);
      g_test_add_data_func (path, profiles[i], test_cached_installer);
    }
  const char *cases[] = { "single", "batch", "cached", "missing", "corrupt", "cancelled" };
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autofree char *path = g_strdup_printf ("/loaders/unpack/%s", cases[i]);
      g_test_add_data_func (path, cases[i], test_unpack_completion);
    }
  g_test_add_func ("/loaders/processor-success", test_processor_success);
  g_test_add_func ("/loaders/processor-failure", test_processor_failure_reports_output);
  g_test_add_func ("/loaders/profile-transformation",
                   test_profile_transformation_and_variable_failure);
  g_test_add_func ("/loaders/profile-malformed",
                   test_malformed_install_profile_fails_cleanly);
  g_test_add_func ("/loaders/builtin-variables",
                   test_builtin_installer_variables);
  g_test_add_func ("/loaders/bracket-coordinate-argument",
                   test_processor_bracket_coordinate_argument);
  g_test_add_func ("/loaders/write-missing-manifest",
                   test_write_manifest_attribute_creates_missing_manifest);
  return g_test_run ();
}
