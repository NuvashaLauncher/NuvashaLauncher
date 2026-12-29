# Website

Static site for Nuvasha Launcher. `src/build.c` renders the sources below into `website/build/`, which is generated and gitignored.

| Path | Kind | Purpose |
| --- | --- | --- |
| `src/build.c` | source | Page registry, templates, asset copying and atomic publication. |
| `src/render.c` | source | Markdown, links, headings, tables of contents and Mermaid blocks. |
| `src/man.c` | source | HTML renderer for the roff macros used by the CLI man page. |
| `src/serve.c` | source | Local HTTP preview using libsoup 3. |
| `templates/template.html` | source | Shared page shell: header, navigation and footer. |
| `pages/` | source | Hand-written page bodies. Today only `index.html`; every other page is generated. |
| `resources/` | source | Stylesheet, browser script, and website-only images and video. |
| `build/` | **generated** | Output of `src/build.c`. Never edit or commit it. |

Most documentation pages are not written in this directory. They are generated from repository documents and other sources:

- `docs/install.md` (installation page and homepage commands), `CONTRIBUTING.md` (including reporting policies)
- `docs/formats.md`, `docs/architecture.md`, `docs/testing.md` and `docs/releasing.md`
- `data/man/nuvashalauncher.1` (the CLI man page)
- `packaging/*/README.md`
- `NEWS`

Shared AppStream screenshots live in `data/desktop/screenshots/` and are copied into the build. Change the source document, not `build/`.

## Player help

Edit the Mallard pages in `help/C/` at the repository root. List each filename once
in `help/pages`. The launcher installs those files for Yelp. The site validates the
same guide and wraps each Yelp article in the shared documentation template. Open `help/index.html` in the preview.

## Build

Install Python 3 with lxml, Yelp Tools, Yelp XSL, the Mallard RNG schemas and xmllint
in addition to the packages below. Set `MALLARD_SCHEMA` if the Mallard 1.0
schema is outside `/usr/share/xml/mallard/1.0/`.

The generator uses the project version from the root `meson.build` through the generated `config.h`. Rebuild the generator after changing the version so the homepage and asset URLs pick it up.

The generator requires GCC (C17), Meson, Ninja, pkg-config and development files for GLib/GIO, libxml2 and MD4C. The browser loads Mermaid on pages that contain diagrams. The preview target also needs libsoup 3.

| Distribution | Generator | Local preview |
| --- | --- | --- |
| Fedora | `gcc meson ninja-build pkgconf-pkg-config glib2-devel libxml2-devel md4c-devel` | `libsoup3-devel` |
| Debian | `build-essential meson ninja-build pkg-config libglib2.0-dev libxml2-dev libmd4c-dev libmd4c-html0-dev` | `libsoup-3.0-dev` |
| Arch | `gcc meson ninja pkgconf glib2 libxml2 md4c` | `libsoup3` |

```sh
meson setup build-web -Dlauncher=false -Dtests=false -Dwebsite=true
meson compile -C build-web website        # build into website/build/
meson compile -C build-web website-serve  # build and serve at http://localhost:8000
```

For a custom output, run `meson compile -C build-web nuvasha-website` and then `./build-web/website/nuvasha-website path/to/output`. Use an empty directory or a previously generated directory containing the `.nuvasha-website-build` marker.

Both `Checks` and `Release` reuse `website-build.yml` to run the Meson `website` target.
`Checks` verifies that the site builds on every push and pull request.
`Release` deploys the website together with the newly signed package
repositories to GitHub Pages only when a `v*` release tag is pushed (or on
manual dispatch) and every check, package build, and GitHub Release succeeds.
