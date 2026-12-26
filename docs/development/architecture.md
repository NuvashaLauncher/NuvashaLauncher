# Architecture

Public headers under `src/` document the APIs. This guide explains how the launcher fits together.

## Overview

Nuvasha Launcher is a single-binary GTK 4 / libadwaita desktop application for Linux. It manages Minecraft instances, downloads Minecraft, Modrinth, and CurseForge content, selects a compatible Java runtime, and spawns one game process per instance without a background daemon.

Long-running network, filesystem, and subprocess operations expose GIO-style async APIs that return results on the thread-default main context (normally the GTK main loop). UI widgets trigger operations and react to signals. Some tasks belong to the page, while managers, `NuvashaLauncherMainWindowModel`, and launchers own longer-lived session work. Closing the main window destroys the GTK widget tree; if a game launch, download, skin upload, or pending save is still active, `src/main.c` holds `GApplication` until background work finishes, and recreates the main window on activation or when a game crashes (opening the crashed instance's Logs tab).

## Repository Layout

| Path | Contents |
| --- | --- |
| `src/main.c` | Process entry point. |
| `src/core/` | Launcher logic with no widgets, grouped by subsystem: `accounts/`, `app/` (context, desktop-shortcut, errors), `content/`, `curseforge/`, `download/` (including `http-client`), `instance/`, `java/`, `launcher/`, `loaders/`, `minecraft/`, `modpack/`, `modrinth/`, and `util/` (fs, fs-tree, i18n, json, line-reader, settings, settings-schema, task, task-sequence, task-watch). |
| `src/ui/` | GTK 4 / libadwaita widgets, grouped into `window/`, `pages/`, `dialogs/`, `users/`, and `widgets/`. |
| `src/cli/` | Command-line handling (`cli*.c`). |
| `data/` | Application assets: compiled GResource templates/stylesheet/icons (`data/resources/`), desktop entry, MIME type, AppStream metainfo, GSettings schema, hicolor icons, bash completion, and the man page. |
| `tests/` | Test sources grouped by subsystem, cross-module integration tests, a shared runner and fixtures. |
| `po/` | Translation catalogs. |
| `packaging/` | Flatpak, Debian, RPM, and Arch packaging. |
| `website/` | Website source (template, page bodies, stylesheet, JavaScript, website-only images) and its static site generator; builds into the ignored `website/build/` directory. |
| `build-aux/` | Translation check and Flatpak runtime smoke-test scripts invoked by Meson targets. |
| `docs/` | User documentation (`docs/user/`) and architecture/developer handbook (`docs/development/`). |
| `.github/` | GitHub Actions workflows, composite actions, issue templates, and Dependabot configuration. |

Meson (`src/meson.build`, `tests/meson.build`) enforces the core, CLI, and UI include boundaries. Core and project tests also link without GTK or libadwaita. For placement and include rules, see [Project structure](structure.md).

## Async Ownership

`task.c` defines two primitives:

- `NuvashaLauncherTaskScope`: ref-counted owner of a single async operation, its `GCancellable`, tracked GLib source IDs, and lifecycle state. Callers can cancel via `nuvashalauncher_task_scope_cancel()` (or tie it to a cancellable with `nuvashalauncher_task_scope_follow_cancellable()`) without freeing state needed by late callbacks.
- `NuvashaLauncherTaskSequence`: runs a chain of async steps where each completion callback advances to the next.

Because dialogs and pages can close while work is in flight, callbacks must never assume the initiating widget is still alive; state lives in scope-owned data and immediate completions defer to an idle callback so `_async()` functions always return their handle first.

## Downloads, Caches & Content

### Download Service

`NuvashaLauncherDownloadService` (`download.c`) owns one `SoupSession` with interactive and bulk queues. Limits are 24 concurrent transfers total and 20 bulk transfers (`MAX_CONCURRENT`, `MAX_BULK_CONCURRENT`).

File transfers check the destination and global hash cache before acquiring a network concurrency slot (skipping the global hash cache for `<user cache>/nuvashalauncher/versions/` and already-shared Minecraft `assets/`, `libraries/`, and `versions/` under `<user data>/nuvashalauncher/minecraft/`, keying `files/` entries by hash algorithm prefix `md5-`, `sha1-`, `sha256-`, `sha512-`, and using `FICLONE` reflinks when supported with an async copy fallback), stream into a temporary file while hashing, verify HTTP status and checksum, run `fsync` on a worker thread for interactive transfers (skipping per-file `fsync` on bulk transfers), and atomically rename into place. Checksum mismatches retry once; network errors, HTTP 5xx, and HTTP 429 retry with bounded backoff and `Retry-After` (up to 3 attempts).

API JSON responses are cached on disk under provider-specific (`modrinth/api/`, `curseforge/api/` with SHA-256 credential isolation) and shared (`api/`) directories in the raw-body `NLC1` format (header line with timestamp and ETag followed by unescaped JSON) and checked according to `cache-expiration`, with parsing offloaded to a worker thread, `utimensat()` freshness updates on `304 Not Modified`, and stale fallback when offline. Modrinth requests also deduplicate identical in-flight queries (`modrinth-requests.c`). Clearing the cache removes only the global cache tree, not installed instance content.

### Minecraft Resolution & Mod Loaders

- Metadata and resolution (`minecraft-versions.c`, `minecraft-resolve.c`) evaluate OS/feature rules, resolve `inheritsFrom` chains (with cycle detection), download and verify client JARs, libraries, logging configs, and assets (parallelizing asset SHA-1 checks across a `GThreadPool`), extract Linux native JARs safely, and assemble the classpath and arguments. Shared client artifacts live under `<user data>/nuvashalauncher/minecraft/` and are reused across instances.
- Loaders (`loaders.c`) support Vanilla, Fabric, Quilt, Forge, and NeoForge. Fabric and Quilt merge version profiles directly; Forge and NeoForge download the installer JAR, run client processors with Java, and store the result in the shared data directory. Failed installers never register partial loaders.

### Modrinth & CurseForge Content & Modpacks

- Content (`modrinth.c`, `curseforge/`, `content-index.c`, `content-page-install.c`, `content-page-updates.c`) supports both Modrinth and CurseForge (with Murmur2 fingerprinting for CurseForge identification and unified provider disk caching). It filters mods by Minecraft version and loader, resource/shader packs by Minecraft version, and per-world datapacks by Minecraft version and the `datapack` loader (`<world>/datapacks`). Instances, Content, Modpack Browser, Worlds, Servers, Skin, and Logs lists use virtualized `GtkListView` models backed by a 256-entry LRU icon texture cache (`icons.c`) with off-main-thread decoding and cancellation on row recycle; `logs-page.c` appends filtered log lines incrementally, reads saved `.log`/`.log.gz`/crash-report history, and uploads logs to `mclo.gs`, `0x0.st`, or `dpaste`. Browser rows support batch multi-select installs and per-row version downloads, with parallel content installs, install-time dependency resolution, and batch updates. A consolidated per-folder `.index.json` (with atomic batch writes) tracks provider, hashes, sizes, `mtime_usec`, IDs, metadata, update-lock state, provided aliases/Jar-in-Jar IDs, and dependencies so scans avoid re-hashing unchanged files.
- Modpacks (`modpack*.c`, `modpack-curseforge.c`, `modpack-prism.c`) support Modrinth `.mrpack` (`modrinth.index.json`), CurseForge `.zip` (`manifest.json` + `overrides/` + `modlist.html`), and PrismLauncher / MultiMC `.zip` (`mmc-pack.json`, `instance.cfg`, `.pw.toml`, `patches/`, `libraries/`). Imports validate manifests and archive paths/links/hosts/hashes/sizes, reuse matching cached files, stage downloads in parallel before registering the instance, and run in the background via the header downloads indicator. Both Modrinth and CurseForge modpacks support version switching/updates and `.mrpack`/`.zip` export.
- Desktop shortcuts (`desktop-shortcut.c`) generate escaped Freedesktop `.desktop` entries with SHA-256 deduplicated filenames for instances, worlds, and servers (and offline usernames via CLI `--create-shortcut`).
- Java discovery, worlds, and servers (`java-discovery.c`, `java-download.c`, `worlds-page.c`, `servers-page.c`) cache Java probe metadata in `<user cache>/nuvashalauncher/java-cache.json`, verify Mojang manifests and files with SHA-1 or Temurin archives with SHA-256, lazy-load Worlds and Servers tabs on first view, reorder rows via native GTK4 drag-and-drop, and read/write `servers.dat` asynchronously.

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
    L->>A: resolve account (instance / override / active) & refresh token
    L->>V: fetch manifest & version JSON
    alt Forge / NeoForge
        L->>J: probe/detect compatible Java
        L->>M: run installer & merge version JSON
    else Fabric / Quilt
        L->>M: fetch loader profile & merge version JSON
        L->>J: probe/detect compatible Java
    else Vanilla / Custom
        L->>J: probe/detect compatible Java
    end
    L->>R: download & verify game files
    R-->>L: resolved version
    L->>L: build argv (-Xms/-Xmx/PermGen<8) & redact
    L->>P: spawn
    P-->>L: stdout/stderr lines
    P-->>L: exit status or signal
    L-->>Caller: state & output signals
```

States: `Preparing` → `Downloading` → `Launching` → `Running` → `Stopping` → `Stopped` or `Crashed` (plus `Failed` and `Needs sign-in` before start).

Java discovery scans `<user data>/nuvashalauncher/java`, `$JAVA_HOME`, `PATH`, `/usr/lib/jvm`, `/usr/lib64/jvm`, `/usr/java`, `/usr/local/java`, `/opt`, `~/.jdks`, `~/.sdkman/candidates/java`, `~/.asdf/installs/java`, `~/.local/share/mise/installs/java`, and user-configured `custom-java-paths`. It checks for AWT's X11 bridge (`libawt_xawt.so`), rejects headless runtimes at launch, and avoids downgrading major versions.

Stopping sends `SIGTERM` to the process group and escalates to `SIGKILL` after 5 seconds. Process output is bounded per line and capped to the configured log-line limit.

## Packaging and sandbox

Flatpak uses the GNOME runtime and desktop portals for file selection and secret storage. See the [Flatpak manifest](../../packaging/flatpak/io.github.nuvashalauncher.nuvashalauncher.yml) for the exact permissions and [the packaging guides](releasing.md#build-and-publish) for supported distribution packages.

## Persistence Layout

Base directories follow GLib's XDG user-data and user-cache paths:

| Data | Location |
| --- | --- |
| Instance metadata | `<instance>/instance.json` (self-contained, portable, `schema_version: 1`) |
| External instance paths | `<user data>/nuvashalauncher/external-instances.json` (`schema_version: 1`, only for instances outside `instances/`) |
| Portal desktop shortcuts | `<user data>/nuvashalauncher/portal-shortcuts.json` (`schema_version: 1`, Flatpak Dynamic Launcher shortcut registry) |
| Modpack metadata | `<instance>/modpack.json` (`schema_version: 1`, provider, IDs, ISO-8601 `published_at`, sorted managed `files[]`) |
| Instance directories | `<user data>/nuvashalauncher/instances/<folder>` by default (or custom path) |
| Content metadata index | `<instance>/{mods,resourcepacks,shaderpacks}/.index.json`, `<world>/datapacks/.index.json` (`schema_version: 1`, sorted, pretty-printed) |
| Accounts & active account | `libsecret` (XDG Secret Portal in Flatpak; desktop Secret Service natively) |
| Shared game files & loaders | `<user data>/nuvashalauncher/minecraft/{assets,libraries,versions,natives,logging,loaders}/` |
| Launcher Java runtimes | `<user data>/nuvashalauncher/java/` |
| Saved skins | `<user data>/nuvashalauncher/skins/` |
| Image cache | `<user cache>/nuvashalauncher/images/{external,local,capes}/` |
| Version metadata cache | `<user cache>/nuvashalauncher/versions/` |
| Provider API & file caches | `<user cache>/nuvashalauncher/modrinth/{api,files}/`, `<user cache>/nuvashalauncher/curseforge/{api,files}/` |
| Shared API & file caches | `<user cache>/nuvashalauncher/api/`, `<user cache>/nuvashalauncher/files/` |
| Java probe cache | `<user cache>/nuvashalauncher/java-cache.json` (`schema_version: 1`) |
| Preferences | GSettings (`io.github.nuvashalauncher.nuvashalauncher`) |

Complete document writes use temporary files and atomic replacement.

## Security Properties

- Downloads require `https://` (`http://` is allowed only for loopback tests), enforce TLS validation, verify published hashes, and write atomically via temp files. The shared download service validates each redirect before sending it, including the modpack host allowlist when applicable.
- Path checks reject `..`, absolute paths, backslashes, and overlapping instance directories. Recursive filesystem ops use `G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS`; archive extraction rejects symlinks and hardlinks and opens output files with `O_NOFOLLOW`.
- Resource bounds are capped: remote JSON (64 MiB), native ZIP entries (64 MiB per entry, 256 MiB total), `modrinth.index.json` (8 MiB), `.mrpack` entries (65,536), total unpacked `.mrpack` size (32 GiB by default, up to 256 GiB in Settings), and manifest downloads (4 GiB per file by default, configurable up to 32 GiB, and 64 GiB combined per install). The modpack reader accepts ZIP directly.
- Account tokens are redacted from logs and error messages before recording. For Java 9 and newer the authenticated game arguments are passed via an anonymous argument file, keeping them out of the OS command line. Java 8 receives the game arguments directly. The file descriptor is inherited by the Java process, and code running as the same user may still be able to read it. External/service strings rendered in GTK widgets disable Pango markup.

## Build, Test and CI

See [Contributing](../../CONTRIBUTING.md) for local setup and [Writing and running tests](tests.md) for the test runner and its environment. The [Checks workflow](../../.github/workflows/ci.yml) runs the following jobs on pushes and pull requests.

| Workflow | Job name | Container | Runs | Checks |
|---|---|---|---|---|
| `build.yml` | Compile and test | `fedora:45` | `x86_64`, `aarch64` | strict `-Dwerror=true` build and `meson test` |
| `sanitizers.yml` | Memory sanitizers | `fedora:45` | `x86_64`, `aarch64` | `-Db_sanitize=address,undefined` and `meson test` (ASan, UBSan, LSan) |
| `static-analysis.yml` | Static analysis | `fedora:45` | `x86_64`, `aarch64` | `-Dstatic_analysis=true` (`-fanalyzer`) |
| `metadata.yml` | Desktop and AppStream metadata | `fedora:45` | `x86_64` | `meson test --suite validate` (`desktop-file-validate`, `appstreamcli validate`) |
| `i18n.yml` | Translations | `fedora:45` | `x86_64` | `build-aux/check-translations.sh --check-po` (`POTFILES.in` + PO validation) |
| `flatpak.yml` | Flatpak build | `fedora:45` (privileged) | `x86_64`, `aarch64` | bundle build and `test-flatpak-runtime` |
| `website-build.yml` | Website build | runner | `x86_64` | `meson compile -C build-web website` |

See [Releasing](releasing.md) for publication and deployment.
