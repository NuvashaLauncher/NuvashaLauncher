# Releasing Nuvasha Launcher

## Prepare the release

1. Update `version:` in `meson.build` and add the new top entry to `CHANGELOG.md` using `## [<version>]`.
2. In the AppStream template, replace the current `@VERSION@` entry with its released version. Add a new first entry with `version="@VERSION@"`, the release date, and its description.
3. Run the version synchronization test and build the metadata and website.

```sh
meson test -C build test-version-sync
meson test -C build --suite validate
meson setup build-web -Dlauncher=false -Dtests=false -Dwebsite=true && meson compile -C build-web website
```

## Build and publish

The [Release workflow](../../.github/workflows/release.yml) runs when a `v*` tag (for example `v3.7`, matching `version:` in `meson.build`) is pushed, or when dispatched manually. It builds artifacts for the same commit as the [Checks workflow](../../.github/workflows/ci.yml) and waits for those checks to pass before publishing or deploying. The release job publishes the packages, checksums, and changelog notes to GitHub. The Pages job deploys the site and signed package repositories.

| Workflow | Container | Runs | Artifact |
|---|---|---|---|
| `release-debian.yml` | `debian:forky` | `x86_64`, `aarch64` | `.deb` |
| `release-fedora.yml` | `fedora:45` | `x86_64`, `aarch64` | `.rpm` |
| `release-arch.yml` | `archlinux:latest` | `x86_64` | `.pkg.tar.zst` |
| `release-flatpak.yml` | `fedora:45` (privileged) | `x86_64`, `aarch64` | `.flatpak` |
| `website-build.yml` | runner | `x86_64` | static website (`website/build`) |
| `release.yml` (`arch-repo`) | `archlinux:latest` | one job | signed Arch package repository |
| `release.yml` (`publish`) | runner | one job | GitHub Release with `SHA256SUMS` and notes from `CHANGELOG.md` |
| `release.yml` (`publish-pages`) | runner | one job | Pages deployment with the website and signed package repositories |

Run a package or website workflow on its own from the Actions tab to build artifacts without publishing. For a release dry run, dispatch the Release workflow with a `test_tag` starting with `ci-test-`. This creates a prerelease under that tag and skips Pages deployment.

See the packaging guides for local builds: [Arch](../../packaging/arch/README.md), [Debian](../../packaging/debian/README.md), [Fedora](../../packaging/rpm/README.md), and [Flatpak](../../packaging/flatpak/README.md).
