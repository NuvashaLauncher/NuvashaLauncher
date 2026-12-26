# Fedora packaging

Builds an RPM package for Fedora using `packaging/rpm/nuvashalauncher.spec`.

## Local build

Install the build dependencies:

```sh
sudo dnf install rpm-build rpmdevtools \
  gcc meson ninja-build gettext pkgconf-pkg-config \
  glib2-devel gtk4-devel libadwaita-devel libepoxy-devel md4c-devel libxml2-devel \
  json-glib-devel libsoup3-devel libarchive-devel libsecret-devel \
  desktop-file-utils appstream
```

From the repository root, create the source tarball and build the RPM:

```sh
VERSION=$(sed -n "s/^[[:space:]]*version:[[:space:]]*'\([^']*\)'.*/\1/p" meson.build | head -n1)
rpmdev-setuptree
git archive --format=tar.gz --prefix="nuvashalauncher-${VERSION}/" HEAD \
  -o ~/rpmbuild/SOURCES/"nuvashalauncher-${VERSION}.tar.gz"
rpmbuild -ba --define "_version ${VERSION}" packaging/rpm/nuvashalauncher.spec
```
