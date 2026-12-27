# NuvashaLauncher cleanup plan

## Final audit at 627f10b1

The seven batches in 627f10b1 removed a net 159 production lines and 43 decision points across seven files. The final audit changed documentation only. All 81 tests passed in both the normal and ASan/UBSan builds on the code committed here. The GCC analyzer build passed.

| Measure | Original 79c5825d | Final 627f10b1 | Change |
|---|---:|---:|---:|
| Production C and header lines under src | 104,638 | 102,537 | −2,101 |
| Test C and header lines | 31,588 | 31,788 | +200 |
| Decision points in src C files | 14,064 | 13,290 | −774 |
| Functions above complexity 20 | 122 | 104 | −18 |
| Clone matches | 239 | 214 | −25 |
| Tokens covered by clone matches | 19,388 | 11,872 | −7,516 |

Both snapshots used the scan settings below. Of 214 overlapping matches, 137 have both ends under src. The largest match pairs language labels with Modrinth category labels because the scan normalizes strings. The 39% drop in matched tokens measures duplication coverage, not lines deleted. The latest seven batches left both clone measures unchanged.

### Unused code review

The syntax scan found 3,412 function definitions across 290 C files and headers under src and website. A second check grouped 3,394 distinct names and excluded declarations from references. Of the 99 names without a direct use, 94 were initialization hooks verified against GObject type macros and five were compiler-registered destructors. No additional unused functions or macros were confirmed. All source basenames appeared in Meson and all header basenames appeared in source. Name matching cannot prove runtime reachability or distinguish all file-local functions with identical names.

### Optional follow-up

- Review [path validation](../../src/core/util/fs.c#L66) alongside [relative path validation](../../src/core/util/fs.c#L728). Cover trailing slashes and backslashes in tests before sharing any component checks. The two callers accept different paths.
- Review the [instance settings setters](../../src/core/instance/instance-manager-settings.c#L217) if more settings are added. They share rollback logic but use different property types.
- For future changes, prioritize [asset verification](../../src/core/minecraft/minecraft-resolve-assets.c#L623) and CLI dispatch. Their complexity scores are 39 and 41.

### Error mapping follow-up

[Error messages](../../src/core/app/errors.c) now use tables for 24 domains and 67 code-specific entries. The file shrank from 253 to 215 lines. The lookup function’s complexity fell from 95 to 11, leaving 103 functions above 20. A temporary comparison checked 19,501 inputs against the previous implementation. All results matched, and gettext extracted the same 42 messages.

## Structural cleanup snapshot after Java and CurseForge follow-up against edb34538

| Measure | Before batch 1 | After follow-ups | Reduction |
|---|---:|---:|---:|
| Production C and header lines under src | 104,238 | 103,071 | 1,167 |
| Test C and header lines, including new fixtures | 31,951 | 31,788 | 163 |
| Decision points in src C files | 13,813 | 13,437 | 376 |
| Functions above complexity 20 | 117 | 107 | 10 |
| Clone matches | 236 | 214 | 22 |
| Tokens covered by clone matches | 18,072 | 11,872 | 6,200 |

Lizard measured 3,355 functions, up from 3,301. Decision points sum each function’s cyclomatic complexity minus one so extracting helpers does not inflate the count. The Tree-sitter clone scan covered C and headers under src, tests and website. It normalized identifiers and strings and required at least 100 tokens and 10 lines. Matches can overlap and include translation tables, property bindings and test assertions.

Batch 12 removed 10 production lines and 14 decision points. Instance JSON now uses the settings limits for memory and window dimensions. The website capture tool and launcher share world and server filenames. Mod metadata readers share archive member names, contact handling and nested JSON parsing. Clone counts held steady in this batch.

All 24 functions without direct references in the syntax scan were accounted for by macros or compiler-registered destructors. Every C source basename appeared in Meson and every header basename appeared in source. These checks cannot prove runtime reachability.

### Follow-up through 46e967a7

Compared with edb34538, the launcher had 1,016 fewer production lines and 336 fewer decision points. Tests had 167 fewer lines. The same scan found 215 clone matches covering 12,074 tokens, and 109 functions above complexity 20.

The follow-up covered CurseForge updates, CLI imports, version matching, Markdown rendering, log formatting, category filters and HTTP test fixtures. Both normal and sanitizer builds passed all 81 tests.

### Java and CurseForge follow-up against 46e967a7

| Area | Production lines removed | Decision points removed | Main function complexity |
|---|---:|---:|---:|
| [Java discovery](../../src/core/java/java-discovery.c#L230) | 28 | 13 | 42 → 15 |
| [Java extraction](../../src/core/java/java-download-extract.c#L218) | 76 | 5 | 44 → 23 |
| [CurseForge search](../../src/core/curseforge/curseforge-requests.c#L557) | 47 | 22 | 44 → 6 |

The three changes removed 151 production lines and added four test lines. The tests cover duplicate Java release keys, loader compatibility, category filtering and cache reuse. A separate comparison of the old and new archive path helpers matched on 117,642 generated cases.

The subsequent NBT and Java parsing pass reduced both functions from 44 to 38. Its results and the later batches are included in the final audit above.

## Initial cleanup comparison against 79c5825d

Both columns use Lizard 1.26.2 on C source files under src. The working tree includes new source files. Tree-sitter also examined headers and the website.

| Measure | Baseline | After cleanup |
|---|---:|---:|
| Source files and headers scanned under src and website | 286 | 290 |
| Functions in src C files | 3,275 | 3,301 |
| Functions above complexity 20 | 122 | 117 |
| Sum of cyclomatic complexity | 17,339 | 17,114 |
| CLI dispatch | 133 | 41 |
| Content identification coordinator | 62 | 18 |
| Pack format lookup | 62 | 7 |
| JVM argument construction | 50 | 33 |
| Prism staged import | 28 | 11 |

The source tree under src has 399 fewer lines including four new files. Extraction moved some branching into helpers. Four functions newly appear above 20, including the bounded file reader (27), CLI output validation (23), shared pack metadata parsing (23) and classified Maven path construction (21).

The two pack format switches now share one table. All 35 mappings matched the baseline. Directory and archive packs share JSON parsing and a 1 MiB metadata cap. Regression tests cover different resource and data pack interpretations of format 8, a single-release format and unknown formats.

The reference scan checked definitions against source, headers, tests and UI templates. The five single-reference function candidates are compiler-registered cleanup hooks. No further unused wrappers were confirmed. Textual searches can miss calls made through generated names and cannot establish whether every code path is reachable.

### Final checks

All 81 tests passed in each of the normal and ASan/UBSan builds. The GCC analyzer build with warnings as errors included the launcher and website. The website generated 21 pages with Meson's version 3.6. Local links and the eight website resource copies were checked.

## Audit at 79c5825d

The fresh GCC build with warnings as errors and the separate GCC analyzer build including the website both passed. All 81 Meson tests passed on rerun with the launcher's Mojang Java 21 bin directory added to PATH for that process. The first run skipped test-java-row because the isolated environment could not discover Java. Tests ran directly through Meson because dbus-run-session was unavailable. After cleanup, the normal and debug ASan/UBSan builds each passed all 81 tests. The GCC analyzer build passed as well.

Tree-sitter scanned 286 tracked C sources and headers under src and website. Lizard measured 3,275 functions in src, including 122 with cyclomatic complexity above 20. That threshold prioritizes review. Large switches and mapping tables can score highly even when easy to maintain.

### Changes since the audit

- Removed the unused Minecraft path macro superseded in 272750d1 and three default-provider download wrappers. The core library is static and the project installs no development headers.
- Replaced six C copies of the memory ceiling with [one settings constant](../../src/core/util/settings.h#L58). Both GTK screens already set their four adjustment bounds before loading values.
- Replaced 50 copies of the task-scope string across 24 files with a private key, a [borrowed lookup](../../src/core/util/task.c#L166) and the existing NULL validation mode. The task test checks unmarked, matching and mismatched results.
- Centralized corrupt instance, pending modpack and MMC manifest filenames. The [first archive pass](../../src/core/modpack/modpack-prism.c#L669) now serves both direct and staged Prism imports.
- Shared the [popover button constructor](../../src/ui/widgets/ui-feedback.c#L196) between server and world rows.

### CLI and content follow-up

- [CLI dispatch](../../src/cli/cli.c#L404) now uses separate checks for conflicting actions, launch targets, instance options, memory and output. Help detection also records the option terminator. GLib releases parsed options on every return path.
- [Content identification](../../src/ui/pages/content/content-page-identify.c#L629) now delegates metadata lookup, bulk hashes and CurseForge fingerprints to separate helpers. All four completion paths use the same request release and resume logic.
- Lizard measured the CLI entry point at 41 (previously 133) and the identification coordinator at 18 (previously 62). These scores measure branching within the named functions.
- Modrinth import and export share the index filename. The 8 MiB index limit and CurseForge manifest filename are local to their respective readers and writers.

### CLI imports and CurseForge

- Create, duplicate and import commands share one [instance formatter](../../src/cli/cli-manage.c#L92). Listing worlds and servers now uses the same instance lookup as management commands. The CLI loop releases completed task scopes.
- [CurseForge requests](../../src/core/curseforge/curseforge-requests.c#L766) own the batch size and request body. Imports use the catalog folder mapping for both downloading and recording files.
- A temporary local fixture submitted 102 file IDs. It checked requests of 100 and 2 IDs, returned one file of each supported type, forced one download failure and verified a successful retry with all four indexes.
- The pagination test now enters its query through the search widget so a pending filter change reads the intended text.

### Server and world lists

The [shared list helpers](../../src/ui/widgets/reorder-list.c) build the filtered GTK view, row cards, drag controllers, action menus and search controls. Each page supplies its own binding and drop handlers. Server reordering saves servers.dat. World reordering checks editability and updates LastPlayed. Datapack navigation handles its own search shortcuts.

The [UI suite](../../tests/ui/test-ui.c) sends Ctrl+F and Escape through both pages' key controllers and checks case-insensitive filtering by server name and world folder.

### Downloads and filesystem operations

Cache reads use the [bounded filesystem reader](../../src/core/util/fs.c) with cancellation and modification time from the open file. File copies share the existing wrappers while callers retain their overwrite and symbolic link policies.

Remote JSON uses one 64 MiB limit. The download scheduler reserves four of 24 slots for interactive requests. Downloads use a 60-second timeout and ordinary HTTP sessions default to 30 seconds.

### Modpack ZIP readers

Five ZIP callers share [descriptor-based setup](../../src/core/util/archive-reader.h). The content scanner enables additional filters and the Java installer reads gzip-compressed tar archives. Both share the 64 KiB block size. Callers retain descriptor ownership and their own error handling.

Prism and CurseForge share a bounded text reader with separate metadata limits. The CurseForge tests check a 4 MiB manifest and reject one extra byte.

Prism and CurseForge share [ZIP setup and automatic cleanup](../../src/core/modpack/modpack-zip-private.h). Detection failures stay silent. Imports distinguish first-open and reopen failures. Modrinth retains its descriptor-based reader and separate validation.

Direct and staged Prism imports share one extraction loop for path selection, entry and size limits, writes and stream closure. Tests cover root and nested layouts in both modes, including cancellation and retry for staged imports.

### Export exclusions and shared filenames

The instance header defines the server list and backup names. The content index header defines the corrupt index filename. Both exporters skip launcher metadata and exclude root logs, crash reports, screenshots, saves and server lists by default. These names still work inside other directories.

Modrinth uses the same filter for progress counts and writes. Its optional transient files include additional cache and runtime paths. CurseForge always skips hidden names and root natives. Export tests check server lists, nested names and the Modrinth opt-in.

### Server addresses and network timing

Hostname and bracketed IPv6 addresses share port conversion and the 1–65535 range check. Explicit ports, including 25565, still bypass SRV lookup. Bare IPv6 addresses retain the default port.

Microsoft device sign-in uses a shared five-second polling default. The one-hour response limit and five-second slowdown increment serve separate purposes. Account refresh checks run hourly with a 12-hour renewal window.

### Minecraft and loader library paths

Minecraft resolution and loader installation use the same shared libraries directory name. Instance-local Prism libraries retain their own setting. Maven path construction rejects empty group segments before converting coordinates to filenames. Loader profiles, patches and installer artifacts rely on that validation. Paths supplied directly by manifests still require separate checks.

Legacy Forge installation reuses the resolved path when matching and placing the embedded artifact. Resolver tests cover leading, trailing and repeated group dots and reject directory entries as file paths.

### Loader version lists and installers

Fabric and Quilt share game-version escaping and URL construction for profiles and version lists. NeoForge version requests and installer downloads use the same Maven coordinate selector, including the 1.20.1 exception. The NeoForge API host and artifact repository remain separate. Forge uses its dedicated metadata document. Offline tests cover all four providers and Vanilla.

### Java runtime discovery and installation

[Java executable helpers](../../src/core/java/java.c) check that the configured path is an executable regular file. The JVM probe still checks runtime compatibility separately. Discovery and installation prefer bin/java and fall back to jre/bin/java. The Mojang manifest requires bin/java. Tests cover missing paths, directories and the JDK 8 fallback when the primary binary loses execute permission.

### Instance operations and persistence

Duplicate, delete and move operations share the busy-instance check. Registration checks also cover opening folders. Instance metadata and the external registry share bounded JSON reads, strict schema validation and quarantine handling. Each format owns its version for both reads and writes. Tests verify that malformed registries retain their original contents in quarantine.

### Launcher, accounts and settings

The launcher scans user JVM memory arguments once. Explicit -Xmx still suppresses both heap defaults. One list identifies sensitive options in both command-line forms. The game environment removes GDK_BACKEND and applies GPU overrides explicitly.

OAuth and Minecraft token responses share access-token and expiry parsing. Only OAuth reads refresh tokens. Tests cover nonpositive lifetimes and overflow.

Settings properties, instance properties and GTK adjustments use the same memory, PermGen and game window bounds where applicable. Instance overrides still accept zero to inherit defaults. Settings tests compare compiled schema defaults with C defaults and property ranges.

### Dialogs, website and fixtures

Instance, server and world deletion dialogs share plain-text headings and bodies, destructive styling and cancellation defaults. Each page owns its deletion callback. The website uses Meson's project version for display and asset URLs. Minecraft version and resolution tests share fixture loading, parsing and library lookup.

## 1. Establish a baseline

Run from the repository root with development dependencies installed. Use a fresh Meson directory so the compilation database reflects the current checkout.

```sh
meson setup build-audit
meson compile -C build-audit
meson test -C build-audit --print-errorlogs
```

Record any existing warnings and failing tests. Repeat the build and full test run after each change. Follow [the test guide](tests.md) for the isolated test environment and sanitizer build.

## 2. Check unused and stale code

```sh
meson setup build-analyzer -Dstatic_analysis=true -Dtests=false -Dwebsite=true -Dwerror=true
meson compile -C build-analyzer
git grep -nwE 'nuvashalauncher_download_(global_cache_path|discard_cached_json|json_post_cached_async)' -- src tests
```

The grep command should find zero references to the removed functions in tracked source.

For each candidate, use git log -S with the exact symbol to find the last caller or migration. Check generated sources, macros, GTK template callbacks, signal registrations and external consumers. Remove a confirmed unused wrapper together with its declaration, then run test-download-cache and the full suite. Keep a short rationale for any intentional entry points. Review test-only uses separately.

The [existing analysis workflow](../../.github/workflows/static-analysis.yml) enables GCC -fanalyzer for control-flow defects. Use [GCC warnings](https://gcc.gnu.org/onlinedocs/gcc/Warning-Options.html) for unused static functions and repository-wide reference searches for externally linked functions.

## 3. Find values that should change together

```sh
rg -o --no-filename '"[^"]{5,}"' src -g '*.[ch]' | sort | uniq -c | sort -rn | head -60
rg -n 'https?://|1024 \* 1024|_timeout_add|_set_timeout' src/core
rg -n '\b[0-9]{3,}\b' src/core/modpack -g '*.[ch]'
```

Rank matches by how many places must change for one product decision. Trace each value to its existing owner in Meson, settings, schemas or a module header. Inspect the surrounding code because line searches miss concatenated strings and include translated messages. Expand the numeric scan one subsystem at a time.

Check the full call path before keeping duplicate constants. Forge version requests return the metadata URL before Maven API selection, so the old Forge API constant had no reachable use.

## 4. Simplify duplicated behavior

```sh
rg -n 'archive_read_next_header|read_prism_metadata_entry' src/core/modpack
```

Compare repeated call sequences with git diff --no-index on similar source files. Review validation, error handling and ownership differences before sharing logic.

Cover both paths with root and nested archives, missing or malformed metadata, unsafe paths and cancelled staging. Verify equivalent metadata and errors for shared cases and check for leftover staged files. Run the full suite and sanitizer build.

## 5. Prevent regressions

Keep the existing build, analysis and sanitizer jobs. Add regression cases to the relevant Meson suites for confirmed defects. Close each review when the targeted duplication or unused symbol is gone, intentional differences are documented, and the baseline has no new failures.
