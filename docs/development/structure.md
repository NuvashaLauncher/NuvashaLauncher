# Project structure

The complete directory table lives in [Architecture](architecture.md#repository-layout). This page covers the rules that matter when adding files.

## The three source layers

| Layer | Directory | Rules |
| --- | --- | --- |
| Core | `src/core/<subsystem>/` | No widgets and no GTK (enforced at compile time via `CORE_INCLUDES` / `CORE_PKGS`). Models, managers, downloaders, parsers and filesystem helpers. |
| UI | `src/ui/<area>/` | GTK 4 / libadwaita only. Widgets, pages, dialogs, window actions and user popovers. |
| CLI | `src/cli/` | Option parsing and headless commands (enforced at compile time via `CLI_INCLUDES` / `CORE_PKGS`). It calls core APIs, never widgets. |

`src/main.c` is the launcher entry point. Core and project tests link against `build/libnuvasha-core.a` (`build-debug/libnuvasha-core.a` in sanitizer builds), while UI and CLI tests link against `build/libnuvashalauncher.so` (`build-debug/libnuvashalauncher.a` in sanitizer builds).

## File rules

- Compiled objects mirror the source tree under `build/src/` and `build-debug/src/`.
- **Headers are path-qualified across subsystems** (`#include "util/fs.h"`, `#include "widgets/ui-feedback.h"`), and bare within the same directory (`#include "fs.h"`). Each layer receives only its allowed include roots (`-Isrc/core`, `-Isrc/cli`, `-Isrc/ui`); do not use `..` relative paths.
- **One module is one header/source pair.** `java-download.h` is the public API, `java-download.c` the implementation, and `java-download-private.h` holds definitions shared with sibling files in the same subsystem.
- **Subsystem folders keep related files together.** The content and instance pages live in `src/ui/pages/content/` and `src/ui/pages/instance/`. The modpack download dialog lives in `src/ui/dialogs/modpack/`.
- Split a file when it grows a second responsibility, following existing names: `instance-manager.c`, `instance-manager-operations.c`, `instance-manager-persistence.c`, `instance-manager-settings.c`.

## Where a new file goes

| You are adding | Put it in | Example |
| --- | --- | --- |
| A launcher capability with no UI | `src/core/<closest subsystem>/` | `src/core/java/java-discovery.c` |
| A reusable widget or helper | `src/ui/widgets/` | `src/ui/widgets/loader-row.c` |
| A main-window page | `src/ui/pages/` | `src/ui/pages/logs-page.c` |
| A dialog | `src/ui/dialogs/` | `src/ui/dialogs/offline-account-dialog.c` |
| A window action or menu entry | `src/ui/window/` | `src/ui/window/main-window-actions.c` |
| A headless command or option | `src/cli/` | `src/cli/cli-manage.c` |
| A `.ui` template | `resources/ui/` and `resources/nuvashalauncher.gresource.xml` | `resources/ui/offline-account.ui` |
| A test | The matching subsystem under `tests/` or `tests/integration/` | `tests/core/util/test-line-reader.c` |

You do not edit the Makefile to add a source or test: it discovers launcher sources and `test-*.c` recursively under `tests/`. You *do* edit `resources/nuvashalauncher.gresource.xml` for every new resource.

## Resources, data and translations

- `resources/` is compiled into the binary as a GResource (`resources/nuvashalauncher.gresource.xml`). UI templates, the app stylesheet and fallback icon live here.
- `data/desktop/` holds the desktop entry, AppStream metadata, MIME definition, and D-Bus service. The CLI man page lives in `data/man/` and Bash completion lives in `data/completions/`.
- `po/POTFILES.in` must list every translatable source and every `.ui` file with `translatable="yes"`. `make check-potfiles` enforces it.

## Tests, packaging and docs

- Test sources mirror the `core`, `cli` and `ui` areas. Cross-subsystem tests live in `tests/integration/`. `tests/fixtures/` holds JSON and other inputs.
- `packaging/` holds the Flatpak, Debian, RPM and Arch recipes.
- `docs/user/` holds user-facing overview, installation, and troubleshooting guides; `docs/development/` holds architecture and this developer handbook. Screenshots shared with AppStream and the website live in `data/desktop/screenshots/`.
- `website/` is the project website source; `website/build/` is generated and ignored. See [Website](../../website/README.md) for what is source and what is generated.
