# Debian packaging

Builds a native `.deb` package using the metadata in `packaging/debian/`.

## Local build

Install the build dependencies:

```sh
sudo apt install build-essential debhelper devscripts meson ninja-build \
  desktop-file-utils appstream pkgconf gettext libglib2.0-dev libgtk-4-dev \
  libadwaita-1-dev libepoxy-dev libmd4c-dev libmd4c-html0-dev libxml2-dev \
  libjson-glib-dev libsoup-3.0-dev libarchive-dev libsecret-1-dev
```

From the repository root, build the committed source at `HEAD` in a temporary directory. The packages will be written next to the extracted source tree.

```sh
build_dir=$(mktemp -d)
mkdir "$build_dir/source"
git archive --format=tar HEAD > "$build_dir/source.tar"
tar -xf "$build_dir/source.tar" -C "$build_dir/source"

(
  cd "$build_dir/source" || exit
  cp -r packaging/debian ./debian
  packaging/debian/make-changelog.sh > debian/changelog
  dpkg-buildpackage -us -uc -b
)
```

Install the resulting package:

```sh
sudo apt install "$build_dir"/nuvashalauncher_*.deb
```
