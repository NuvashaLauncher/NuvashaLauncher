# Reference

## Data locations

These are the default paths. Native installations follow `XDG_DATA_HOME` and `XDG_CACHE_HOME` when set. Flatpak stores data under `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/`.

| Location | Native | Flatpak |
| --- | --- | --- |
| Data | `~/.local/share/nuvashalauncher` | `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/data/nuvashalauncher` |
| Cache | `~/.cache/nuvashalauncher` | `~/.var/app/io.github.nuvashalauncher.nuvashalauncher/cache/nuvashalauncher` |

Back up `instances.json` and the instance directories you want to keep. Instances are usually under `instances/` in the data directory. An instance can have a custom path, which you can find by opening its folder in the launcher. Back up `skins/` if you want to keep your imported skins.

| In the data or cache directory | Contents |
| --- | --- |
| Data root, `accounts.json` | Account profiles and the active account. Microsoft credentials use the desktop secret store. |
| Data root, `java/` | Launcher-managed Java installations |
| Data root, `assets/`, `libraries/`, `versions/`, `natives/`, `logging/` | Shared Minecraft files. Keep these for offline play or download them again as needed. |
| Cache root, `api/`, `files/`, `icons/`, `versions/`, `skins/` | API responses, cached downloads, images, and version metadata |

Preferences use GSettings. They are separate from `instances.json` and are not included in an instance export.

| Inside an instance | Contents |
| --- | --- |
| `saves/` | Singleplayer worlds, including each world’s datapacks |
| `mods/`, `resourcepacks/`, `shaderpacks/` | Installed game content and `.index.json` metadata |
| `patches/`, `libraries/` | Custom PrismLauncher/MultiMC JSON patches and local JARs |
| `logs/`, `crash-reports/` | Game logs and crash reports |

Desktop shortcuts created via **Create shortcut** are written to `~/.local/share/applications/` (application menu) and/or your XDG Desktop directory (`~/Desktop`).

## Command line

List instances, launch one (optionally offline), import/export modpacks, or create a desktop shortcut:

```sh
nuvashalauncher --list-instances
nuvashalauncher --launch 'My instance' --min-ram 1024 --ram 4096
nuvashalauncher --launch 'My instance' --offline --username Steve
nuvashalauncher --import path/to/modpack.zip --name 'My Modpack'
nuvashalauncher --export-instance 'My instance' --format zip
nuvashalauncher --create-shortcut 'My instance' --desktop
```

Use `--quiet` to hide game output and progress. Launch failures still appear on standard error.

For Flatpak, use `flatpak run io.github.nuvashalauncher.nuvashalauncher` in place of `nuvashalauncher`.

See the [command-line reference](../../data/man/nuvashalauncher.1) or run `nuvashalauncher --help` for options and exit codes.
