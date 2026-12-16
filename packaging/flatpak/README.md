# Flatpak packaging

Builds Nuvasha Launcher from the current checkout against the GNOME 51 runtime (`org.gnome.Platform//51`).

## Local build

Install `flatpak` and `flatpak-builder`, make sure Flathub is configured, and run from the repository root:

```sh
flatpak remote-add --user --if-not-exists flathub \
  https://flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --install --default-branch=stable --force-clean \
  --install-deps-from=flathub \
  build/flatpak \
  packaging/flatpak/io.github.nuvashalauncher.nuvashalauncher.yml
flatpak run io.github.nuvashalauncher.nuvashalauncher
```
