# Fedora packaging

The build reads `packaging/rpm/nuvashalauncher.spec` and the version from your checkout, but archives only files in `HEAD`. Check `git status` first so the package version matches the source.

## Local build

Install the build dependencies:

```sh
sudo dnf install rpm-build rpmdevtools \
  gcc meson ninja-build gettext itstool pkgconf-pkg-config \
  glib2-devel gtk4-devel libadwaita-devel libepoxy-devel md4c-devel libxml2-devel \
  json-glib-devel libsoup3-devel libarchive-devel libsecret-devel \
  desktop-file-utils appstream
```

From the repository root, create the source tarball and build the RPM:

```sh
VERSION=$(meson introspect --projectinfo meson.build | python3 -c "import json,sys; print(json.load(sys.stdin)['version'])")
rpmdev-setuptree
git archive --format=tar.gz --prefix="nuvashalauncher-${VERSION}/" HEAD \
  -o ~/rpmbuild/SOURCES/"nuvashalauncher-${VERSION}.tar.gz"
rpmbuild -ba --define "_version ${VERSION}" packaging/rpm/nuvashalauncher.spec
```
