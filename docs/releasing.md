# Release Nuvasha Launcher

## Prepare a version

1. Set the two-part version in the root `meson.build`. Package scripts and the website read it from there.
2. Move the current draft in [NEWS](../NEWS) under a heading such as `Version 3.7 - 2026-12-31`. Use the actual release date and underline the heading with hyphens. Keep any remaining unreleased changes above it.
3. Put the most useful changes for players first in NEWS. Meson includes every single-line bullet from New features, Improvements and Bug fixes in AppStream. It skips the “Other changes” section. A release with no eligible bullets shows only its version and date. Use plain text or inline code with backticks. GitHub and the website keep the full notes.
4. Run the checks below from a [configured build](../CONTRIBUTING.md#build-and-run). Check the website’s latest release link and the version selector.

```sh
meson test -C build test-version-sync --print-errorlogs
meson test -C build --print-errorlogs
meson setup build-web -Dlauncher=false -Dtests=true -Dwebsite=true
meson compile -C build-web website
meson test -C build-web --suite website --print-errorlogs
```

## Verify packages

Run individual package workflows to build artifacts without publishing. For local instructions, see [Arch](../packaging/arch/README.md), [Debian](../packaging/debian/README.md), [Fedora](../packaging/rpm/README.md) and [Flatpak](../packaging/flatpak/README.md).

Test a clean install and an upgrade with a disposable instance. Start the installed app from the applications menu, disconnect from the network and press F1. Follow a link in Yelp. Running through `meson devenv` would test the source pages even if the package omitted the manual.

## Publish

Check that the GitHub Actions workflow named **Checks** passed on the commit you plan to tag. Pushing a tag matching the version, for example `v3.7`, starts the [release workflow](../.github/workflows/release.yml). A manual run without a test tag can also publish a release.

**A test tag still publishes a GitHub prerelease.** Set `test_tag` to a unique name starting with `ci-test-`. This skips Pages deployment. For a private local check, use the package build instructions above.

After publication, check the release notes, package downloads and SHA256SUMS. Verify the website and signed package repositories after Pages finishes deploying.
