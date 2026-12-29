# Debian packaging

The build takes both the source and `packaging/debian/` from `HEAD`. Uncommitted changes stay out of the package.

## Local build

Install the build dependencies:

```sh
sudo apt install build-essential debhelper devscripts meson ninja-build \
  desktop-file-utils appstream pkgconf gettext itstool libglib2.0-dev libgtk-4-dev \
  libadwaita-1-dev libepoxy-dev libmd4c-dev libmd4c-html0-dev libxml2-dev \
  libjson-glib-dev libsoup-3.0-dev libarchive-dev libsecret-1-dev
```

Run these commands from the repository root. The packages land in `$build_dir`.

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
