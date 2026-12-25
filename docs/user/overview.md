# Getting Started

A lightweight launcher for Minecraft: Java Edition, exclusively available for Linux.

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
echo "deb [signed-by=/usr/share/keyrings/nuvashalauncher.gpg] https://nuvashalauncher.github.io/NuvashaLauncher/apt forky main" | sudo tee /etc/apt/sources.list.d/nuvashalauncher.list >/dev/null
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

## Start your first game

1. Open the accounts menu and sign in with a Microsoft account that owns Minecraft: Java Edition.
2. Create an instance and pick a Minecraft version. Choose Vanilla or select a compatible version of Fabric, Quilt, Forge, or NeoForge.
3. Select **Play**. Nuvasha prepares the instance, downloads the game files it needs, and starts Minecraft. The first launch may take longer than later launches.

Each instance keeps its own worlds, mods, and settings. Open **Instance Settings** to change its game version, loader, Java runtime, minimum/maximum RAM (and legacy Java 7 PermGen), or bind a specific account to that instance. You can also configure **Hide launcher on game launch** and **Show logs on crash** in **Preferences**, duplicate an instance selectively (choosing which folders and stats to copy), or create `.desktop` shortcuts from an instance’s menu (optionally targeting a specific world, server, or offline username). If a launch fails, open the instance’s **Logs** tab — where you can also inspect older saved logs and crash reports or upload logs to `mclo.gs`, `0x0.st`, or `dpaste` — and see [Troubleshooting](troubleshooting.md).

## Manage content

Open the instance’s Mods, Shader Packs, or Resource Packs tab to browse **Modrinth** or **CurseForge**, inspect project details natively, and choose a version compatible with the instance. To enable CurseForge browsing and downloads, set your CurseForge API key in **Preferences → Mods & modpacks**. To manage datapacks, open **Worlds**, find the world, and choose **Datapacks** from its menu.

Click any installed item to inspect its details, lock or unlock updates, open its project page, open its folder, or enable/disable and delete it. Use the installed-content menu to **Add from File**, **Open Folder**, **Refresh**, **Check for Updates**, or **Enable All** / **Disable All** mods. Required dependencies are resolved automatically when installing content; **Check for Updates** updates individual files rather than an entire modpack.

## Import or export a modpack

- To install from **Modrinth** or **CurseForge**, open the modpack browser, pick the provider, choose a pack, and choose its version. For installed Modrinth and CurseForge modpacks, you can also switch versions or update from instance settings.
- To import a local pack, choose **Import modpack** and select a Modrinth `.mrpack`, a CurseForge `.zip`, or a PrismLauncher / MultiMC `.zip` archive. Nuvasha creates an instance for it.
- To share an instance, open its settings and choose **Export modpack** to export as a Modrinth `.mrpack` or a CurseForge `.zip`. Review the export options before including game data such as worlds, logs, or screenshots.

## Accounts, worlds, and servers

Use the accounts menu to switch accounts or manage your Minecraft skin and cape. You can add an offline account after adding a Microsoft account, bind a specific account to an instance in **Instance Settings**, or start a one-shot offline session with a custom username from an instance’s menu (**Launch offline**) or the CLI (`--offline --username`).

Use **Worlds** to import a save, manage its datapacks, create a desktop shortcut for a world, or launch directly into a world when supported. Use **Servers** to save servers, create a shortcut for a server, and join one from the launcher.

## Reference

- [Custom mod loaders and patches](custom-loaders.md)
- [Data locations and command-line examples](reference.md)
- [Command-line reference](../../data/man/nuvashalauncher.1)
- [Troubleshooting](troubleshooting.md)
