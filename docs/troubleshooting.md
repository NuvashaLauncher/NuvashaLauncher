# Troubleshooting

This page collects failures Nuvasha Launcher actually reports, what causes them, and where to look next. It is organised by the part of the launcher involved. Problems that come from Microsoft, Mojang, Modrinth, Adoptium or Flatpak are marked as external, because the launcher can only show what those services answered.

## Where errors appear

Nuvasha reports failures in the following places.

| Surface | Behaviour |
| --- | --- |
| Toast | Short-lived message (about five seconds) over the page or dialog that started the action. |
| Inline message | Appears in the affected form, setting, or list. Some messages show extra diagnostic information on hover. |
| Alert dialog | A message over the current view. Dismiss it with **Close** or **OK**. |
| Status page | Replaces the current content. The modpack installer offers **Back** and can offer **Retry**. The Java release list offers **Retry**. |
| Launcher log | A direct modpack download from the version picker resets the button to **Download** and logs the error. Modpack failures after the installer closes are also logged. |

Most messages are a friendly summary produced by the launcher. The raw diagnostic may contain an HTTP status, a file path, or a library message. Some inline messages expose the original diagnostic on hover. Launch failures can also have more context in the instance’s **Logs** tab.

## Logs and diagnostic files

The per-instance **Logs** tab is the first place to look for launch problems. It combines the launcher's own state messages with the game's standard output and error, and has **Search**, **Copy** and **Open folder** actions. The log is kept in memory and trimmed to the line limit configured in Settings.

On disk:

| What | Where |
| --- | --- |
| Instance directory | `<user data>/nuvashalauncher/instances/<id>` by default, or the custom path shown in the instance settings |
| Game log directory | `<instance>/logs` (`latest.log` and rotated logs written by Minecraft) |
| Crash reports | `<instance>/crash-reports` |
| Instance registry | `<user data>/nuvashalauncher/instances.json` |
| User data | `~/.local/share/nuvashalauncher` |
| Cache | `~/.cache/nuvashalauncher` (versions, icons, capes, API and download cache) |
| Accounts | `libsecret`: the desktop Secret Service, or the XDG Secret Portal in Flatpak |

In a Flatpak install, replace the paths above with `~/.var/app/com.github.NuvashaLauncher.NuvashaLauncher/data/nuvashalauncher` and `~/.var/app/com.github.NuvashaLauncher.NuvashaLauncher/cache/nuvashalauncher`.

The launcher log masks known credentials and the player UUID for the current launch. It still shows the launch command with non-sensitive arguments. Minecraft writes `latest.log` and crash reports directly. Review any log or report for credentials and personal information before sharing it.

The command line is useful for a quick check without the window:

```sh
nuvashalauncher --version
nuvashalauncher --list-instances
nuvashalauncher --list-java
```

A command that fails exits non-zero and prints the reason to standard error.

## Sign-in and accounts

### “Your saved sign-in is no longer valid. Sign in again.”

**Cause:** the stored Microsoft refresh token can no longer be exchanged for a new token. The account enters the *Needs sign-in* state.

**Diagnose:** open the account menu; the affected account is marked as needing sign-in. `nuvashalauncher --list-accounts` shows the stored accounts.

**Fix:** sign in again from the account menu or with `nuvashalauncher --sign-in`. If it happens repeatedly, remove the account with `nuvashalauncher --remove-account=ACCOUNT` and add it again. Other accounts and instances are not affected.

**External?** Usually Microsoft's token service, not Nuvasha.

### “The sign-in request expired. Start again to get a new code.”

**Cause:** the device code from Microsoft was not confirmed in time.

**Fix:** start the sign-in again and enter the new code at the address the dialog shows.

### “Sign-in was declined. Start again if you want to sign in.”

**Cause:** the sign-in was refused in the Microsoft flow.

**Fix:** start it again and approve it, or check that the account is allowed to sign in at all.

### “This account does not own Minecraft: Java Edition.”

**Cause:** Microsoft signed the account in, but the Minecraft entitlement check found no Java Edition licence.

**Fix:** use the Microsoft account that owns Minecraft: Java Edition. This is an account entitlement, not a launcher setting.

### “Set up a Minecraft: Java Edition profile on minecraft.net, then try again.”

**Cause:** the account owns Java Edition but has no Minecraft profile.

**Fix:** create the profile on [minecraft.net](https://minecraft.net), then sign in again.

### Xbox account messages

These are shown by the launcher after Xbox Live or XSTS refuses the account:

- *this Microsoft account has no Xbox profile behind it yet: sign in to xbox.com once with it, then sign in here again*
- *this is a child account: it has to be added to a Microsoft family by an adult before it can play*
- *Xbox Live is not available for the country this account is registered in*
- *this account needs an adult to verify it before it can play, which is what South Korean accounts have to do*

**Cause:** the Microsoft account is not ready for Minecraft: Java Edition (no Xbox profile, family restrictions, country, or age verification).

**Fix:** follow the instruction in the message on Microsoft's own sites, then sign in again here.

### “Microsoft sign-in failed. Try again.”

**Cause:** an unclassified Microsoft service refusal.

**Fix:** retry, and check that the other services (Mojang, Modrinth) are reachable. If only sign-in fails, it is likely Microsoft-side.

### “Microsoft sign-in is not configured in this build. Update the launcher.”

**Cause:** the build was compiled without a Microsoft client ID.

**Fix:** use an official release or update the launcher. Nothing in the settings can fix it.

### “Could not save the account. Check your system keyring and file permissions.”

**Cause:** the account was authenticated but could not be written to `libsecret`.

**Diagnose:** check that a Secret Service is running and unlocked (GNOME Keyring, KWallet, or the XDG Secret Portal). On Flatpak, the portal is used instead of direct D-Bus access. Check permissions on the user data directory.

**Fix:** unlock or restart the keyring, then sign in again. On Flatpak, make sure the portal is available in the desktop session.

### Offline accounts

An offline account can only be created after at least one Microsoft account is stored, and launching still requires a stored Microsoft account. If the offline option is unavailable, add a Microsoft account first. Switch with `nuvashalauncher --switch-account=ACCOUNT`.

## Downloads, updates and network

These messages come from the shared download layer and are reused by instance creation, loader installation, modpack import and Java downloads.

| Message | Meaning |
| --- | --- |
| The connection failed. Check your internet connection and try again. | DNS, TLS, refused or closed connection, or timeout. |
| The service returned an invalid response. Try again later. | The server answered with something the launcher cannot parse. |
| The service rejected the request. Try again later. | A non-success HTTP status. |
| Too many requests. Wait a moment and try again. | HTTP 429 from Modrinth, Mojang, Adoptium or another service. |
| The downloaded file failed verification. It was not installed. Try downloading it again. | The checksum did not match. A download is retried once, then reported. |
| The archive is invalid or unsafe. Download it again from a trusted source. | A ZIP, `.mrpack` or Java archive could not be read safely. |
| Could not read or write files. Check the location, permissions, and free disk space. | A local filesystem failure. |
| Access was denied. Check the folder permissions. | Permission denied on the destination. |
| There is not enough free disk space. | The destination filesystem is full. |
| The file or folder was not found. Check its location. | A source or destination path disappeared. |
| The destination already exists. Choose another location. | A file or directory is already at the target path. |

**Diagnose:** retry first. If the failure repeats, check the instance directory and the cache path (`~/.cache/nuvashalauncher` or the Flatpak equivalent), free space, and file ownership. `nuvashalauncher --clear-cache` clears the global download cache; installed instance content is not removed.

**External?** Connection, HTTP and rate-limit failures usually come from the remote service. If browsing Modrinth works but one file fails, it is probably that file or project; if every network action fails, check the local connection first.

## Java runtime

### “No compatible Java runtime was found.”

**Cause:** no detected or configured Java runtime satisfies the Minecraft version and loader.

**Diagnose:** `nuvashalauncher --list-java` lists the detected runtimes. The instance settings show the selected Java path.

**Fix:** install a Java runtime for the required version, open **Java downloader** under **Java** in Preferences or Instance Settings, or run `nuvashalauncher --download-java=21` (or `17`, `8`, …). Select the runtime in Instance Settings if needed. A stale custom path is cleared automatically so detection can take over.

### “Select a Java runtime with desktop support, not a headless installation.”

**Cause:** the selected runtime has no AWT/X11 window bridge, so Minecraft cannot open its window.

**Fix:** install a full JDK/JRE rather than a headless package, then select it again.

### “The Java executable could not be used. Select a working Java runtime.”

**Cause:** the executable could not be started, or it did not report a usable version.

**Fix:** run `nuvashalauncher --list-java`, pick another runtime, and confirm the file exists and is executable.

### “This system architecture is not supported by Eclipse Temurin.”

**Cause:** the Adoptium downloader has no build for this architecture.

**Fix:** use a distribution-provided Java runtime instead; the rest of the launcher still works.

Java downloads can also fail with the archive, response, disk and permission messages above. Retry, check free space, and check that the Java directory is writable.

## Instances and files

### “The destination already exists. Choose another location.”

**Cause:** the instance name or directory is already used, overlaps another instance directory, or already exists on disk.

**Diagnose:** `nuvashalauncher --list-instances` shows the registered instances and their directories.

**Fix:** choose a different name or directory, or move or remove the existing one first. Instance directories must be absolute, cannot contain `..`, cannot be the filesystem root or the launcher data directory, and cannot overlap another instance.

### “This instance is no longer available. Refresh the instance list.”

**Cause:** the instance was removed, or its directory disappeared while the window was open. A file monitor prunes externally deleted instance directories.

**Fix:** refresh the list. If the directory was moved back, restart the launcher so it is scanned again.

### “Choose another instance name or directory.”

**Cause:** the name is empty, contains a forbidden component, or the path is not usable. The same summary is used when `instances.json` cannot be read.

**Diagnose:** try a simple name with no slashes. If it affects every instance at startup, the registry at `<user data>/nuvashalauncher/instances.json` may be corrupt; keep a copy before changing anything.

## Mod loaders and modpacks

If an instance’s **Mods** tab says **No mod loader**, select **Choose** to open the **Loader** picker under **Minecraft** in Instance Settings.

### “Modpack download limit reached. You can raise it in Settings.”

The default per-file download limit is 4 GiB. **Settings → Mods & modpacks** lets you raise it to 32 GiB. The combined download limit is 64 GiB per installation.

The separate **Extraction limit** applies to unpacked archive contents and defaults to 32 GiB. You can raise it to 256 GiB. If a trusted pack exceeds that limit, the installer may report that the archive is invalid or unsafe.

### “Could not install this mod loader. Choose another version or inspect Technical Details.”

**Cause:** the loader has no version for that Minecraft version, its installer or processors failed, a library address was unusable, or a download failed.

**Diagnose:** the Logs tab contains the launcher's messages around the failure; the loader installer's own processor output is included there.

**Fix:** choose another loader version, confirm the instance has a working Java runtime (Forge and NeoForge run installer processors with Java), and retry. If the loader publishes nothing for the selected Minecraft version, pick another version.

**External?** Loader metadata and files come from Fabric, Quilt, Forge or NeoForge.

### “Could not install the modpack”

**Cause:** a file in the pack could not be downloaded, verified or written.

**Fix:** retry with **Retry**. Check free space and permissions. If one file keeps failing, the pack's source may be unavailable.

### “Pack could not be fetched”

**Cause:** the `.mrpack` or one of its files could not be downloaded.

**Fix:** retry, check the connection, or import a local copy of the pack.

### “Invalid pack”

**Cause:** the `.mrpack` is not a readable Modrinth pack: bad index, unsafe path, oversized archive, or a missing manifest.

**Fix:** download it again from a trusted source, or export it again. The launcher rejects packs whose paths would escape the instance directory.

### “Could not load versions. Try again.”

**Cause:** the Modrinth version list for the project could not be fetched or parsed.

**Fix:** retry later; this is usually Modrinth or the network.

### “This version has no pack file”

**Cause:** the selected Modrinth version does not provide a `.mrpack` download.

**Fix:** choose another version of the pack.

## Launching and crashes

### “Sign in with a Microsoft account to play.”

**Cause:** no Microsoft account is stored, so the launcher refuses to start the game.

**Fix:** sign in first. Offline accounts alone are not enough for launch.

### “Your instance settings are invalid. Check the selected version and JVM arguments.”

**Cause:** the launch document has no main class, the argument template cannot be built, or the instance's version/JVM arguments are invalid.

**Fix:** check the selected Minecraft version and loader, reset custom JVM arguments, and look at the Logs tab for the launcher's own message before the failure.

### “No compatible Java runtime was found.” / headless Java at launch

See [Java runtime](#java-runtime).

### “A new crash report was created. Open the logs for details.”

**Cause:** the game exited with a non-zero status, was killed by a signal, or wrote a crash report. The launcher scans `<instance>/crash-reports` for a report newer than the launch.

**Diagnose:** the Logs tab shows `the game exited with code N` or `the game was stopped by signal N`, followed by the game output. Open the logs folder from the Logs tab and read `latest.log` and the newest file in `crash-reports`.

**Fix:** this is a Minecraft or mod failure, not a launcher failure. Check that the mods match the Minecraft version and loader, remove recently added mods, lower the memory or JVM arguments if the log shows out-of-memory, and read the crash report's top exception.

### The game does not start a second time

The launcher refuses to start an instance while a process for it is still active. Stop the running game first (the Play button becomes a stop action while it runs).

## Game metadata

### “The game metadata is invalid or unavailable. Refresh the version list and try again.”

**Cause:** Mojang's version manifest or a version document could not be fetched or parsed, the version does not exist, an `inheritsFrom` chain is broken or cyclic, or the metadata cache is unusable.

**Fix:** refresh the version list and retry. Check the connection and free space in the cache directory. If only one version fails, try another version.

## General errors

### “The operation failed. See Technical Details for more information.”

**Cause:** a failure without a more specific mapping: an unrecognised error domain or an I/O failure.

**Diagnose:** retry once, then look for an inline error label (hover for the original message), the Logs tab, or the terminal output of the CLI command.

### “The requested file, project, or compatible version was not found.”

**Cause:** Modrinth has no such project, version, or file for the selected filters.

**Fix:** clear filters, choose another Minecraft version or loader, or open the project on Modrinth to confirm it still exists.

## Reporting a bug

Include:

1. The Nuvasha Launcher version (`nuvashalauncher --version`) and how it is installed (Flatpak, Debian, Fedora, Arch, or source).
2. The exact message and what you were doing.
3. Whether the failure is reproducible and which instance, Minecraft version and loader are involved.
4. The relevant lines from the Logs tab (**Copy**) or the game's `latest.log`/crash report.
5. For packaging problems, which package and architecture.

Open issues at <https://github.com/NuvashaLauncher/NuvashaLauncher/issues>. Remove access tokens and other private information from any text or files you attach.
