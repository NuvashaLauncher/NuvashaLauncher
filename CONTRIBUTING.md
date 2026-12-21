# Contributing to Nuvasha Launcher

## Build and test locally

Building Nuvasha Launcher requires a C17 compiler, Make, pkg-config, and development packages for GTK 4, libadwaita 1.8 or newer, GLib/GIO, `json-glib`, `libsoup-3.0`, `libarchive`, `libsecret-1`, `libepoxy`, `md4c-html`, and `libxml-2.0`. Install gettext for `msgfmt` and the GLib build tools for `glib-compile-resources` and `glib-compile-schemas`.

```sh
make -j$(nproc)
make test
```

The application binary is `build/nuvashalauncher`. To run a release build directly from the source tree without installing, run `make` and then, from the repository root, `GSETTINGS_SCHEMA_DIR=build/schemas ./build/nuvashalauncher`. `make debug` builds `build-debug/nuvashalauncher`, which finds the schemas by itself. Use `make help` to find the available targets.

## Before opening a pull request

Keep changes focused. Describe what changed and how you verified it. Run the checks affected by your change and report anything you could not run.

```sh
make -j$(nproc) all test CFLAGS="-std=c17 -Wall -Wextra -Wpedantic -Werror -MMD -MP"
make test-debug
make static-analysis
make check-potfiles
```

See [Writing and running tests](docs/development/tests.md) to filter tests or require a display backend. Report security issues using the [security policy](SECURITY.md).

## Update a translation

1. Mark user-facing C strings with `_()`, `N_()` for static tables, or `ngettext()` for plurals. In GTK templates, use `translatable="yes"`.
2. Add new translatable files to `po/POTFILES.in` and run `make po-update`.
3. Review the translation and remove `fuzzy` markers after checking the text.
4. Run `msgfmt --check -o /dev/null po/<lang>.po` and `make test TESTS=test-i18n`.

## Preview the website

Run `make website` to build the site or `make website-serve` to preview it. Installation snippets on the home page come from [Getting Started](docs/user/overview.md#installation). See the [website README](website/README.md) for its dependencies and build layout.

## Developer guides

- [Architecture](docs/development/architecture.md) and [developer handbook](docs/development/index.md)
- [Release and packaging guide](docs/development/releasing.md)
