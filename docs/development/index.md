# Developer handbook

Practical notes for working on Nuvasha Launcher: where code goes, how modules and UI components are shaped, and which conventions the existing source follows.

This handbook does not repeat the build, release or test-command instructions in [CONTRIBUTING.md](../../CONTRIBUTING.md), nor the full design description in [Architecture](../architecture.md). Read those first, then use these guides while writing code.

| Guide | Covers |
| --- | --- |
| [Project structure](structure.md) | Where every kind of file lives and how the source tree is organised. |
| [Adding a feature](adding-features.md) | The end-to-end path from core API to UI, resources, tests and docs. |
| [Core modules](core-modules.md) | New `src/core/` modules, error domains, GObjects and async APIs. |
| [UI components](ui-components.md) | GTK 4 / libadwaita dialogs, widgets and template resources. |
| [Coding conventions](conventions.md) | Style, naming, ownership and memory management. |
| [Errors and async work](errors-async.md) | `GError` handling, task scopes and callback safety. |
| [Writing tests](tests.md) | Test binaries, the runner, fixtures and sanitizers. |

The source is the authority. When this handbook and the code disagree, follow the code and update the handbook.
