<p align="center">
  <img alt="Nuvasha Launcher" src="data/nuvashalauncher-logo.svg" width="40%">
</p>

<p align="center">
  A lightweight, native Linux Minecraft launcher built with GTK 4 and libadwaita.
</p>

## Features

- Separate Minecraft instances with their own worlds, datapacks, servers, mods, settings, loaders, Java runtimes, icons, and logs. Instances can be duplicated, renamed, moved, exported, or deleted independently.
- Support for Vanilla, Fabric, Quilt, Forge, and NeoForge, plus a built-in Eclipse Temurin Java downloader that checks SHA-256 hashes and highlights the recommended Java version for each instance.
- Modrinth browser for mods, resource packs, shader packs, per-world datapacks, and modpacks, along with local `.mrpack` import and export with checksum verification.
- World and per-world datapack management, live Minecraft server status/ping/player counts, drag-and-drop reordering for worlds and servers, global and per-instance launch defaults, and toggles for dedicated GPU offload, GameMode, and MangoHud.
- Microsoft account sign-in (with optional offline accounts once a Microsoft account is added), per-launch account switching, and skin/cape management.
- Command-line interface for listing and managing instances, accounts, worlds, and servers, or launching directly into a world or server (`nuvashalauncher --help`).

## Installation

### Flatpak

```sh
curl -fLO "https://github.com/NuvashaLauncher/NuvashaLauncher/releases/latest/download/nuvashalauncher-$(uname -m).flatpak"
flatpak install ./nuvashalauncher-$(uname -m).flatpak
```

### Fedora

```sh
sudo dnf install "https://github.com/NuvashaLauncher/NuvashaLauncher/releases/latest/download/nuvashalauncher-$(uname -m).rpm"
```

### Debian / Ubuntu

```sh
curl -fLO "https://github.com/NuvashaLauncher/NuvashaLauncher/releases/latest/download/nuvashalauncher-$(dpkg --print-architecture).deb"
sudo apt install ./nuvashalauncher-$(dpkg --print-architecture).deb
```

### Arch Linux

```sh
sudo pacman -U "https://github.com/NuvashaLauncher/NuvashaLauncher/releases/latest/download/nuvashalauncher-x86_64.pkg.tar.zst"
```

## Documentation

- [Building & contributing](CONTRIBUTING.md)
- [Architecture overview](docs/architecture.md)
- [Security policy](SECURITY.md)
- Packaging guides: [Flatpak](packaging/flatpak/README.md), [Debian/Ubuntu](packaging/debian/README.md), [Fedora/RPM](packaging/rpm/README.md), [Arch Linux](packaging/arch/README.md)

## License

Nuvasha Launcher is licensed under the GNU General Public License v3.0 only. See [LICENSE](LICENSE).

## Disclaimer

NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.
