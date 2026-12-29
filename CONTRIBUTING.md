# Contributing to Nuvasha Launcher

## Build and test locally

Building Nuvasha Launcher requires GCC (C17), Meson, Ninja, pkg-config, and development packages for GTK 4, libadwaita 1.8 or newer, GLib/GIO, `json-glib`, `libsoup-3.0`, `libarchive`, `libsecret-1`, `libepoxy`, `md4c-html`, and `libxml-2.0`. Install gettext for `msgfmt` and the GLib build tools for `glib-compile-resources` and `glib-compile-schemas`.

```sh
meson setup build
meson compile -C build
meson test -C build
```

The application binary is `build/src/nuvashalauncher`. To run an uninstalled build directly from the build tree with its compiled GSettings schema and translations, run `meson devenv -C build nuvashalauncher`.

## Before opening a pull request

Keep changes focused. Describe what changed and how you verified it. Run the checks affected by your change and report anything you could not run.

```sh
meson setup build -Dwerror=true && meson compile -C build && meson test -C build --print-errorlogs
meson setup build-debug --buildtype=debug -Db_sanitize=address,undefined && meson test -C build-debug --print-errorlogs
meson setup build-analyze -Dstatic_analysis=true -Dwerror=true && meson compile -C build-analyze
meson test -C build validate-translations
```

See [Writing and running tests](docs/development/tests.md) to filter tests or run individual suites. Report security issues using the [security policy](SECURITY.md).

## Update a translation

1. Mark user-facing C strings with `_()`, `N_()` for static tables, or `ngettext()` for plurals. In GTK templates, use `translatable="yes"`.
2. Add new translatable files to `po/POTFILES.in` and run `meson compile -C build nuvashalauncher-update-po`.
3. Review the translation and remove `fuzzy` markers after checking the text.
4. Run `meson test -C build validate-translations test-i18n`.

## Update player help

Edit the corresponding Mallard topic in `help/C/`. For a new task, add a
`.page` file, match its ID to the filename and link it to a guide section.
Add its filename to `help/pages`. Preview with `yelp help/C/` and build the
website to check the sources, links and generated pages.
Keep installation instructions in [the installation guide](docs/install.md).

## Preview the website

Run `meson setup build-web -Dlauncher=false -Dtests=false -Dwebsite=true && meson compile -C build-web website` to build the site, or `meson compile -C build-web website-serve` to preview it. Installation snippets on the home page come from [Installation](docs/install.md). See the [website README](website/README.md) for its dependencies and build layout.

## Developer guides

- [Architecture](docs/development/architecture.md) and [developer handbook](docs/development/index.md)
- [Release and packaging guide](docs/development/releasing.md)
