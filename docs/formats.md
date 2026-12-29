# Modpack formats and loader patches

| Archive | Import | Export |
| --- | --- | --- |
| Modrinth <code>.mrpack</code> | Yes | Yes |
| CurseForge ZIP | Yes | Yes |
| Prism Launcher or MultiMC instance ZIP | Yes | No |

The ZIP extension alone does not identify a pack. A Prism instance uses
`mmc-pack.json` and `instance.cfg`. A CurseForge pack uses `manifest.json`.
A Modrinth pack has `modrinth.index.json` at its root.

## Loader patches

Put each JSON patch in `patches/` inside the instance. When `mmc-pack.json`
is present, its `components` array determines the order. Otherwise patches
load alphabetically. A patch can override a matching library even when
the instance uses a built-in loader.

| Field | Description |
| --- | --- |
| `uid`, `name`, `version` | Patch identifier and display metadata shown in **Custom Patches**. |
| `mainClass` | Overrides the main class used to launch Minecraft. |
| `minecraftArguments` | Overrides legacy game arguments. |
| `arguments` | Modern `jvm` and `game` argument arrays (merged with the base version). |
| `+tweakers` | Array of tweaker classes appended as `--tweakClass <class>`. |
| `+jvmArgs` | Array of extra JVM arguments appended to the launch command. |
| `javaVersion` / `compatibleJavaMajors` | Overrides the required Java major version (e.g. `[21, 22]` for Cleanroom). |
| `mainJar` | Overrides the main client JAR artifact. |
| `mavenFiles` | Additional Maven artifacts required by the patch. |
| `libraries` | Supports Mojang `downloads`, Maven `name` + `url`, and local JARs via `"MMC-hint": "local"` (resolved from `<instance>/libraries/`, with optional `"MMC-filename"`). |
