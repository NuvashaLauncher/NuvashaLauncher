# Modpack formats and loader patches

Identify an archive by its contents. A world save and a modpack can both end in `.zip`.

| Format | Files to look for | What Nuvasha supports |
| --- | --- | --- |
| Modrinth `.mrpack` | `modrinth.index.json` at the root | Import and export |
| CurseForge ZIP | `manifest.json` | Import and export |
| Prism Launcher or MultiMC instance ZIP | `mmc-pack.json` and `instance.cfg` | Import only |
| World ZIP | `level.dat` | Import through **Worlds** |

Both modpack exporters normally leave out saves, server lists, logs, crash reports and screenshots. Only the graphical Modrinth exporter offers **Include extra files**. The command line always skips those extras. Check the archive for private files before sharing it.

## Instance icons

Nuvasha copies the bundled collection into the data folder’s `icons/` directory when it first creates that directory. You can add or remove images there. When creating an instance, Nuvasha skips unreadable images and uses the question mark if the collection has no usable images. Imported packs keep their own artwork.

The Modrinth exporter writes the selected image to `overrides/icon.png`. It converts the image to PNG, fits it within 512 × 512 pixels without enlarging it, and skips old instance icons such as `icon.jpg` in the instance root. The original image stays unchanged.

## Loader patches

Save each patch as a separate `.json` file in the instance’s `patches/` folder.
Nuvasha applies matching patches in the order listed in `mmc-pack.json` under
`components`, skipping `net.minecraft`. It then applies the remaining patches
in alphabetical order by `uid`, ignoring case. Without a component list, it
uses that order for all patches.

A patch can override a library even with a built-in loader. The patch reader
ignores `mainJar` and `mavenFiles`. Put runtime dependencies in `libraries`.

| Field | Description |
| --- | --- |
| `uid`, `name`, `version` | Patch identifier and display metadata shown in **Custom Patches**. |
| `mainClass` | Overrides the main class used to launch Minecraft. |
| `minecraftArguments` | Overrides legacy game arguments. |
| `arguments` | Modern `jvm` and `game` argument arrays (merged with the base version). |
| `+tweakers` | Array of tweaker classes appended as `--tweakClass <class>`. |
| `+jvmArgs` | Array of extra JVM arguments appended to the launch command. |
| `javaVersion` / `compatibleJavaMajors` | The `javaVersion` object takes precedence. Otherwise Nuvasha uses only the first entry in `compatibleJavaMajors`. For example, `[21, 22]` selects Java 21. |
| `libraries` | Supports Mojang `downloads`, Maven `name` + `url`, and local JARs via `"MMC-hint": "local"` (resolved from `<instance>/libraries/`, with optional `"MMC-filename"`). |
