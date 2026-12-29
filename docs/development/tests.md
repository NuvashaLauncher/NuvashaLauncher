# Writing and running tests

Test binaries are registered in `tests/meson.build` under `core_test_sources` (suite `core`) and `ui_test_sources` (suite `ui`). Each source produces a binary with the same base name, so test file names must be unique across subdirectories. Core and project tests link only against `libnuvasha_core` and `libnuvasha_util` (no GTK/libadwaita), enforcing link-time isolation, while UI and CLI tests also link against `libnuvasha_ui`, `libnuvasha_cli`, and `libnuvasha_resources`. All test libraries exclude `src/main.c`. Every test runs inside an isolated temp XDG environment via `tests/support/test-wrapper.sh`.

Subsystem tests follow the corresponding directories in `src/`. Repository-wide checks for translations, version metadata, and the desktop entry live in `tests/project/`. The runner, sanitizer suppressions, and shared headers live in `tests/support/`.

## Writing a test

Tests are ordinary C programs with a `main()`. Most are plain assert-and-print, some use GLib's GTest framework.

```c
#include "util/line-reader.h"

static void
test_reads_lines_until_eof (void)
{
  /* ... */
  g_assert_true (result.done);
  g_assert_cmpuint (result.lines->len, ==, 2);
  g_assert_cmpstr (g_ptr_array_index (result.lines, 0), ==, "first line");
}

int
main (int argc, char **argv)
{
  (void) argc;
  (void) argv;

  g_print ("# Line reader\n");
  test_reads_lines_until_eof ();
  return 0;
}
```

`tests/core/util/test-line-reader.c` is the full example. Tests that use GTest call `g_test_init()`, register cases with `g_test_add_func()` and end with `g_test_run()`; pass `--test-args="-p <pattern>"` to `meson test` to filter those subtests.

Guidelines:

- Test the public header API, not static helpers.
- Cover the failure path (`GError` domain/code, ownership after failure), not only success.
- Release everything you create; the sanitizer run will catch leaks.
- Do not touch the network or the real user data directory. The runner already isolates the environment.
- Name the binary after the area it covers: `test-download-transfer.c`, `test-instance-manager-create.c`.

## Shared helpers and fixtures

`tests/support/test-common.h` provides temporary directories, file reading, main-context draining and secret-store cleanup. Fixtures are grouped under `tests/fixtures/` by subsystem. `tests/meson.build` passes the root fixture path as `NUVASHALAUNCHER_TEST_FIXTURES`.

CI also runs a JVM smoke test with Java 11 or newer, a modpack export/import round trip, and an account persistence test with GNOME Keyring on a private D-Bus session. The Java and keyring tests can skip on local systems without those tools.

## Async tests

Run a main loop and quit it from the completion callback, as `tests/core/util/test-line-reader.c` does:

```c
result.loop = g_main_loop_new (NULL, FALSE);
reader = nuvashalauncher_line_reader_new (stream, TRUE, on_line, on_done, &result, on_result_free);
nuvashalauncher_line_reader_start (reader);
g_main_loop_run (result.loop);
```

Assert inside callbacks where possible; a failed assertion aborts the test binary and the runner reports it.

## The test wrapper

`meson test` runs binaries in parallel, and `tests/support/test-wrapper.sh` isolates each one:

- temporary `XDG_DATA_HOME`, `XDG_CACHE_HOME`, `XDG_CONFIG_HOME` and `XDG_RUNTIME_DIR`;
- `GSETTINGS_BACKEND=memory`, `NUVASHALAUNCHER_TEST_OFFLINE=1` (blocking non-loopback network requests), and an isolated test secret store;
- fast timers and stripped host display variables;
- a private headless display backend (`weston`, `gtk4-broadwayd` or `Xvfb`) for UI tests.

## Choose a suite

| Suite | What it exercises |
| --- | --- |
| Core and project tests | Parsers, filesystem and download logic, and repository checks. These link without GTK. |
| CLI tests | Headless command paths and process output. |
| UI tests | Widgets, templates, and application behavior with a display backend. |
| Integration tests | Behavior across subsystems and boundaries such as archive descriptors. |
| Flatpak runtime smoke test | An installed Flatpak’s CLI, locales, and sandboxed data paths. |

Most tests use isolated test storage for secrets. Tests that exercise the real Secret Service need a suitable session backend and can skip when it is unavailable. Display-backed tests can skip when there is no backend.

## Running

```sh
meson test -C build                                     # all tests (core, ui, validate)
meson test -C build --suite core                        # pure core tests only
meson test -C build test-downloads                      # single test binary
meson test -C build test-unit-json --test-args="-p /unit/json/int-range"
meson test -C build -v                                  # verbose output
meson test -C build --maxfail=1 --print-errorlogs       # stop on first failure
meson setup build-debug --buildtype=debug -Db_sanitize=address,undefined && meson test -C build-debug
meson setup build-analyze -Dstatic_analysis=true && meson compile -C build-analyze
```

`meson test -C build --list` prints the registered tests, and [Architecture](architecture.md#build-test-and-ci) documents the CI matrix.

## Checking a cleanup

Before removing a function, check GTK templates, signal registrations, macros and external callers. Use `git log -S 'symbol_name'` to find past uses. GCC’s static analyzer cannot establish that a public function is unused.

When merging two code paths, run the same cases through both before changing them. For archive imports, compare nested and root layouts, missing metadata, cancellation and leftover temporary files. Run the affected suite and the full tests afterward.
