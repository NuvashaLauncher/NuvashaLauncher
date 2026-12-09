# Architecture

This document covers Nuvasha Launcher's module boundaries, data flows, persistence layout, and security invariants. Public headers under `src/` serve as the API reference.

## Overview

Nuvasha Launcher is a single-binary GTK 4 / libadwaita desktop application for Linux. It manages Minecraft instances, downloads Minecraft and Modrinth content, selects a compatible Java runtime, and spawns one game process per instance without a background daemon.

Long-running network, filesystem, and subprocess operations expose GIO-style async APIs that return results on the thread-default main context (normally the GTK main loop). UI widgets trigger operations and react to signals, while models, managers, and launchers own the underlying state and transfers.

## Repository Layout

| Path | Contents |
| --- | --- |
| `src/main.c` | Process entry point. |
| `src/core/` | Launcher logic with no widgets, grouped by subsystem: `accounts/`, `content/`, `download/` (including `http-client`), `instance/`, `java/`, `launcher/`, `loaders/`, `minecraft/`, `modpack/`, `modrinth/`, and `util/` (context, errors, fs, fs-tree, i18n, json, line-reader, settings, task, task-sequence, task-watch, zip-reader, zip-writer). |
| `src/ui/` | GTK 4 / libadwaita widgets, grouped into `window/`, `pages/`, `dialogs/`, `users/`, and `widgets/`. |
| `src/cli/` | Command-line handling (`cli*.c`). |
| `resources/` | Files compiled into the binary as a GResource: UI templates, stylesheet, fallback icon. |
| `data/` | Files installed on the system: desktop entry, MIME type, AppStream metainfo, GSettings schema, icons, bash completion, and the man page. |
| `tests/` | Test sources grouped by subsystem, cross-module integration tests, a shared runner and fixtures. |
| `po/` | Translation catalogs. |
| `packaging/` | Flatpak, Debian, RPM, and Arch packaging. |
| `website/` | Website source (template, page bodies, stylesheet, JavaScript, website-only images) and its static site generator; builds into the ignored `website/build/` directory. |
| `mk/` | Modular Makefile fragments (`tests.mk`, `i18n.mk`, `install.mk`, `website.mk`) included by the root `Makefile`. |
| `docs/` | User documentation (`docs/user/`) and architecture/developer handbook (`docs/development/`). |
| `.github/` | GitHub Actions workflows, composite actions, issue templates, and Dependabot configuration. |

Cross-subsystem headers are path-qualified relative to their layer root (for example `#include "util/fs.h"` or `#include "widgets/ui-feedback.h"`), while same-directory headers are included by bare name (`#include "fs.h"`). The Makefile scopes include roots per layer: `src/core/` compiles with `-Isrc/core` and `CORE_PKGS` (`-DG_LOG_DOMAIN="nuvashalauncher-core"`), `src/cli/` compiles with `-Isrc/core -Isrc/cli` and `CORE_PKGS` (`-DG_LOG_DOMAIN="nuvashalauncher-cli"`), and `src/ui/` + `src/main.c` compile with `-Isrc -Isrc/core -Isrc/cli -Isrc/ui` and `UI_PKGS` (`-DG_LOG_DOMAIN="nuvashalauncher-ui"`). Core objects are also archived into `build/libnuvasha-core.a` (`build-debug/libnuvasha-core.a` under sanitizers), and pure core/project tests link directly against it with `CORE_PKG_LIBS` only — enforcing both compile-time and link-time isolation from GTK, libadwaita, and UI code. Core services (`NuvashaLauncherSettings`, `NuvashaLauncherAccounts`, `NuvashaLauncherInstanceManager`, `NuvashaLauncherDownloads`, Java probe cache, and skin activity tracker) are bootstrapped through `NuvashaLauncherContext` (`src/core/util/context.h`). Object files follow the source tree (`build/src/core/util/fs.o`).

The root `VERSION` file supplies the version for the launcher and the website. The AppStream build merges translations and substitutes `VERSION` into the newest release entry. Older entries keep their own versions. Packaging installs the generated XML, and the metadata workflow validates it through the same Makefile target. `tests/project/test-version-sync.c` checks that the newest `CHANGELOG.md` entry matches `VERSION`. See [`CONTRIBUTING.md`](../../CONTRIBUTING.md) for cutting a release.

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
- External links and instance/content/log folders open asynchronously via GTK 4's portal-native `GtkUriLauncher` and `GtkFileLauncher` (XDG OpenURI portal).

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
    CLI --> Java
    CLI --> Downloads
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

`main.c` initializes translations before creating threads, handles headless CLI commands through `cli.c` (such as listing/managing instances, accounts, worlds, and servers, clearing the cache, or `--launch`), and otherwise starts `AdwApplication` with a single `NuvashaLauncherMainWindow`.

`NuvashaLauncherMainWindowModel` groups the window's shared objects: `NuvashaLauncherInstanceManager`, `NuvashaLauncherDownloadService`, `NuvashaLauncherSettings`, `NuvashaLauncherAccounts`, and hash tables of active launchers and open instance dialogs keyed by instance ID.

UI templates (`resources/ui/*.ui`), `resources/nuvashalauncher.css`, `resources/fallback.png`, and custom symbolic icons from `data/icons/scalable/actions/` (`export-symbolic.svg`, `import-symbolic.svg`, `external-link-symbolic.svg`) are compiled into a GResource embedded in the binary.

`NuvashaLauncherDownloads` (`nuvashalauncher_downloads_get_default()`) tracks active downloads process-wide for the header-bar popover, decoupled from the dialog that started them so closing a dialog does not cancel its in-flight install.

### Instances

`NuvashaLauncherInstance` is a validated, serializable model holding an instance's ID, name, directory, custom icon, Minecraft version, loader, loader version, Java path, per-instance launch overrides (`memory-mib`, JVM arguments, window size, fullscreen, dedicated GPU, GameMode, MangoHud), play-time stats (`play-seconds`, `last-played-at`, `created-at`), and component metadata.

`NuvashaLauncherInstanceManager` owns the `GListStore` of instances, persists `instances.json`, and handles create, update, duplicate, move, delete, and folder-open operations:

- New directories must be absolute, free of `..`, and non-overlapping with any existing instance directory.
- Default directories under `<user data>/nuvashalauncher/instances/<id>` are stored as relative paths (`instances/<id>`) so relocating a home directory or Flatpak sandbox keeps them valid; custom directories outside that root remain absolute.
- Moves use an atomic same-filesystem `rename()` fast path (falling back to async tree copy across filesystems) and deletes run asynchronously, updating the model only after succeeding on disk.
- Stale custom `java_path` entries are cleared automatically so the instance falls back to auto-detection.
- A `GFileMonitor` (with a 30-second fallback check) prunes externally deleted instance directories.

### Accounts & Authentication

Accounts are either **Microsoft** (profile, access token, expiry, refresh token, and cosmetic data) or **Offline** (validated username + `OfflinePlayer:<name>` UUID; creation requires at least one Microsoft account to be stored). Launching Minecraft also requires at least one Microsoft account to be stored. Complete account records and the active account ID are persisted purely asynchronously as separate `libsecret` items via serialized async writes (`secret-store.c`, `accounts.c`).

Microsoft sign-in follows an async chain: device code request → token polling → Xbox Live → XSTS → Minecraft token → Java entitlements check → profile fetch. No passwords pass through Nuvasha Launcher. Tokens are treated as expired slightly before their reported expiry; if refresh fails, the launcher enters `Needs sign-in`.

Remote skins are fetched over `libsoup` and decoded in memory for account heads and the 3D preview. Cape textures have a separate disk cache. Imported skins are scanned asynchronously, and `skin-view.c` falls back to a CPU software rasterizer when EGL/OpenGL is unavailable.

### Settings

`NuvashaLauncherSettings` wraps the GSettings schema (`data/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml`), covering version/loader stability filters, log line limit, language, Modrinth API caching and expiration, export metadata prompt, dependency deletion/disabling policies, custom Java paths, and global launch defaults grouped under Java (memory and JVM arguments), Window (size and fullscreen), and Performance (dedicated GPU offload, GameMode, and MangoHud). The Java downloader is available from both Preferences and Instance Settings.

Schema lookup checks the default system source, `GSETTINGS_SCHEMA_DIR`, local build directories, and `<exe_dir>/../share/glib-2.0/schemas`, falling back to compiling the bundled schema into `<user cache>/nuvashalauncher/schemas`. Window size and maximized state are saved separately by the main window.

## Async Ownership

`task.c` defines two primitives:

- `NuvashaLauncherTaskScope`: ref-counted owner of a single async operation, its `GCancellable`, tracked GLib source IDs, and lifecycle state. Callers can cancel via `nuvashalauncher_task_scope_cancel()` (or tie it to a cancellable with `nuvashalauncher_task_scope_follow_cancellable()`) without freeing state needed by late callbacks.
- `NuvashaLauncherTaskSequence`: runs a chain of async steps where each completion callback advances to the next.

Because dialogs and pages can close while work is in flight, callbacks must never assume the initiating widget is still alive; state lives in scope-owned data and immediate completions defer to an idle callback so `_async()` functions always return their handle first.

## Downloads, Caches & Content

### Download Service

`NuvashaLauncherDownloadService` (`download.c`) owns one `SoupSession` with interactive and bulk queues. Limits are 24 concurrent transfers total and 20 bulk transfers (`MAX_CONCURRENT`, `MAX_BULK_CONCURRENT`).

File transfers check the destination and global hash cache before acquiring a network concurrency slot (skipping the global hash cache for `<user cache>/nuvashalauncher/versions/` and already-shared Minecraft `assets/`, `libraries/`, and `versions/` under `<user data>/nuvashalauncher/`, keying `files/` entries by hash algorithm prefix `md5-`, `sha1-`, `sha256-`, `sha512-`, and using `FICLONE` reflinks when supported with an async copy fallback), stream into a temporary file while hashing, verify HTTP status and checksum, run `fsync` on a worker thread for interactive transfers (skipping per-file `fsync` on bulk transfers), and atomically rename into place. Checksum mismatches retry once; network errors, HTTP 5xx, and HTTP 429 retry with bounded backoff and `Retry-After` (up to 3 attempts).

API JSON responses are cached in the raw-body `NLC1` format (header line with timestamp and ETag followed by unescaped JSON) and checked according to `cache-expiration`, with parsing offloaded to a worker thread, `utimensat()` freshness updates on `304 Not Modified`, and stale fallback when offline. Modrinth requests also deduplicate identical in-flight queries (`modrinth-requests.c`). Clearing the cache removes only the global cache tree, not installed instance content.

### Minecraft Resolution & Mod Loaders

- Metadata and resolution (`minecraft-versions.c`, `minecraft-resolve.c`) evaluate OS/feature rules, resolve `inheritsFrom` chains (with cycle detection), download and verify client JARs, libraries, logging configs, and assets (parallelizing asset SHA-1 checks across a `GThreadPool`), extract Linux native JARs safely, and assemble the classpath and arguments. Shared client artifacts live under `<user data>/nuvashalauncher/` and are reused across instances.
- Loaders (`loaders.c`) support Vanilla, Fabric, Quilt, Forge, and NeoForge. Fabric and Quilt merge version profiles directly; Forge and NeoForge download the installer JAR, run client processors with Java, and store the result in the shared data directory. Failed installers never register partial loaders.

### Modrinth Content & Modpacks

- Content (`modrinth.c`, `content-index.c`, `content-page-install.c`, `content-page-updates.c`) filters mods by Minecraft version and loader, resource/shader packs by Minecraft version, and per-world datapacks by Minecraft version and the `datapack` loader (`<world>/datapacks`). Instances, Content, Modpack Browser, Worlds, Servers, Skin, and Logs lists use virtualized `GtkListView` models backed by a 1,024-entry LRU icon texture cache (`icons.c`) with off-main-thread decoding and cancellation on row recycle; `logs-page.c` appends filtered log lines incrementally. Browser rows support batch multi-select installs and per-row version downloads, with parallel content installs, dependency resolution, and batch updates. A consolidated per-folder `.index.json` (with coalesced writes) tracks hashes, sizes, `mtime_usec`, IDs, provided aliases/Jar-in-Jar IDs, and dependencies so scans avoid re-hashing unchanged files and transitive dependent checks work offline.
- Modpacks (`modpack*.c`) validate `modrinth.index.json`, resolve Minecraft and loader dependencies, enforce path/link/host/hash/size checks, reuse matching `sha1` entries from the global download cache, install up to 16 files concurrently into a fresh directory, and then register the instance. Local `.mrpack` imports run in the background via the header downloads indicator.
- Java discovery, worlds, and servers (`java-discovery.c`, `java-download.c`, `worlds-page.c`, `servers-page.c`, `server-ping.c`) cache Java probe metadata in `<user cache>/nuvashalauncher/java-cache.json`, fetch SHA-256-verified Eclipse Temurin builds, lazy-load Worlds and Servers tabs on first view, reorder rows via native GTK4 drag-and-drop, read/write `servers.dat` asynchronously, and ping servers over SLP with bounded concurrency (`6` in flight).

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
        L->>J: probe/detect compatible Java
        L->>M: run installer & merge version JSON
    else Fabric / Quilt
        L->>M: fetch loader profile & merge version JSON
        L->>J: probe/detect compatible Java
    else Vanilla
        L->>J: probe/detect compatible Java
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

- Flatpak (`packaging/flatpak/io.github.nuvashalauncher.nuvashalauncher.yml`) builds with `FLATPAK=1` on the GNOME 51 runtime. It grants `--share=ipc`, `--share=network`, `--socket=x11`, `--socket=wayland`, `--socket=pulseaudio`, `--device=dri`, and `--env=PATH=/app/bin:/usr/bin:/usr/lib/extensions/vulkan/MangoHud/bin`. It does not grant host filesystem access or direct `org.freedesktop.secrets` D-Bus access (`libsecret` uses the XDG Secret Portal), and it does not bundle a JRE.
- Native packages are maintained for Fedora (`packaging/rpm/nuvashalauncher.spec`), Debian (`packaging/debian/`), and Arch (`packaging/arch/PKGBUILD`).

## Persistence Layout

Base directories follow GLib's XDG user-data and user-cache paths:

| Data | Location |
| --- | --- |
| Instance registry | `<user data>/nuvashalauncher/instances.json` |
| Instance directories | `<user data>/nuvashalauncher/instances/<id>` by default (or custom path) |
| Content metadata index | `<instance>/{mods,resourcepacks,shaderpacks}/.index.json`, `<world>/datapacks/.index.json` |
| Accounts & active account | `libsecret` (XDG Secret Portal in Flatpak; desktop Secret Service natively) |
| Shared game files & loaders | `<user data>/nuvashalauncher/` |
| Launcher Java runtimes | `<user data>/nuvashalauncher/java/` |
| Saved skins | `<user data>/nuvashalauncher/skins/` |
| Cached capes | `<user cache>/nuvashalauncher/skins/capes/` |
| Version metadata cache | `<user cache>/nuvashalauncher/versions/` |
| Icon & fallback schema cache | `<user cache>/nuvashalauncher/icons/`, `<user cache>/nuvashalauncher/schemas/` |
| API & hash cache | `<user cache>/nuvashalauncher/` |
| Java probe cache | `<user cache>/nuvashalauncher/java-cache.json` |
| Preferences | GSettings (`io.github.nuvashalauncher.nuvashalauncher`) |

Complete document writes use temporary files and atomic replacement.

## Security Properties

- Downloads require `https://` (`http://` is allowed only for loopback tests), enforce TLS validation, verify published hashes, and write atomically via temp files. The shared download service validates each redirect before sending it, including the modpack host allowlist when applicable.
- Path checks reject `..`, absolute paths, backslashes, and overlapping instance directories. Recursive filesystem ops use `G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS`; archive extraction rejects symlinks and hardlinks and opens output files with `O_NOFOLLOW`.
- Resource bounds are capped: remote JSON (64 MiB), native ZIP entries (64 MiB per entry, 256 MiB total), `modrinth.index.json` (8 MiB), `.mrpack` entries (65,536), total unpacked `.mrpack` size (32 GiB by default, up to 256 GiB in Settings), and manifest downloads (4 GiB per file by default, configurable up to 32 GiB, and 64 GiB combined per install). The modpack reader accepts ZIP directly.
- Account tokens are redacted from logs and error messages before recording. For Java 9 and newer the authenticated game arguments are passed via an anonymous argument file, keeping them out of the OS command line. Java 8 receives the game arguments directly. The file descriptor is inherited by the Java process, and code running as the same user may still be able to read it. External/service strings rendered in GTK widgets disable Pango markup.

## Build, Test and CI

- `make -j$(nproc)` builds the release binary, resources, schemas, and locales.
- The file-backed secret store is compiled only into test libraries and the test launcher. Packaged binaries use libsecret.
- `make test` discovers `test-*.c` recursively under `tests/` and links the tests against `build/libnuvashalauncher.so` and runs them in parallel via `build/test-runner` (`tests/support/runner.c`) with isolated temp `XDG_*_HOME` dirs, `GSETTINGS_BACKEND=memory`, an isolated test secret store file, fast timers, and stripped host display env vars routed through a private headless display backend (`weston`, `gtk4-broadwayd`, or `Xvfb`).
- `make test-debug` (alias `test-lsan`) runs the suite under ASan, UBSan, and LSan.
- `make test-display` runs the suite passing `--require-display` to require a private headless display backend (exits 77 if none is available).
- `make test-flatpak-runtime` smoke-tests an installed Flatpak's CLI (`--version`, `--list-instances`, `--list-accounts`), bundled locales, writable `$XDG_DATA_HOME`, and host-data isolation.
- `make static-analysis` runs GCC `-fanalyzer` across every source file; `make check-potfiles` validates `po/POTFILES.in`.

GitHub Actions lives in `.github/workflows/`. `ci.yml` (the `Checks` workflow) is the entry point for automatic checks: on every push and PR it first runs a `Detect changed paths` job (with a fail-safe fallback that enables all checks on unknown paths, `VERSION`/`Makefile`/`mk/**` edits, or non-diffable pushes), runs only the reusable check workflows affected by the diff, and ends with an `All checks passed` job that fails if any check failed or was cancelled. Use `Checks / All checks passed` as the required check in branch protection; jobs show on GitHub as `Checks / <check> / <arch>`. Jobs run on Ubuntu runners (`ubuntu-26.04`, or `ubuntu-26.04-arm` for `aarch64`). The test jobs share `.github/actions/setup-fedora`, a composite action that caches dnf packages and installs the dependencies for a profile (`build`, `sanitize`, `lint`, `metadata`, `i18n`). Display tests run on `gtk4-broadwayd`, because weston 15's headless backend does not work with GTK clients. Each check workflow also has `workflow_dispatch` to run on its own.

| Workflow | Job name | Container | Runs | Checks |
|---|---|---|---|---|
| `build.yml` | Compile and test | `fedora:45` | `x86_64`, `aarch64` | strict `-Werror` build and `test-display` |
| `sanitizers.yml` | Memory sanitizers | `fedora:45` | `x86_64`, `aarch64` | `test-debug REQUIRE_DISPLAY=1` (ASan, UBSan, LSan) |
| `static-analysis.yml` | Static analysis | `fedora:45` | `x86_64`, `aarch64` | `static-analysis` (`-fanalyzer`) |
| `metadata.yml` | Desktop and AppStream metadata | `fedora:45` | `x86_64` | `make metadata`, `desktop-file-validate`, and `appstreamcli validate` |
| `i18n.yml` | Translations | `fedora:45` | `x86_64` | `check-potfiles` |
| `flatpak.yml` | Flatpak build | `fedora:45` (privileged) | `x86_64` (plus `aarch64` on Flatpak/build/release changes) | bundle build and `test-flatpak-runtime` |
| `website-build.yml` | Website build | runner | `x86_64` | `make website` |

Releases are split into reusable workflows. `release.yml` is the entry point for releases: it runs when `VERSION` changes on `main` (or manually). Its first job, `Wait for checks`, waits for the `Checks` run on the same commit and fails if it did not pass (a manual run requires `Checks` to have already passed); it does not repeat the checks. The package workflows and `website-build.yml` build unsigned artifacts and the website for the same commit while Checks runs. RPM signing, Arch repository signing, and both publication jobs wait for Checks to pass. A failed check, package build, or website build blocks publication. The `publish` job uses `contents: write` to create or update the GitHub Release. After packaging and release publication succeed, `arch-repo` signs the Arch package and rebuilds the pacman database, and `publish-pages` combines the website artifact with the signed package repositories and deploys them to GitHub Pages (using `actions: read`, `pages: write`, and `id-token: write`). To dry-run it, dispatch `release.yml` with `test_tag` set to a name starting with `ci-test-`: it publishes a throwaway pre-release under that tag instead of `v<VERSION>` without deploying to Pages, which you then delete with `gh release delete <tag> --cleanup-tag`.

| Workflow | Container | Runs | Artifact |
|---|---|---|---|
| `release-debian.yml` | `debian:forky` | `x86_64`, `aarch64` | `.deb` |
| `release-fedora.yml` | `fedora:45` | `x86_64`, `aarch64` | `.rpm` |
| `release-arch.yml` | `archlinux:latest` | `x86_64` | `.pkg.tar.zst` |
| `release-flatpak.yml` | `fedora:45` (privileged) | `x86_64`, `aarch64` | `.flatpak` |
| `website-build.yml` | runner | `x86_64` | static website (`website/build`) |
| `release.yml` (`arch-repo`) | `archlinux:latest` | one job | signed Arch package repository |
| `release.yml` (`publish`) | runner | one job | GitHub Release with `SHA256SUMS` and notes from `CHANGELOG.md` |
| `release.yml` (`publish-pages`) | runner | one job | Pages deployment with the website and signed package repositories |

The `release-*.yml` and `website-build.yml` files also have `workflow_dispatch`, so a package or website build can be run on its own from the Actions tab without publishing. The launcher needs libadwaita 1.8 or newer, which the Debian, RPM and Arch packages declare.

`Checks` compiles the website on every push and pull request through `website-build.yml`. Deployment to GitHub Pages happens only through `release.yml` when `VERSION` changes on `main` (or on manual dispatch), keeping published documentation aligned with the latest released version and deploying the website and newly signed package repositories together.
