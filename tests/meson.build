# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only

test_inc = include_directories('support', 'core/minecraft', 'core/modpack')

test_c_args = [
  '-DNUVASHALAUNCHER_DATA_DIR="@0@"'.format(meson.project_source_root() / 'data'),
  '-DNUVASHALAUNCHER_SOURCE_DATA_DIR="@0@"'.format(meson.project_source_root() / 'data'),
  '-DNUVASHALAUNCHER_SOURCE_RESOURCE_DIR="@0@"'.format(meson.project_source_root() / 'resources'),
  '-DNUVASHALAUNCHER_BUILD_DIR="@0@"'.format(meson.project_build_root() / 'data'),
  '-DNUVASHALAUNCHER_BUILD_SCHEMA_DIR="@0@"'.format(meson.project_build_root() / 'data/schemas'),
  '-DNUVASHALAUNCHER_TEST_FIXTURES="@0@"'.format(meson.project_source_root() / 'tests/fixtures'),
  '-DNUVASHALAUNCHER_SRC_DIR="@0@"'.format(meson.project_source_root() / 'src'),
  '-DNUVASHALAUNCHER_PO_DIR="@0@"'.format(meson.project_source_root() / 'po'),
  '-DNUVASHALAUNCHER_BIN="@0@"'.format(nuvashalauncher_test_exe.full_path()),
]

test_runner_exe = executable('test-runner',
  'support/runner.c',
  dependencies: [dependency('threads')],
  build_by_default: false,
)

schema_dir = meson.project_build_root() / 'data/schemas'

# Pure core/project tests link ONLY against core + util (no GTK/libadwaita).
core_test_sources = [
  'core/accounts/test-accounts.c',
  'core/accounts/test-auth.c',
  'core/accounts/test-secret-service.c',
  'core/accounts/test-skin-service.c',
  'core/accounts/test-unit-minecraft-services.c',
  'core/content/test-content-index.c',
  'core/content/test-content-metadata.c',
  'core/content/test-content-models.c',
  'core/content/test-unit-content-format.c',
  'core/curseforge/test-curseforge-api.c',
  'core/curseforge/test-curseforge-network.c',
  'core/download/test-cache.c',
  'core/download/test-download-cache.c',
  'core/download/test-download-queue.c',
  'core/download/test-download-transfer.c',
  'core/download/test-downloads.c',
  'core/download/test-http-client.c',
  'core/instance/test-instance-manager-create.c',
  'core/instance/test-instance-manager-operations.c',
  'core/instance/test-instance.c',
  'core/java/test-java-download.c',
  'core/java/test-java.c',
  'core/launcher/test-launch-args.c',
  'core/launcher/test-launcher-account.c',
  'core/launcher/test-launcher-loader.c',
  'core/launcher/test-launcher-prepare.c',
  'core/launcher/test-launcher-process.c',
  'core/launcher/test-unit-launch-state.c',
  'core/loaders/test-loader-artifacts.c',
  'core/loaders/test-loader-patches.c',
  'core/loaders/test-loader-processors.c',
  'core/loaders/test-loaders-metadata.c',
  'core/loaders/test-loaders-profiles.c',
  'core/minecraft/test-resolve-metadata.c',
  'core/minecraft/test-resolve-natives.c',
  'core/minecraft/test-server-ping.c',
  'core/minecraft/test-unit-nbt.c',
  'core/minecraft/test-versions-metadata.c',
  'core/minecraft/test-versions-network.c',
  'core/modpack/test-modpack-curseforge.c',
  'core/modpack/test-modpack-export.c',
  'core/modpack/test-modpack-install.c',
  'core/modpack/test-modpack-manifest.c',
  'core/modpack/test-mrpack-security.c',
  'core/modrinth/test-modrinth-api.c',
  'core/modrinth/test-modrinth-content.c',
  'core/modrinth/test-modrinth-network.c',
  'core/util/test-context.c',
  'core/util/test-desktop-shortcut.c',
  'core/util/test-errors.c',
  'core/util/test-fs.c',
  'core/util/test-line-reader.c',
  'core/util/test-settings.c',
  'core/util/test-task.c',
  'core/util/test-unit-json.c',
  'project/test-cli-docs-sync.c',
  'project/test-i18n.c',
  'project/test-unit-desktop-entry.c',
  'project/test-version-sync.c',
]

foreach src_file : core_test_sources
  src_name = fs.stem(src_file)
  exe = executable(src_name,
    src_file,
    include_directories: [core_inc, test_inc],
    c_args: test_c_args,
    link_with: [libnuvasha_core, libnuvasha_util, libnuvasha_test_secret_store],
    dependencies: core_deps,
    build_by_default: false,
  )
  test(src_name, test_runner_exe,
    args: ['--schema-dir', schema_dir, exe.full_path()],
    depends: [exe, compiled_schemas, desktop_file],
    suite: 'core',
  )
endforeach

# UI, CLI, and integration tests.
ui_test_sources = [
  'cli/test-cli.c',
  'integration/test-archive-fd.c',
  'integration/test-display-guard.c',
  'integration/test-resolve-integration.c',
  'ui/dialogs/test-modpack-dialog.c',
  'ui/pages/test-content-identify.c',
  'ui/pages/test-content-installed.c',
  'ui/pages/test-content-toolbar.c',
  'ui/pages/test-logs-page.c',
  'ui/test-ui-templates.c',
  'ui/test-ui.c',
  'ui/users/test-skin-dialog.c',
  'ui/widgets/test-filter-entry.c',
  'ui/widgets/test-icon-names.c',
  'ui/widgets/test-java-row.c',
  'ui/widgets/test-ui-feedback.c',
  'ui/window/test-window.c',
]

foreach src_file : ui_test_sources
  src_name = fs.stem(src_file)
  exe = executable(src_name,
    src_file,
    include_directories: [ui_inc, test_inc],
    c_args: test_c_args,
    link_whole: libnuvasha_resources,
    link_with: [libnuvasha_ui, libnuvasha_cli, libnuvasha_core, libnuvasha_util, libnuvasha_test_secret_store],
    dependencies: ui_deps + core_deps,
    build_by_default: false,
  )
  test(src_name, test_runner_exe,
    args: ['--schema-dir', schema_dir, exe.full_path()],
    depends: [exe, compiled_schemas, desktop_file, nuvashalauncher_test_exe],
    suite: 'ui',
  )
endforeach
