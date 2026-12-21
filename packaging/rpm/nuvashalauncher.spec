Name:           nuvashalauncher
# The version lives only in the root VERSION file: pass it with
# --define "_version $(tr -d '[:space:]' < VERSION)".
Version:        %{?_version}%{!?_version:%{error:define _version from the VERSION file}}
Release:        1%{?dist}
Summary:        Simple, powerful Minecraft launcher

# Source code is GPL-3.0-only; AppStream metainfo XML is CC0-1.0
License:        GPL-3.0-only AND CC0-1.0
URL:            https://nuvashalauncher.github.io/NuvashaLauncher/
Source0:        https://github.com/NuvashaLauncher/NuvashaLauncher/archive/v%{version}/%{name}-%{version}.tar.gz

BuildRequires:  appstream
BuildRequires:  desktop-file-utils
BuildRequires:  gcc
BuildRequires:  gettext
BuildRequires:  make
BuildRequires:  pkgconfig(epoxy)
BuildRequires:  pkgconfig(md4c-html)
BuildRequires:  pkgconfig(libxml-2.0)
BuildRequires:  pkgconfig(gio-unix-2.0)
BuildRequires:  pkgconfig(gtk4) >= 4.10
BuildRequires:  pkgconfig(json-glib-1.0)
BuildRequires:  pkgconfig(libadwaita-1) >= 1.8
BuildRequires:  pkgconfig(libarchive)
BuildRequires:  pkgconfig(libsecret-1)
BuildRequires:  pkgconfig(libsoup-3.0)

Requires:       hicolor-icon-theme
Requires:       shared-mime-info
Recommends:     gamemode
Recommends:     mangohud
Suggests:       flite

%description
Nuvasha is a free and open-source launcher for Minecraft: Java Edition on Linux.

%prep
%autosetup -p1

%build
%make_build CC="%{__cc}" PREFIX="%{_prefix}" \
    CFLAGS="%{build_cflags}" \
    LDFLAGS="%{build_ldflags}"

%install
%make_install PREFIX="%{_prefix}"
find %{buildroot}%{_datadir}/mime -mindepth 1 -maxdepth 1 ! -name packages -exec rm -rf {} +

%find_lang %{name}

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/io.github.nuvashalauncher.nuvashalauncher.desktop
appstreamcli validate --no-net %{buildroot}%{_datadir}/metainfo/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml
%make_build test CC="%{__cc}" PREFIX="%{_prefix}" \
    CFLAGS="%{build_cflags}" \
    LDFLAGS="%{build_ldflags}"

%files -f %{name}.lang
%license LICENSE
%doc README.md
%{_bindir}/nuvashalauncher
%{_datadir}/nuvashalauncher/
%{_datadir}/applications/io.github.nuvashalauncher.nuvashalauncher.desktop
%{_datadir}/dbus-1/services/io.github.nuvashalauncher.nuvashalauncher.service
%{_datadir}/bash-completion/completions/nuvashalauncher
%{_mandir}/man1/nuvashalauncher.1*
%{_datadir}/glib-2.0/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml
%{_datadir}/icons/hicolor/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg
%{_datadir}/icons/hicolor/symbolic/apps/io.github.nuvashalauncher.nuvashalauncher-symbolic.svg
%{_datadir}/metainfo/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml
%{_datadir}/mime/packages/io.github.nuvashalauncher.nuvashalauncher.xml

%changelog
* Wed Dec 16 2026 aKpobzwviq <nuvashalauncher@gmail.com> - %{version}-%{release}
- Release notes for every version are in CHANGELOG.md
