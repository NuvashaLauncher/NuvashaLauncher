# Contributing to Nuvasha Launcher

For bugs, include the launcher version, package type, steps to reproduce and what you expected. Remove private information from logs. Report [security issues](#security) and [conduct concerns](#code-of-conduct) privately.

## Build and run

Use GCC with C17 support, Meson 1.1 or newer, Ninja, pkg-config, gettext and the GLib build tools. Install development packages for GTK 4, GdkPixbuf, libadwaita 1.8 or newer, GLib/GIO, JSON-GLib, libsoup 3, libarchive, libsecret, libepoxy, md4c-html and libxml2.

```sh
meson setup build
meson compile -C build
meson devenv -C build nuvashalauncher
```

Use `meson devenv` to pick up the local settings schema, translations and Help pages. If you started with a website-only build, run `meson configure build -Dlauncher=true -Dtests=true` before compiling. For package checks, see [Releasing](docs/releasing.md).

## Change a feature

For example, if importing a world fails, trace the request from the file picker to the archive reader.

- Change the file picker or completion message in `src/ui/pages/worlds-page-import.c`. Keep the layout in `data/resources/ui/worlds-page.ui`.
- Change archive handling in `src/core/minecraft/world-import.c`. Keep the operation usable without a window. The page runs it through a shared worker and refreshes the world list on success.
- Extend `tests/integration/test-archive-fd.c` with a small archive that reproduces the issue. Check the resulting save and what remains after a failed import.

Follow the [architecture guide](docs/architecture.md) for state ownership and background work. Use the surrounding GNOME C style, automatic cleanup for owned values and the project prefix for exported names. If the code has to work around a library bug, explain why beside the workaround.

Run the [affected tests](docs/testing.md) before submitting. Describe the behavior change and how you verified it. Include screenshots for visible changes and mention any checks you could not run.

## Translate the interface

Mark translatable text with `_()`, `N_()` for static entries or `ngettext()` for plurals. In GTK templates, use `translatable="yes"`. Register new source files in `po/POTFILES.in`.

```sh
meson compile -C build nuvashalauncher-update-po
bash build-aux/check-translations.sh --check-po
meson test -C build validate-translations
```

Review changed translations before removing fuzzy markers.

## Update documentation

Choose the source that matches what changed. The website publishes these files directly.

- For player tasks, edit `help/C/`. Explain prerequisites, choices and consequences that the interface leaves unclear. Use the labels players see. For a new topic, match the page ID to the filename without `.page`, link it to a guide section and list the filename in `help/pages`.
- For terminal options and examples, edit `data/man/nuvashalauncher.1`.
- For package commands, edit [installation instructions](docs/install.md). For archive and patch compatibility, edit [format notes](docs/formats.md).

Preview player Help with `yelp help/C/` or press F1 in the development build. [Build the website](website/README.md#build) to check the Mallard files and links.

## Security

[Report a vulnerability privately on GitHub](https://github.com/NuvashaLauncher/NuvashaLauncher/security/advisories/new). Keep details out of public issues, discussions and pull requests. Include the affected version or commit, package type, steps to reproduce, expected impact and relevant logs with credentials and personal data removed.

Report problems in Nuvasha’s authentication, credential storage, log filtering, archive extraction, path checks, download restrictions, verification, Java execution or sandbox integration. Report defects in Minecraft, Java, loaders, third-party content and upstream services to their maintainers. If third-party content bypasses Nuvasha’s protections, report that bypass here.

Maintainers support the latest stable release and the main branch. Older releases receive no backports. Maintainers fix confirmed issues privately and release fixes before public disclosure. Advisories credit reporters unless they request anonymity.

## Code of conduct

Everyone is welcome regardless of background, identity, disability or experience. Be respectful, give constructive feedback and respect privacy. Harassment, discrimination, personal attacks, sexualized conduct and sharing private information without permission are unacceptable. This applies in project spaces and when representing the project elsewhere.

Report incidents privately to [the maintainers](mailto:nuvashalauncher@gmail.com). Maintainers protect reporters’ privacy and safety, investigate promptly and fairly, and may edit or remove contributions. They explain moderation decisions when appropriate.

Responses depend on severity and repetition. They range from a private correction and possible request for an apology to a warning with a no-contact period, a temporary suspension or a permanent ban. No-contact restrictions also apply outside project spaces.

Adapted from the [Contributor Covenant 2.1](https://www.contributor-covenant.org/version/2/1/code_of_conduct.html).
