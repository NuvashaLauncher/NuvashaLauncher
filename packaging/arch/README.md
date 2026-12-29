# Arch packaging

The build reads `packaging/arch/PKGBUILD` and the version from your checkout, but archives only files in `HEAD`. Check `git status` first so the package version matches the source.

## Local build

Install the build and runtime dependencies:

```sh
sudo pacman -S --needed base-devel meson ninja gettext itstool pkgconf desktop-file-utils appstream \
  gtk4 libadwaita libepoxy md4c libxml2 json-glib libsoup3 libarchive libsecret \
  hicolor-icon-theme shared-mime-info
```

From the repository root, create the source archive and run `makepkg`:

```sh
VERSION=$(meson introspect --projectinfo meson.build | python3 -c "import json,sys; print(json.load(sys.stdin)['version'])")
git archive --format=tar.gz --prefix="nuvashalauncher-${VERSION}/" HEAD \
  -o packaging/arch/"nuvashalauncher-${VERSION}.tar.gz"
(cd packaging/arch && _pkgver="${VERSION}" makepkg -sf)
```

Install the built package:

```sh
sudo pacman -U packaging/arch/nuvashalauncher-*.pkg.tar.zst
```
