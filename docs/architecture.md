# Architecture

This document covers Nuvasha Launcher's module boundaries, data flows, persistence layout, and security invariants. Public headers under `src/` serve as the API reference.

## Overview

Nuvasha Launcher is a single-binary GTK 4 / libadwaita desktop application for Linux. It manages Minecraft instances, downloads Minecraft and Modrinth content, selects a compatible Java runtime, and spawns one game process per instance without a background daemon.

Long-running network, filesystem, and subprocess operations expose GIO-style async APIs that return results on the thread-default main context (normally the GTK main loop). UI widgets trigger operations and react to signals, while models, managers, and launchers own the underlying state and transfers.

## Repository Layout

| Path | Contents |
| --- | --- |
| `src/main.c` | Process entry point. |
| `src/core/` | Launcher logic with no widgets, grouped by subsystem: `accounts/`, `content/`, `download/`, `instance/`, `java/`, `launcher/`, `loaders/`, `minecraft/`, `modpack/`, `modrinth/`, and `util/` (errors, fs, i18n, json, settings, tasks). |
| `src/ui/` | GTK 4 / libadwaita widgets, grouped into `window/`, `pages/`, `dialogs/`, `users/`, and `widgets/`. |
| `src/cli/` | Command-line handling (`cli*.c`). |
| `resources/` | Files compiled into the binary as a GResource: UI templates, stylesheet, fallback icon. |
| `data/` | Files installed on the system: desktop entry, MIME type, AppStream metainfo, GSettings schema, icons, bash completion, and the man page. |
| `tests/` | One test binary per `tests/test-*.c`, plus JSON `fixtures/`. |
| `po/` | Translation catalogs. |
| `packaging/` | Flatpak, Debian, RPM, and Arch packaging. |

File names are unique across the `src/` subdirectories and headers are included by bare name (`#include "fs.h"`); the Makefile passes every module directory with `-I`. Object files are flat (`build/fs.o`).

The version number is written down only in the root `VERSION` file. The Makefile passes it to the compiler, the DEB, RPM and Arch packaging read it, and the man page does not name a version. `CHANGELOG.md` and the AppStream metainfo carry per-release notes, so `tests/test-version-sync.c` checks that their newest entry matches `VERSION`.

## System Context

```mermaid
flowchart LR
    User[User]
    Launcher[Nuvasha Launcher]
    CLI[CLI commands]
    Mojang[Mojang metadata & assets]
    Loaders[Fabric / Quilt / Forge / NeoForge APIs]
    Modrinth[Modrinth v2 API & files]
    Adoptium[Adoptium API]
    Microsoft[Microsoft / Xbox Live / MC services]
    Servers[Minecraft servers SLP]
    Secrets[libsecret / Secret Portal]
    Desktop[Desktop URI handler]
    Java[Java runtime]
    Flatpak[Flatpak sandbox]

    User <--> Launcher
    User --> CLI --> Launcher
    Launcher --> Mojang
    Launcher --> Loaders
    Launcher --> Modrinth
    Launcher --> Adoptium
    Launcher --> Microsoft
    Launcher --> Servers
    Launcher <--> Secrets
    Launcher --> Java
    Flatpak -. wraps Flatpak build .-> Launcher
    Launcher --> Desktop
```

External integrations live in dedicated modules:

- `minecraft-versions.c` parses Mojang's version manifest and version JSONs; `download.c` fetches artifacts.
- `modrinth.c` and `modrinth-requests.c` handle Modrinth search, projects, versions, and hash lookups.
- `auth-microsoft.c` implements Microsoft device-code login, Xbox Live / XSTS exchange, Minecraft auth, entitlements, and profile loading.
- `secret-store.c` persists account records and active-account selection via `libsecret` (the XDG Secret Portal in Flatpak builds, or the desktop Secret Service natively).
- External links and instance/content folders open asynchronously via `g_app_info_launch_default_for_uri_async()`.

## Module Layout

```mermaid
flowchart TD
    Main[main.c]
    CLI[CLI commands]
    Window[Main window & pages]
    Model[Main-window model]
    Instances[Instance model & manager]
    Accounts[Accounts & auth]
    Settings[Settings]
    Content[Modrinth & content models]
    Packs[Modpack import/export/install]
    WorldsServers[Worlds, servers & NBT]
    Versions[Minecraft metadata & rules]
    Loaders[Loader metadata & install]
    Resolve[Version resolver]
    Downloads[Download service & cache]
    Launch[Launcher & process monitor]
    Java[Java detection & download]
    Skins[Skins & capes]
    FS[Filesystem & JSON helpers]

    Main --> Window
    Main --> CLI
    CLI --> Instances
    CLI --> Accounts
    CLI --> Settings
    CLI --> Launch
    CLI --> Packs
    CLI --> WorldsServers
    Window --> Model
    Window --> Content
    Window --> Packs
    Window --> Skins
    Window --> Java
    Window --> WorldsServers
    Model --> Instances
    Model --> Accounts
    Model --> Settings
    Model --> Downloads
    Model --> Launch
    Content --> Downloads
    Packs --> Downloads
    Packs --> Instances
    Packs --> Loaders
    Packs --> Content
    Launch --> Versions
    Launch --> Loaders
    Launch --> Resolve
    Launch --> Java
    Launch --> Accounts
    Launch --> Settings
    Skins --> Accounts
    Loaders --> Versions
    Loaders --> Resolve
    Loaders --> Downloads
    Resolve --> Versions
    Resolve --> Downloads
    Versions --> Downloads
    Java --> Downloads
    Instances --> FS
    Downloads --> FS
    Loaders --> FS
    Skins --> FS
```

### Application & UI

`main.c` initializes translations before creating threads, handles headless CLI commands through `cli.c` (such as listing/managing instances, accounts, worlds, and servers, clearing the cache, or `--launch --headless`), and otherwise starts `AdwApplication` with a single `NuvashaLauncherMainWindow`.

`NuvashaLauncherMainWindowModel` groups the window's shared objects: `NuvashaLauncherInstanceManager`, `NuvashaLauncherDownloadService`, `NuvashaLauncherSettings`, `NuvashaLauncherAccounts`, and hash tables of active launchers and open instance dialogs keyed by instance ID.

UI templates (`resources/ui/*.ui`), `resources/nuvashalauncher.css`, `resources/fallback.png`, and custom symbolic icons (`export-symbolic.svg`, `import-symbolic.svg`, `external-link-symbolic.svg`) are compiled into a GResource embedded in the binary.

`NuvashaLauncherDownloads` (`nuvashalauncher_downloads_get_default()`) tracks active downloads process-wide for the header-bar popover, decoupled from the dialog that started them so closing a dialog does not cancel its in-flight install.

### Instances

`NuvashaLauncherInstance` is a validated, serializable model holding an instance's ID, name, directory, group, custom icon, Minecraft version, loader, loader version, Java path, per-instance launch overrides (`memory-mib`, JVM arguments, window size, fullscreen, dedicated GPU, GameMode, MangoHud), play-time stats (`play-seconds`, `last-played-at`, `created-at`), and component metadata.

`NuvashaLauncherInstanceManager` owns the `GListStore` of instances, persists `instances.json`, and handles create, update, duplicate, move, delete, and folder-open operations:

- New directories must be absolute, free of `..`, and non-overlapping with any existing instance directory.
- Default directories under `<user data>/nuvashalauncher/instances/<id>` are stored as relative paths (`instances/<id>`) so relocating a home directory or Flatpak sandbox keeps them valid; custom directories outside that root remain absolute.
- Moves and deletes run asynchronously and update the model only after succeeding on disk.
- Stale custom `java_path` entries are cleared automatically so the instance falls back to auto-detection.
- A `GFileMonitor` (with a 30-second fallback check) prunes externally deleted instance directories.

### Accounts & Authentication

Accounts are either **Microsoft** (profile, access token, expiry, refresh token, and cosmetic data) or **Offline** (validated username + `OfflinePlayer:<name>` UUID; creation requires at least one Microsoft account to be stored). Launching Minecraft also requires at least one Microsoft account to be stored. Complete account records and the active account ID are stored as separate `libsecret` items.

Microsoft sign-in follows an async chain: device code request → token polling → Xbox Live → XSTS → Minecraft token → Java entitlements check → profile fetch. No passwords pass through Nuvasha Launcher. Tokens are treated as expired slightly before their reported expiry; if refresh fails, the launcher enters `Needs sign-in`.

Default Mojang skins are neither bundled nor fetched. Account heads are extracted from cached skin PNGs synchronously when present on disk (or fetched over `libsoup` and cached on disk), and skins and capes are cached separately so cape textures never appear in the saved-skin library.

### Settings

`NuvashaLauncherSettings` wraps the GSettings schema (`data/com.github.NuvashaLauncher.NuvashaLauncher.gschema.xml`), covering version/loader stability filters, log line limit, language, Modrinth API caching and expiration, export metadata prompt, dependency deletion/disabling policies, custom Java paths, and global launch defaults (memory, JVM arguments, window size, fullscreen, dedicated GPU offload, GameMode, and MangoHud).

Schema lookup checks the default system source, `GSETTINGS_SCHEMA_DIR`, local build directories, and `<exe_dir>/../share/glib-2.0/schemas`, falling back to compiling the bundled schema into `<user cache>/nuvashalauncher/schemas`. Window size and maximized state are saved separately by the main window.

## Async Ownership

`task.c` defines two primitives:

- `NuvashaLauncherTaskScope`: ref-counted owner of a single async operation, its `GCancellable`, tracked GLib source IDs, and lifecycle state. Callers can cancel via `nuvashalauncher_task_scope_cancel()` (or tie it to a cancellable with `nuvashalauncher_task_scope_follow_cancellable()`) without freeing state needed by late callbacks.
- `NuvashaLauncherTaskSequence`: runs a chain of async steps where each completion callback advances to the next.

Because dialogs and pages can close while work is in flight, callbacks must never assume the initiating widget is still alive; state lives in scope-owned data and immediate completions defer to an idle callback so `_async()` functions always return their handle first.

## Downloads, Caches & Content

### Download Service

`NuvashaLauncherDownloadService` (`download.c`) owns one `SoupSession` with interactive and bulk queues. Limits are 24 concurrent transfers total and 20 bulk transfers (`MAX_CONCURRENT`, `MAX_BULK_CONCURRENT`).

File transfers check the destination and global hash cache first (skipping the global hash cache for already-shared Minecraft `assets/`, `libraries/`, and `versions/` under `<user data>/nuvashalauncher/`, and using `FICLONE` reflinks when supported with an async copy fallback), stream into a temporary file while hashing, verify HTTP status and checksum, `fsync` on a worker thread, and atomically rename into place. Checksum mismatches retry once; network errors, HTTP 5xx, and HTTP 429 retry with bounded backoff and `Retry-After` (up to 3 attempts).

API JSON responses can be cached with ETag and timestamp according to `cache-expiration`, with parsing offloaded to a worker thread and stale fallback when offline. Modrinth requests also deduplicate identical in-flight queries (`modrinth-requests.c`). Clearing the cache removes only the global cache tree, not installed instance content.

### Minecraft Resolution & Mod Loaders

- Metadata and resolution (`minecraft-versions.c`, `minecraft-resolve.c`) evaluate OS/feature rules, resolve `inheritsFrom` chains (with cycle detection), download and verify client JARs, libraries, logging configs, and assets (with worker-thread asset verification), extract Linux native JARs safely, and assemble the classpath and arguments. Shared client artifacts live under `<user data>/nuvashalauncher/` and are reused across instances.
- Loaders (`loaders.c`) support Vanilla, Fabric, Quilt, Forge, and NeoForge. Fabric and Quilt merge version profiles directly; Forge and NeoForge download the installer JAR, run client processors with Java, and store the result in the shared data directory. Failed installers never register partial loaders.

### Modrinth Content & Modpacks

- Content (`modrinth.c`, `content-index.c`, `content-page-install.c`, `content-page-updates.c`) filters mods by Minecraft version and loader, resource/shader packs by Minecraft version, and per-world datapacks by Minecraft version and the `datapack` loader (`<world>/datapacks`). Browser rows support multi-select checkboxes with a `GtkActionBar` batch-install footer and a per-row version picker with inline download buttons and spinners; content installs, dependency resolution, and batch updates run in parallel. Local `.index` metadata tracks hashes, sizes, `mtime_usec`, project/version/local IDs, provided alias/Jar-in-Jar IDs, and dependencies so scans avoid re-hashing unchanged files and transitive dependent checks work offline; disk-cached icons are applied synchronously on row creation to avoid scroll flicker.
- Modpacks (`modpack*.c`) validate `modrinth.index.json`, resolve Minecraft and loader dependencies, enforce path/link/host/hash/size checks, and install into a fresh directory before registering the instance. Version-picker downloads run directly in the background without closing the dialog; local `.mrpack` imports run headlessly via the header downloads indicator.
- Java downloads, worlds, and servers (`java-download.c`, `worlds-page.c`, `servers-page.c`, `server-ping.c`) fetch host-architecture Eclipse Temurin builds with SHA-256 verification and safe `.tar.gz` extraction, ping Minecraft servers over SLP for live status/latency/icons, embed an `AdwNavigationView` in Worlds for per-world datapack management, and support `GtkGestureDrag` row reordering.

## Launch Pipeline

`NuvashaLauncher` owns an instance's launch state machine, log buffer, preparation scope, and child process, and refuses concurrent launches on the same instance.

```mermaid
sequenceDiagram
    participant Caller as UI / CLI
    participant L as NuvashaLauncher
    participant A as Accounts
    participant V as Version metadata
    participant M as Mod loaders
    participant J as Java detector
    participant R as Resolver
    participant P as Game process

    Caller->>L: start()
    L->>A: check MS account & refresh token
    L->>V: fetch manifest & version JSON
    alt Forge / NeoForge
        L->>J: detect/select compatible Java
        L->>M: run installer & merge version JSON
    else Fabric / Quilt
        L->>M: fetch loader profile & merge version JSON
        L->>J: detect/select compatible Java
    else Vanilla
        L->>J: detect/select compatible Java
    end
    L->>R: download & verify game files
    R-->>L: resolved version
    L->>L: build & redact argv
    L->>P: spawn
    P-->>L: stdout/stderr lines
    P-->>L: exit status or signal
    L-->>Caller: state & output signals
```

States: `Preparing` → `Downloading` → `Launching` → `Running` → `Stopping` → `Stopped` or `Crashed` (plus `Failed` and `Needs sign-in` before start).

Java discovery scans `<user data>/nuvashalauncher/java`, `$JAVA_HOME`, `PATH`, `/usr/lib/jvm`, `/usr/lib64/jvm`, `/usr/java`, `/usr/local/java`, `/opt`, `~/.jdks`, `~/.sdkman/candidates/java`, `~/.asdf/installs/java`, `~/.local/share/mise/installs/java`, and user-configured `custom-java-paths`. It checks for AWT's X11 bridge (`libawt_xawt.so`), rejects headless runtimes at launch, and avoids downgrading major versions.

Stopping sends `SIGTERM` to the process group and escalates to `SIGKILL` after 5 seconds. Process output is bounded per line and capped to the configured log-line limit.

## Packaging & Sandbox

- Flatpak (`packaging/flatpak/com.github.NuvashaLauncher.NuvashaLauncher.yml`) builds with `FLATPAK=1` on the GNOME 51 runtime. It grants `--share=ipc`, `--share=network`, `--socket=x11`, `--socket=wayland`, `--socket=pulseaudio`, and `--device=dri`. It does not grant host filesystem access or direct `org.freedesktop.secrets` D-Bus access (`libsecret` uses the XDG Secret Portal), and it does not bundle a JRE.
- Native packages are maintained for Fedora/RPM (`packaging/rpm/nuvashalauncher.spec`), Debian (`packaging/debian/`), and Arch Linux (`packaging/arch/PKGBUILD`).

## Persistence Layout

Base directories follow GLib's XDG user-data and user-cache paths:

| Data | Location |
| --- | --- |
| Instance registry | `<user data>/nuvashalauncher/instances.json` |
| Instance directories | `<user data>/nuvashalauncher/instances/<id>` by default (or custom path) |
| Accounts & active account | `libsecret` (XDG Secret Portal in Flatpak; desktop Secret Service natively) |
| Shared game files & loaders | `<user data>/nuvashalauncher/` |
| Launcher Java runtimes | `<user data>/nuvashalauncher/java/` |
| Skins & capes | `<user data>/nuvashalauncher/skins/` (`capes/`) |
| Version metadata cache | `<user cache>/nuvashalauncher/versions/` |
| Icon & fallback schema cache | `<user cache>/nuvashalauncher/icons/`, `<user cache>/nuvashalauncher/schemas/` |
| API & hash cache | `<user cache>/nuvashalauncher/` |
| Preferences | GSettings (`com.github.NuvashaLauncher.NuvashaLauncher`) |

Complete document writes use temporary files and atomic replacement.

## Security Properties

- Downloads require `https://` (`http://` is allowed only for loopback tests), enforce TLS validation, verify published hashes, and write atomically via temp files.
- Path checks reject `..`, absolute paths, backslashes, and overlapping instance directories. Recursive filesystem ops use `G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS`; archive extraction rejects symlinks and hardlinks and opens output files with `O_NOFOLLOW`.
- Resource bounds are capped: remote JSON (64 MiB), native ZIP entries (64 MiB per entry, 256 MiB total), `modrinth.index.json` (8 MiB), `.mrpack` entries (65,536), and total unpacked `.mrpack` size (4 GiB).
- Account tokens are redacted from logs and error messages before recording (Minecraft still receives the token via launch arguments). External/service strings rendered in GTK widgets disable Pango markup.

## Build, Test & CI

- `make -j$(nproc)` builds the release binary, resources, schemas, and locales.
- `make test` links `tests/test-*.c` against `build/libnuvashalauncher.so` and runs them in parallel via `build/test-runner` (`tests/runner.c`) with isolated temp `XDG_*_HOME` dirs, `GSETTINGS_BACKEND=memory`, an isolated test secret store file, and fast timers.
- `make test-debug` (alias `test-lsan`) runs the suite under ASan, UBSan, and LSan.
- `make test-display` runs the suite against an active Wayland session (skips if none).
- `make test-flatpak-runtime` smoke-tests an installed Flatpak's CLI (`--version`, `--list-instances`, `--list-accounts`), bundled locales, writable `$XDG_DATA_HOME`, and host-data isolation.
- `make static-analysis` runs GCC `-fanalyzer` across every source file; `make check-potfiles` validates `po/POTFILES.in`.

GitHub Actions runs `build.yml` on `x86_64` and `ARM64` (strict `-Werror` build, `test` and `test-debug` under `dbus-run-session` and `xvfb-run`, `static-analysis`, `check-potfiles`), `flatpak.yml` on `x86_64` pushes to `main`, and `release.yml` when `VERSION` changes on `main` to build and publish `.deb`, `.rpm`, Arch `.pkg.tar.zst`, and `.flatpak` packages with `SHA256SUMS`.
