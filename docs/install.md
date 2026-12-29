# Install Nuvasha Launcher

Use Flatpak for an installation separate from your distribution’s packages. Flatpak, Fedora and Debian support `x86_64` and `aarch64`. Arch supports `x86_64` only.

Switching between Flatpak and a native package? They use separate data folders. [Back up your instances](https://nuvashalauncher.github.io/NuvashaLauncher/help/backups.html) before switching.

The Debian packages target Debian 14 (Forky). On Arch, check `/etc/pacman.conf` first. If it already contains `[nuvashalauncher]`, skip the line that adds it.

## Flatpak

```sh
flatpak install 'https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.flatpakref'
```

## Fedora

```sh
sudo dnf config-manager addrepo --from-repofile=https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.repo
sudo dnf install nuvashalauncher
```

## Debian

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.gpg | sudo tee /usr/share/keyrings/nuvashalauncher.gpg >/dev/null
echo "deb [signed-by=/usr/share/keyrings/nuvashalauncher.gpg] https://nuvashalauncher.github.io/NuvashaLauncher/apt forky main" | sudo tee /etc/apt/sources.list.d/nuvashalauncher.list >/dev/null
sudo apt update && sudo apt install nuvashalauncher
```

## Arch

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.asc | sudo pacman-key --add -
sudo pacman-key --lsign-key 5AB7274D8F929725BED8D68DE2BE7F035584147A
printf '\n[nuvashalauncher]\nServer = https://nuvashalauncher.github.io/NuvashaLauncher/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu nuvashalauncher
```
