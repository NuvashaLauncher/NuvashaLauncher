# Contributing to Nuvasha Launcher

Bug fixes, features, UI improvements, and translations are welcome. Before making larger changes, read [docs/development/architecture.md](docs/development/architecture.md) for module boundaries, async ownership rules, and security invariants.

## Building from Source

Building Nuvasha Launcher requires a C17 compiler, Make, pkg-config, and development packages for GTK 4, libadwaita 1.8 or newer, GLib/GIO, `json-glib`, `libsoup-3.0`, `libarchive`, `libsecret-1`, and `libepoxy`. Install gettext for `msgfmt` and the GLib build tools for `glib-compile-resources` and `glib-compile-schemas`.

```sh
# Build the release binary, resources, schemas, and locales
make -j$(nproc)

# Build the debug binary with ASan and UBSan
make -j$(nproc) debug
```

## Releasing

To cut a release, update `VERSION` and add a top entry to `CHANGELOG.md` (`## [<version>]`). The build, packaging, and newest AppStream entry read the current version from `VERSION`. In the AppStream template, replace the previous entry’s `@VERSION@` with its released version to preserve the history, then add a new first `<release version="@VERSION@">` entry with its release date and description. `make test TESTS=test-version-sync` checks that the newest changelog entry matches `VERSION`.

## Running Tests & Checks

CI builds with `-std=c17 -Wall -Wextra -Wpedantic -Werror` in `fedora:45` containers and runs the following checks (one workflow per check, see [docs/development/architecture.md](docs/development/architecture.md#build-test-and-ci)):

```sh
# Build with strict warnings and run unit/integration tests
make -j$(nproc) all test CFLAGS="-std=c17 -Wall -Wextra -Wpedantic -Werror -MMD -MP"

# Run tests with AddressSanitizer, UndefinedBehaviorSanitizer, and LeakSanitizer
make -j$(nproc) test-debug

# Run GCC static analysis (-fanalyzer)
make -j$(nproc) static-analysis

# Verify po/POTFILES.in includes all translatable source and UI files
make check-potfiles

# Run the suite and require a private headless display backend
make test-display
```

Run `make help` to see test filtering flags (`TESTS=`, `CASE=`, `V=1`, `FAIL_FAST=1`, `KEEP_TMP=1`, `TIMEOUT=`, `REPEAT=`, `REQUIRE_DISPLAY=1`).

## Website & GitHub Pages

The website source lives in `website/`: `src/build.c` renders it, `pages/` holds the page bodies, `resources/` holds the stylesheet and website media, and `templates/template.html` is the shared layout. The installation commands on the home page are read from [docs/user/overview.md](docs/user/overview.md) at build time, so update the snippets there instead of editing the generated HTML. Screenshots shared with AppStream live in `data/desktop/screenshots/` and are named `<page>-<theme>.png` (for example `main-menu-dark.png`).

### Optional website dependencies

Building the website is optional and separate from the launcher build and tests. The static generator uses a C17 compiler, GLib/GIO, libxml2 and MD4C. The local preview uses libsoup 3. See the [website README](website/README.md) for the development packages.

```sh
# Build into the ignored website/build/ directory
make website

# Build and preview at http://localhost:8000
make website-serve
```

`website/src/build.c` renders repository Markdown/man-page sources into the website and validates that `docs/user/overview.md` contains installation code blocks used by the home page.

`Checks` compiles the site on pushes and pull requests through `website-build.yml`. The `Website` workflow deploys site updates from `main` when website inputs change and also supports manual dispatch. For pushes that change `VERSION`, `Release` deploys the site together with the new signed package repositories. See [Architecture](docs/development/architecture.md#build-test-and-ci) for how website updates preserve the published package repositories.

## Coding Guidelines

- Write strict ISO C17 (`-std=c17`) with zero compiler warnings.
- Follow the GNOME Human Interface Guidelines (sentence case, standard Adwaita widgets).
- Do not assume the widget that started an async operation still exists when its callback fires. Use `NuvashaLauncherTaskScope` / `NuvashaLauncherTaskSequence` and keep long-lived operations owned by their manager or launcher.
- Preserve path traversal checks, symlink/hardlink protections (`O_NOFOLLOW`, `G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS`), HTTPS/TLS verification, and checksum validation. Never log tokens or credentials.
- Add `SPDX-License-Identifier: GPL-3.0-only` to new source and header files.

## Translations

Mark user-facing strings in C code with `_("...")`, `N_("...")` (for static tables), or `ngettext("...", "...", n)` (for plurals).

1. Update `po/*.po` catalogs from the current sources:
   ```sh
   make po-update
   ```
2. Translate the strings in `po/<lang>.po` and remove any `#, fuzzy` markers after verifying them.
3. Validate with `msgfmt --check -o /dev/null po/<lang>.po` and `make test TESTS=test-i18n`.

## Pull Requests

1. Branch from `main` and keep changes focused.
2. Make sure `make test`, `make test-debug`, `make static-analysis`, and `make check-potfiles` pass before opening a PR.
3. For security issues, follow [SECURITY.md](SECURITY.md) instead of opening a public issue or PR.

## Contact

For general maintainer inquiries: `nuvashalauncher@gmail.com`.
