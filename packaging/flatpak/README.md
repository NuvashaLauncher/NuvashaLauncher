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
