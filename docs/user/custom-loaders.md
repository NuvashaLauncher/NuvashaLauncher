# Custom Mod Loaders & Patches

NuvashaLauncher natively downloads and manages **Vanilla, Fabric, Quilt, Forge, and NeoForge**. For any other mod loader—or to override libraries such as LWJGL on an existing instance—NuvashaLauncher supports PrismLauncher / MultiMC-style JSON patches (`patches/*.json`) and instance-local JARs (`libraries/`).

## Quickest Method: Import a Prism/MultiMC `.zip`

Many alternate mod loaders (such as **CleanroomMMC**, **GTNH**, **Ornithe**, **Legacy Fabric**, and **Babric**) distribute ready-to-use PrismLauncher / MultiMC `.zip` archives.

1. Open the main menu and choose **Import Modpack** (accepts both `.mrpack` and `.zip`).
2. Select the Prism/MultiMC `.zip` archive.
3. NuvashaLauncher reads `mmc-pack.json` and `instance.cfg`, creates the instance (using the **Custom** loader when custom patches are present), and extracts `patches/`, `libraries/`, and the game files automatically.

## Adding Patches Manually

You can add patches to a **Custom** instance (or on top of any Vanilla, Fabric, Quilt, Forge, or NeoForge instance):

1. Open the instance and go to **Settings → Minecraft**.
2. Set **Loader** to **Custom** (if replacing the mod loader completely), or keep your existing loader (if only overriding libraries like LWJGL).
3. Under **Custom Patches**:
   - Click **+** (**Add Patch File**) to import a `.json` patch into `<instance>/patches/`.
   - Click the **folder** button (**Open Patches Folder**) to manage `patches/` directly.
   - Click the expand arrow (**⌄ / ⌃**) on the **Custom Patches** row to view active patches or remove them.
4. If a patch uses local JARs (`"MMC-hint": "local"`), place those JAR files in `<instance>/libraries/`.

> **Ordering:** If `<instance>/mmc-pack.json` exists, patches are applied in the order listed in its `components` array. Otherwise, `patches/*.json` files are applied alphabetically.

## Guides for Common Alternate Loaders

### Cleanroom (Minecraft 1.12.2 on Java 21+)
- **Option A (Recommended — Prism/MMC archive):** Download a CleanroomMMC `.zip` release and import it via **Import Modpack**. Make sure you have **Java 21+** installed (or download it via **Settings → Java Downloader**). Cleanroom's patch automatically overrides the required Java version via `compatibleJavaMajors`.
- **Option B (CleanroomRelauncher mod):** Create a normal **1.12.2 Forge** instance (using Java 8), drop `CleanroomRelauncher` into `mods/`, and make sure Java 21+ is installed on your system.

### Legacy Fabric / Ornithe / Babric
1. Create an instance with the matching Minecraft version and set **Loader** to **Custom** (or import the loader's Prism/MMC `.zip` directly).
2. Add the loader's `.json` patch (and intermediary/mappings patch if separate) under **Settings → Custom Patches**.
3. Place any local-only JARs in `<instance>/libraries/`.

### LiteLoader / Rift (Tweaker-based Loaders)
1. Create a **Custom** instance (or a **Forge** instance if chaining LiteLoader with Forge).
2. Add a patch `.json` that lists the loader's library and sets `"+tweakers"` (for example, `"com.mumfrey.liteloader.launch.LiteLoaderTweaker"`).

### Custom LWJGL Overrides (Wayland / ARM64)
Because patches apply to **all** loaders, you can drop an `org.lwjgl3.json` patch into `<instance>/patches/` on any Vanilla, Fabric, Quilt, Forge, or NeoForge instance. Matching `group:artifact` libraries in the patch automatically replace the base version's libraries on the classpath.

## Supported Patch JSON Fields

NuvashaLauncher supports standard Mojang version JSON fields as well as Prism/MultiMC extensions:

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
