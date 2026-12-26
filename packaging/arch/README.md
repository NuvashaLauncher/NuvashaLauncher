# Arch packaging

Builds a native Arch package (`.pkg.tar.zst`) using `packaging/arch/PKGBUILD`.

## Local build

Install the build and runtime dependencies:

```sh
sudo pacman -S --needed base-devel meson ninja gettext pkgconf desktop-file-utils appstream \
  gtk4 libadwaita libepoxy md4c libxml2 json-glib libsoup3 libarchive libsecret \
  hicolor-icon-theme shared-mime-info
```

From the repository root, create the source archive and run `makepkg`:

```sh
VERSION=$(sed -n "s/^[[:space:]]*version:[[:space:]]*'\([^']*\)'.*/\1/p" meson.build | head -n1)
git archive --format=tar.gz --prefix="nuvashalauncher-${VERSION}/" HEAD \
  -o packaging/arch/"nuvashalauncher-${VERSION}.tar.gz"
(cd packaging/arch && _pkgver="${VERSION}" makepkg -sf)
```

Install the built package:

```sh
sudo pacman -U packaging/arch/nuvashalauncher-*.pkg.tar.zst
```
