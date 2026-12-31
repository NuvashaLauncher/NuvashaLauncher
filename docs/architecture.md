# How Nuvasha launches a game

The Play button and the command line both start Minecraft through the same code. If both fail at the same point, start in `src/core/launcher/`. If only one fails, check its inputs and how it handles the result.

## Starting a launch

The window model and `src/cli/cli-headless.c` both call `nuvashalauncher_launcher_start()`. The first check rejects a second launch while the instance is busy or its modpack is updating. The directory lock comes later and protects the instance across processes.

```mermaid
flowchart TD
    accTitle: From a launch request to the Minecraft manifest
    accDescr: A busy launcher or a modpack update blocks a new request. An accepted request checks the account before locking the instance and fetching the manifest.
    request([Play or CLI launch]) --> guard{Busy or<br/>updating?}
    guard -->|Yes| ignore[Leave current work alone]
    guard -->|No| prepare[Begin preparation]
    prepare --> stored{Microsoft login<br/>on file?}
    stored -->|No| signin[Needs sign-in]
    stored -->|Yes| account[Resolve the launch identity]
    account -->|Refresh required| refresh[Refresh the account]
    account -->|Ready| lock[Lock the instance directory]
    refresh -->|Success| lock
    refresh -->|Sign-in required or declined| signin
    lock -->|Acquired| manifest([Fetch version manifest])
    lock -->|Unavailable| failed[Launch failed]
```

In `src/core/launcher/launcher.c`, a one-time offline name bypasses account selection. The stored Microsoft account check in `launcher-control.c` still applies. Otherwise an explicit account takes precedence over the instance binding, then the active account. A missing explicit account fails the launch. A missing binding falls back to the active account.

## Loader and Java selection

Follow `on_manifest_ready()` in `launcher-loader.c`. For a built-in mod loader, an unsupported loader or missing loader version stops preparation. The diagram follows the successful paths.

```mermaid
flowchart TD
    accTitle: Which Java runtime is used for each loader
    accDescr: Forge and NeoForge pick Java from the base game before installation. Fabric and Quilt merge a profile with the base game. Vanilla and Custom start with the base game alone. All paths apply instance patches before file resolution.
    loader{Loader type}
    loader -->|Vanilla or Custom| base[Load Minecraft version]
    loader -->|Fabric or Quilt| profile[Fetch loader profile]
    profile --> merge[Load Minecraft version<br/>and merge profile]
    loader -->|Forge or NeoForge| game[Load Minecraft version]
    game --> early[Choose Java for installer]
    early --> install[Install loader and merge<br/>its version description]
    base --> patch[Apply instance patches]
    merge --> patch
    install --> patch
    patch --> selected{Java chosen?}
    selected -->|Yes| resolve
    selected -->|No| choose[Choose Java using<br/>patched requirements]
    choose --> resolve[Resolve dependencies and assets]
    resolve --> ready([Ready to build the launch command])
```

The installer path reuses its Java selection and passes the installer’s client JAR to the resolver when available. The resolver needs the Java architecture to choose native libraries. Check `src/core/java/` for runtime selection and `src/core/minecraft/` for file resolution.

## Running Minecraft

Check `launcher-prepare.c` when a preference seems to have no effect. A nonempty instance JVM argument string replaces the global string. Zero for instance memory uses the global value. For performance switches, an explicit “off” overrides a global “on”.

The same file handles Quick Play. If the game lacks singleplayer support, Nuvasha logs a warning and launches without selecting a world. For a server, it can fall back to the older host and port arguments.

```mermaid
sequenceDiagram
    accTitle: From resolved files to a running game
    accDescr: The launcher checks optional tools and builds arguments. After Java starts, it reads output, filters sensitive values and watches for exit.
    participant Plan as Preparation
    participant Tools as Worker
    participant Process as Launcher
    participant Game as Minecraft
    Plan->>Tools: Look up optional tools<br/>and legacy server details
    Tools-->>Plan: Return lookup results
    Plan->>Plan: Build session<br/>and arguments
    Plan->>Process: Request game start
    Process->>Process: Configure environment
    Process->>Game: Start Java
    Process->>Process: Enter Running
    Game-->>Process: Standard output and errors
    Process->>Process: Filter private values<br/>before logging
    Game-->>Process: Exit status or signal
```

For incorrect arguments, start with `launch-arguments.c`. For a process that fails to start, check `launcher-process.c`. Log filtering lives in `launcher-log.c`.

## Stopping and detecting crashes

Stopping during preparation cancels the work and invalidates late callbacks. Once the game is running, Stop sends SIGTERM to its process group. If the game is still running after five seconds, the launcher sends SIGKILL.

```mermaid
flowchart TD
    accTitle: How the launcher distinguishes a stop from a crash
    accDescr: After output and native library cleanup, a requested stop wins. Otherwise an abnormal exit or a fresh crash report counts as a crash.
    exited([Game process exited]) --> drain[Finish reading output<br/>or reach the drain timeout]
    drain --> cleanup[Clean up extracted native libraries]
    cleanup --> requested{Stop<br/>requested?}
    requested -->|Yes| stopped[Stopped]
    requested -->|No| normal{Exit code 0?}
    normal -->|No| crashed[Crashed]
    normal -->|Yes| report{Fresh crash<br/>report?}
    report -->|Yes| crashed
    report -->|No| stopped
```

A signal or a nonzero exit code counts as a crash unless Stop was requested before exit. For code zero, `launcher-finish.c` checks for a regular file in the crash report directory modified during or after the second the game started. If the directory cannot be opened, the clean exit remains a normal stop. Leaving a busy state releases the instance lock and the playing account.

## Interface and state

The main window displays a `GtkGridView` backed by `GtkNoSelection`. The grid keeps the same card layout as it grows from two to six columns. Activating a card opens its management dialog. Play and the card menu act on the instance bound to that card. Keyboard focus can move without changing the target of an open dialog.

The card menu and instance settings share folder, duplicate and delete actions in `src/ui/widgets/instance-actions.c`. Deletion checks the launcher state before showing the confirmation and again when the user confirms.

Store settings for one game in the instance model and save them through its manager. Use GSettings for global preferences. Keep temporary choices and search text on the page. Bind controls to existing properties so that changing a value elsewhere updates the display.

Define reusable layouts in `data/resources/ui/`. Connect templates to their owner, give icon-only controls accessible names and tie signal handlers to the receiving object’s lifetime. Verify keyboard focus and dialog navigation at the minimum window size when moving controls.

## Background work

Use the helpers in `src/core/util/task.h` for new background operations. A task scope tracks a single operation and its cancellation. A task sequence coordinates dependent steps. Never access a GTK widget from a worker thread.

For example, the [world import change](../CONTRIBUTING.md#change-a-feature) passes paths to a worker. The worker returns a result through GTask. The completion handler checks the result before updating the page. Test closing the page before completion.

Return a structured error from core. Map it to a translated message in `src/core/app/errors.c` and use the shared UI feedback helpers to display it. Treat cancellation separately from failure.

## Pack updates

Keep provider-specific requests in the Modrinth and CurseForge modules. Use the shared content catalog for browsing. For archive compatibility, see [modpack formats](formats.md).

Nuvasha builds the updated pack in a temporary folder, then swaps it with the instance folder. Changes to `src/core/modpack/modpack-update.c` must account for both the files on disk and the saved instance metadata. Verify rollback on a failed save and recovery after interruption. Use disposable instances for these checks.
