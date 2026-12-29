# Website

Run the [build commands](#build) from the repository root. Each build replaces `website/build/`. Make changes in the sources below.

| To change | Edit |
| --- | --- |
| Homepage and shared layout | `pages/index.html` and `templates/template.html` |
| Styles, scripts and media | `resources/` and the AppStream screenshots in `data/desktop/screenshots/` |
| Installation page and homepage commands | `docs/install.md` |
| Contributor and developer guides | `CONTRIBUTING.md`, `docs/*.md` and `packaging/*/README.md` |
| Terminal reference and release history | `data/man/nuvashalauncher.1` and `NEWS` |

For rendering changes, start with `src/build.c` for page registration, `src/help.c` for Mallard Help rendering and link validation, `src/render.c` for Markdown and Mermaid, or `src/man.c` for the supported roff macros.

## Player help

[Edit the Mallard source](../CONTRIBUTING.md#update-documentation) once for Yelp and the website. The C generator validates the Mallard pages, converts them directly to the site's native HTML, and checks all local links and fragments in `src/help.c`. Compare a topic at `http://localhost:8000/help/index.html` with the same topic in Yelp.

## Build

If the Mallard 1.0 RelaxNG schema is installed (or pointed to by `MALLARD_SCHEMA`), the generator also validates every `.page` file against it via libxml2.

The homepage and asset URLs use the version from the root `meson.build`. Rebuild the site after changing it.

The generator requires GCC (C17), Meson, Ninja, pkg-config and development files for GLib/GIO, libxml2 and MD4C. The browser loads Mermaid on pages that contain diagrams. The preview target also needs libsoup 3.

| Distribution | Generator | Local preview |
| --- | --- | --- |
| Fedora | `gcc meson ninja-build pkgconf-pkg-config glib2-devel libxml2-devel md4c-devel` | `libsoup3-devel` |
| Debian | `build-essential meson ninja-build pkg-config libglib2.0-dev libxml2-dev libmd4c-dev libmd4c-html0-dev` | `libsoup-3.0-dev` |
| Arch | `gcc meson ninja pkgconf glib2 libxml2 md4c` | `libsoup3` |

```sh
meson setup build-web -Dlauncher=false -Dtests=false -Dwebsite=true
meson compile -C build-web website        # build into website/build/
meson compile -C build-web website-serve  # serve the existing build at http://localhost:8000
```

After editing a page, rerun `meson compile -C build-web website` in another terminal and refresh your browser.

For a custom output, run `meson compile -C build-web nuvasha-website` and then `./build-web/website/nuvasha-website path/to/output`. Use an empty directory or a previously generated directory containing the `.nuvasha-website-build` marker.

Both `Checks` and `Release` reuse `website-build.yml` to run the Meson `website` target.
`Checks` verifies that the site builds on every push and pull request.
`Release` deploys the website together with the newly signed package
repositories to GitHub Pages only when a `v*` release tag is pushed (or on
manual dispatch) and every check, package build, and GitHub Release succeeds.
