# Nuvasha Launcher

<p align="center">
  <img alt="Nuvasha Launcher" src="docs/nuvashalauncher-logo.svg" width="40%">
</p>

<p align="center">
  A lightweight, native Linux Minecraft launcher built with GTK 4 and libadwaita (1.8 or newer).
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
flatpak install 'https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.flatpakref'
```

### Fedora

```sh
sudo dnf config-manager addrepo --from-repofile=https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.repo
sudo dnf install nuvashalauncher
```

### Debian

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.gpg | sudo tee /usr/share/keyrings/nuvashalauncher.gpg >/dev/null
echo "deb [signed-by=/usr/share/keyrings/nuvashalauncher.gpg] https://nuvashalauncher.github.io/NuvashaLauncher/apt stable main" | sudo tee /etc/apt/sources.list.d/nuvashalauncher.list >/dev/null
sudo apt update && sudo apt install nuvashalauncher
```

### Arch

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.asc | sudo pacman-key --add -
sudo pacman-key --lsign-key 5AB7274D8F929725BED8D68DE2BE7F035584147A
printf '\n[nuvashalauncher]\nServer = https://nuvashalauncher.github.io/NuvashaLauncher/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu nuvashalauncher
```

## Documentation

- [Website](https://nuvashalauncher.github.io/NuvashaLauncher/)
- [Building & contributing](CONTRIBUTING.md)
- [Architecture overview](docs/architecture.md)
- [Security policy](SECURITY.md)
- Packaging guides: [Flatpak](packaging/flatpak/README.md), [Debian](packaging/debian/README.md), [Fedora](packaging/rpm/README.md), [Arch](packaging/arch/README.md)

## License

Nuvasha Launcher is licensed under the GNU General Public License v3.0 only. See [LICENSE](LICENSE).

## Disclaimer

NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.
