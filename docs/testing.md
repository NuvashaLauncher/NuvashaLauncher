# Test a change

From a [local build](../CONTRIBUTING.md#build-and-run), run the test closest to the change. For example, to test world imports, run `meson test -C build test-archive-fd --print-errorlogs`.

| What changed | Command |
| --- | --- |
| Core logic or project checks | `meson test -C build --suite core --print-errorlogs` |
| GTK, CLI or integration behavior | `meson test -C build --suite ui --print-errorlogs` |
| Code shared across suites | `meson test -C build --print-errorlogs` |

Use `meson test -C build --list` to find a test by name. For folder changes, also try the file picker with a disposable instance. A core test can supply paths that the picker cannot select.

## Check instance cards

Run `meson test -C build test-window test-instance-operations --print-errorlogs`. Resize the launcher to its 800 × 600 minimum and check that the title stays visible and the grid shows two columns of cards. At both the minimum and the 1040 × 680 default size, check that one click or Enter opens the focused instance and that Play starts it directly. Check that the sidebar stays visible as you switch sections. Open the card menu with a right-click and with Shift+F10. Compare the options in Duplicate with those in the instance’s Settings.

Drag a card to reorder it. Reopen the launcher to check that the order was saved.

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
