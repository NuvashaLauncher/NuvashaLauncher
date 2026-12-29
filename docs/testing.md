# Test a change

Start with a [local build](../CONTRIBUTING.md#build-and-run). Run the smallest test that exercises the change, then the relevant suite. For changes shared by several features, run everything.

```sh
meson test -C build --list
meson test -C build test-archive-fd --print-errorlogs
meson test -C build --suite core --print-errorlogs
meson test -C build --suite ui --print-errorlogs
meson test -C build --print-errorlogs
```

The core suite includes project checks and links without GTK. The UI suite also contains CLI and integration tests. For example, world import runs in the UI suite as `test-archive-fd`.

## Reproduce a failure

Read `build/meson-logs/testlog.txt`. Run the failing test again with `-v` to see its output. Use Meson so that `tests/support/test-wrapper.sh` sets up a temporary home and XDG directories and starts a headless display where needed.

Check the reason for a skip. A Java discovery test needs an installed runtime. Account persistence tests may need a working keyring and a private D-Bus session.

## Add a case

Extend the existing test for the behavior. For a bug fix, first reproduce the failure and then verify the corrected result. For a failed file operation, also check that existing data survived and that temporary files were removed.

Use `tests/support/test-common.h` for temporary files and `test-http-server.h` for local responses. Resolve fixtures under `NUVASHALAUNCHER_TEST_FIXTURES`. For asynchronous results, see `tests/support/test-async-run.h`.

Register a new binary in `tests/meson.build` only when it needs its own setup. Choose a unique filename because Meson uses the basename as the test name.

## Check memory and error paths

For changes to ownership, callbacks or cleanup, run the memory checks. For changes to control flow, run the GCC analyzer.

```sh
meson setup build-debug --buildtype=debug -Db_sanitize=address,undefined
meson test -C build-debug --print-errorlogs
meson setup build-analyze -Dstatic_analysis=true -Dwebsite=true
meson compile -C build-analyze
```

Before removing a helper, check template callbacks, signals and macros. Use `git log -S 'symbol_name'` to find earlier callers.
