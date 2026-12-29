# Flatpak packaging

Flatpak builds the current working tree against the GNOME 51 runtime (`org.gnome.Platform//51`).

## Local build

Install `flatpak` and `flatpak-builder`. Run the commands below from the repository root. The build clears `build/flatpak` and installs the app for your user account.

```sh
flatpak remote-add --user --if-not-exists flathub \
  https://flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --install --default-branch=stable --force-clean \
  --install-deps-from=flathub \
  build/flatpak \
  packaging/flatpak/io.github.nuvashalauncher.nuvashalauncher.yml
flatpak run io.github.nuvashalauncher.nuvashalauncher
```

## Translations in releases

The repository uses Flatpak Builder’s default locale splitting. Publish both the app and its matching `.Locale` extension for each architecture. Flatpak selects languages from the installation’s language settings.

The [release workflow](../../.github/workflows/release-flatpak.yml) also runs [package-flatpak.sh](../../build-aux/package-flatpak.sh) to export a standalone bundle from the same build tree. This file includes all app translations because users installing it directly may have no Nuvasha remote. Only the standalone bundle goes on the GitHub release. The two files in `repo-bundles/` are inputs to the signed repository.

CI installs the standalone bundle first, then removes it and installs from a temporary repository with Spanish selected. Both installs must provide the Spanish interface and Help.
