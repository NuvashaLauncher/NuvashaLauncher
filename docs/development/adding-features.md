# Adding a feature

Work from the core outwards: a feature that cannot be tested without a window is usually in the wrong layer.

## 1. Decide the layer

- Launcher logic that must work headless: `src/core/`.
- A command or option: `src/cli/`.
- Something the user sees or presses: `src/ui/`.
- A new setting: `data/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml` plus `src/core/util/settings.c`.

## 2. Model it in core

Add or extend a module under the closest `src/core/<subsystem>/`. Keep widgets out. Define an error domain if the operation can fail, and expose an async API for anything that touches the network or disk. See [Core modules](core-modules.md).

## 3. Persist it if it must survive

- App preferences: GSettings schema + `NuvashaLauncherSettings`.
- Per-instance data: `src/core/instance/instance-json.c`, `instance-validation.c` and `instance.h`.
- Instances registry: `src/core/instance/instance-manager-persistence.c`.
- Writes must be atomic; reuse the filesystem helpers in `src/core/util/fs.c` instead of open-coding temporary files.

## 4. Expose it in the UI

Add the page, dialog or row under `src/ui/`, with the `.ui` file in `data/resources/ui/` and `data/resources/nuvashalauncher.gresource.xml`. Use the feedback helpers for errors and `g_signal_connect_object()` for signals. See [UI components](ui-components.md).

## 5. Add it to the CLI if it is useful headless

`src/cli/cli.c` registers options, `cli-manage.c`, `cli-import.c`, and `cli-queries.c` implement instance/account/modpack operations, and `cli-headless.c` runs launches. Update `data/man/nuvashalauncher.1` and `data/completions/nuvashalauncher.bash`.

## 6. Translate it

Mark strings with `_()`, `N_()` or `ngettext()`. New `.ui` files with `translatable="yes"` go into `po/POTFILES.in`. Run `meson test -C build validate-translations` and `meson compile -C build nuvashalauncher-update-po`.

## 7. Test it

Add `test-<area>.c` under the matching subsystem in `tests/`, register it in `tests/meson.build`, and run it with `meson test -C build test-<area>`. Cover the failure path, not only the happy path. See [Writing tests](tests.md).

## 8. Document it

- User-visible behaviour: update the relevant guide under `docs/user/`.
- New module or subsystem: [Architecture](architecture.md).
- New CLI option: the man page.
- Release notes: `CHANGELOG.md` at release time, following the [release guide](releasing.md).

## Worked example

The Java downloader spans the whole tree:

| Concern | File |
| --- | --- |
| Java catalog and installation | `src/core/java/java-download.c`, `java-mojang.c`, `java-download-extract.c`, `java-download.h` |
| Error summary | `src/core/app/errors.c` (`NUVASHALAUNCHER_JAVA_DOWNLOAD_ERROR`) |
| Dialog | `src/ui/dialogs/java-downloader-dialog.c` |
| Template | `data/resources/ui/java-downloader-dialog.ui` |
| Tests | `tests/core/java/test-java-download.c` |

Use `git log --follow` on one of those files to see how a feature grows through the layers.
