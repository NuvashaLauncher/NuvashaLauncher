# Website

Static site for Nuvasha Launcher. `build.c` renders the sources below into `website/build/`, which is generated and gitignored.

| Path | Kind | Purpose |
| --- | --- | --- |
| `build.c` | source | Page registry, templates, asset copying and atomic publication. |
| `render.c` | source | Markdown, links, headings, tables of contents and Mermaid blocks. |
| `man.c` | source | HTML renderer for the roff macros used by the CLI man page. |
| `serve.c` | source | Local HTTP preview using libsoup 3. |
| `template.html` | source | Shared page shell: header, navigation and footer. |
| `pages/` | source | Hand-written page bodies. Today only `index.html`; every other page is generated. |
| `assets/` | source | Stylesheet and website-only images and video. |
| `build/` | **generated** | Output of `build.c`. Never edit or commit it. |

Most documentation pages are not written in this directory. They are generated from repository documents and other sources:

- `docs/overview.md` (overview and homepage installation commands), `CONTRIBUTING.md`, `SECURITY.md`, `CODE_OF_CONDUCT.md`
- `docs/architecture.md`, `docs/troubleshooting.md` and `docs/development/*.md`
- `data/nuvashalauncher.1` (the CLI man page)
- `packaging/*/README.md`
- `CHANGELOG.md`

Shared AppStream screenshots stay in `docs/screenshots/` and are copied into the build. Change the source document, not `build/`.

## Build

The generator requires a C17 compiler, Make, pkg-config and development files for GLib/GIO, libxml2 and MD4C. It also uses Mermaid CLI (`mmdc` on `PATH`, installable with Node.js 24 and npm) to render the architecture diagrams as static images. The published site runs without JavaScript. The preview target also needs libsoup 3.

| Distribution | Generator | Local preview |
| --- | --- | --- |
| Fedora | `gcc make pkgconf-pkg-config glib2-devel libxml2-devel md4c-devel` | `libsoup3-devel` |
| Debian | `build-essential pkg-config libglib2.0-dev libxml2-dev libmd4c-dev libmd4c-html0-dev` | `libsoup-3.0-dev` |
| Arch | `gcc make pkgconf glib2 libxml2 md4c` | `libsoup3` |

```sh
npm install -g @mermaid-js/mermaid-cli@12.2.0
make website        # build into website/build/
make website-serve  # build and serve at http://localhost:8000
```

For a custom output, run `make build/nuvasha-website` and then `./build/nuvasha-website path/to/output`. Use an empty directory or a previously generated directory containing the `.nuvasha-website-build` marker.

The `Checks` and `Website` workflows use `website-build.yml` to run `make website`.
`Website` deploys site updates with the existing signed package repositories.
For pushes that change `VERSION`, `Release` builds the website, adds the newly
signed package repositories and deploys them together.
