# Reference

## Data locations

These are the default paths. Native installations follow `XDG_DATA_HOME` and `XDG_CACHE_HOME` when set. Flatpak stores data under `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/`.

| Location | Native | Flatpak |
| --- | --- | --- |
| Data | `~/.local/share/nuvashalauncher` | `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/data/nuvashalauncher` |
| Cache | `~/.cache/nuvashalauncher` | `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/cache/nuvashalauncher` |

Each instance stores its own `instance.json` (and `modpack.json` if installed from a modpack) directly inside its folder, so copying an instance directory under `instances/` is self-contained and portable. For instances stored outside `instances/`, back up `external-instances.json` as well. Back up `skins/` if you want to keep your imported skins.

| In the data or cache directory | Contents |
| --- | --- |
| Desktop secret store (`libsecret`) | Account profiles, active account, and Microsoft credentials (XDG Secret Portal in Flatpak) |
| Data root, `external-instances.json`, `portal-shortcuts.json` | Registry of instances stored outside `instances/` and Flatpak portal desktop shortcuts |
| Data root, `java/` | Launcher-managed Java installations |
| Data root, `minecraft/{assets,libraries,versions,natives,logging,loaders}/` | Shared Minecraft and mod-loader runtime files. Keep these for offline play or download them again as needed. |
| Cache root, `modrinth/{api,files}/`, `curseforge/{api,files}/`, `api/`, `files/`, `images/{external,local,capes}/`, `versions/`, `java-cache.json` | Provider and shared API responses, reusable downloads, cached icons/capes, version metadata, and Java probe results |

Downloaded modpack archives and unpacking directories are staged in the system temporary directory, and abandoned staging files left after a crash are cleaned up automatically on startup.

Preferences use GSettings. They are separate from per-instance `instance.json` files and are not included in an instance export.

| Inside an instance | Contents |
| --- | --- |
| `instance.json` | Portable instance settings, loader/component versions, icon path, and playtime |
| `modpack.json` | Modpack provider, project/version IDs, archive hash/fingerprint, and managed files (for modpack instances) |
| `saves/` | Singleplayer worlds, including each world’s datapacks |
| `mods/`, `resourcepacks/`, `shaderpacks/` | Installed game content and `.index.json` metadata |
| `patches/`, `libraries/` | Custom PrismLauncher/MultiMC JSON patches and local JARs |
| `logs/`, `crash-reports/` | Game logs and crash reports |

Desktop shortcuts created via **Create shortcut** are written to `~/.local/share/applications/` (application menu).

## Command line

List instances, launch one (optionally offline), import/export modpacks, or create a desktop shortcut:

```sh
nuvashalauncher --list-instances
nuvashalauncher --launch 'My instance' --min-ram 1024 --ram 4096
nuvashalauncher --launch 'My instance' --offline --username Steve
nuvashalauncher --import path/to/modpack.zip --name 'My Modpack'
nuvashalauncher --export-instance 'My instance' --format zip
nuvashalauncher --create-shortcut 'My instance'
```

Use `--quiet` to hide game output and progress. Launch failures still appear on standard error.

For Flatpak, use `flatpak run io.github.nuvashalauncher.nuvashalauncher` in place of `nuvashalauncher`.

See the [command-line reference](../../data/man/nuvashalauncher.1) or run `nuvashalauncher --help` for options and exit codes.
