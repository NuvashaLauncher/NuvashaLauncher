# Developer handbook

Start with [Contributing](../../CONTRIBUTING.md) to build and test the launcher. See [Architecture](architecture.md) for the repository map and launch flow.

| Guide | Covers |
| --- | --- |
| [Project structure](structure.md) | Place source files, headers, templates, and tests. |
| [Adding a feature](adding-features.md) | The end-to-end path from core API to UI, resources, tests and docs. |
| [Core modules](core-modules.md) | New `src/core/` modules, error domains, GObjects and async APIs. |
| [UI components](ui-components.md) | GTK 4 / libadwaita dialogs, widgets and template resources. |
| [Coding conventions](conventions.md) | Style, naming, ownership and memory management. |
| [Errors and async work](errors-async.md) | `GError` handling, task scopes and callback safety. |
| [Writing tests](tests.md) | Test binaries, the runner, fixtures and sanitizers. |

[Releasing](releasing.md) covers versioning, local packaging, and publication.
