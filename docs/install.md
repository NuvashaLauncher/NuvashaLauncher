# Install Nuvasha Launcher

Published packages cover `x86_64` and `aarch64` for Flatpak, Fedora, and Debian. The Arch repository provides packages for `x86_64`.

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

These packages are built for Debian 14 (Forky).

## Arch

```sh
curl -fsSL https://nuvashalauncher.github.io/NuvashaLauncher/nuvashalauncher.asc | sudo pacman-key --add -
sudo pacman-key --lsign-key 5AB7274D8F929725BED8D68DE2BE7F035584147A
printf '\n[nuvashalauncher]\nServer = https://nuvashalauncher.github.io/NuvashaLauncher/arch/$arch\n' | sudo tee -a /etc/pacman.conf
sudo pacman -Syu nuvashalauncher
```
