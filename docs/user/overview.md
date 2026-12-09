# Nuvasha Launcher

<div class="doc-brand" align="center">
  <img class="doc-brand-icon" alt="" src="../../data/icons/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg" width="40" height="40" align="absmiddle">
  <span class="doc-brand-title"><strong>Nuvasha Launcher</strong></span>
</div>

<p align="center">
  A lightweight, native Linux Minecraft launcher built with GTK 4 and libadwaita.
</p>

## Features

- **Separate instances for everything.** Each instance keeps its own Minecraft version, mod loader, Java runtime, settings, mods, resource packs, shader packs, worlds, servers, datapacks, icon, and logs. Instances can be duplicated, renamed, moved, exported, or deleted independently.
- **Modrinth built in.** Browse and search mods, modpacks, resource packs, shader packs, and per-world datapacks; install in one click with dependency handling, batch installs, and update checks.
- **Every major mod loader.** Vanilla, Fabric, Quilt, Forge, and NeoForge, with automatic profile merging or installer handling as each loader requires.
- **Java handled for you.** Detects installed runtimes, recommends a compatible one for each instance, remembers custom paths, and downloads SHA-256-verified Eclipse Temurin builds when none is suitable.
- **Worlds, servers, and logs.** Import and manage worlds and their datapacks, reorder worlds and servers by drag and drop, see live server ping and player counts, and read, search, copy, or open the game log from the launcher.
- **Accounts and skins.** Microsoft sign-in with the device-code flow, offline accounts once a Microsoft account is added, per-launch account switching, and skin/cape management with a 3D preview.
- **Launch tuning.** Global and per-instance defaults for memory, JVM arguments, window size, fullscreen, dedicated GPU offload, GameMode, and MangoHud.
- **Modpack files.** Import and export `.mrpack` archives with checksum verification, or install straight from the Modrinth browser.
- **Command-line interface.** Create, list, export, or remove instances, import and export modpacks, manage accounts, list worlds and servers, list or download Java, and clear the download cache. Launch headlessly, optionally straight into a world or server, and use JSON output for scripts (`nuvashalauncher --help`).
- **Native, translated, and packaged.** GTK 4 and libadwaita, 28 languages, and Flatpak plus Fedora, Debian, and Arch packages.

## Installation

Published packages cover `x86_64` and `aarch64` for Flatpak, Fedora, and Debian. The Arch repository provides packages for `x86_64`.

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

These packages are built for Debian 14 (Forky).

### Arch

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.asc | sudo pacman-key --add -
sudo pacman-key --lsign-key 5AB7274D8F929725BED8D68DE2BE7F035584147A
printf '\n[nuvashalauncher]\nServer = https://nuvashalauncher.github.io/NuvashaLauncher/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu nuvashalauncher
```

## Documentation

- [Website](https://nuvashalauncher.github.io/NuvashaLauncher/)
- [Troubleshooting](troubleshooting.md)
- [Command-line reference](../../data/man/nuvashalauncher.1)
- [Building & contributing](../../CONTRIBUTING.md)
- [Architecture overview](../development/architecture.md)
- [Security policy](../../SECURITY.md)
- Packaging guides: [Flatpak](../../packaging/flatpak/README.md), [Debian](../../packaging/debian/README.md), [Fedora](../../packaging/rpm/README.md), [Arch](../../packaging/arch/README.md)

## License

Nuvasha Launcher is licensed under the GNU General Public License v3.0 only. See [LICENSE](../../LICENSE).

## Disclaimer

NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.
