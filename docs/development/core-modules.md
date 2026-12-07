# Core modules

Core code lives under `src/core/<subsystem>/` and must not include GTK or know about widgets. It talks to the outside world through GLib/GIO, libsoup, json-glib, libarchive and similar libraries.

## Header shape

```c
/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef NUVASHALAUNCHER_THING_H
#define NUVASHALAUNCHER_THING_H

#include <gio/gio.h>

G_BEGIN_DECLS

/* What the module does, what it owns and when it fails. */
gboolean nuvashalauncher_thing_do (const char *input, char **output, GError **error);

G_END_DECLS

#endif /* NUVASHALAUNCHER_THING_H */
```

The public header is the API reference: document ownership (`transfer full`, borrowed, nullable) and failure conditions in the comment above each function.

## Plain-function modules

Small helpers do not need a GObject. `src/core/util/json.h` declares readers that share one error domain:

```c
#define NUVASHALAUNCHER_JSON_ERROR (nuvashalauncher_json_error_quark ())
typedef enum {
  NUVASHALAUNCHER_JSON_ERROR_TYPE,
  NUVASHALAUNCHER_JSON_ERROR_MISSING
} NuvashaLauncherJsonError;

GQuark nuvashalauncher_json_error_quark (void);
```

The `.c` file returns a static quark:

```c
GQuark
nuvashalauncher_json_error_quark (void)
{
  return g_quark_from_static_string ("nuvashalauncher-json-error");
}
```

`src/core/util/json.c` shows the two error styles side by side: tolerant readers with fallbacks (`nuvashalauncher_json_string`) and strict readers that set `GError` for required API fields (`nuvashalauncher_json_require_string`).

## GObject modules

Use a final GObject when the module has state, signals or async operations. `src/core/util/settings.h` shows the header:

```c
#define NUVASHALAUNCHER_TYPE_SETTINGS (nuvashalauncher_settings_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherSettings, nuvashalauncher_settings,
                      NUVASHALAUNCHER, SETTINGS, GObject)
```

Conventions:

- The instance struct is `struct _NuvashaLauncherFoo` in the `.c` file unless siblings need it, in which case it goes in `foo-private.h`.
- `G_DEFINE_FINAL_TYPE (NuvashaLauncherFoo, nuvashalauncher_foo, G_TYPE_OBJECT)`.
- Override `dispose` for references and signal handlers, `finalize` for plain memory. Chain up to the parent class at the end.
- Properties and signals are registered in `class_init`; signal IDs live in a `static guint ..._signals[N_SIGNALS]` array.
- Constructors are `nuvashalauncher_foo_new()` and return a new reference.

## Async API shape

Public async APIs use the GLib pair convention:

```c
void nuvashalauncher_foo_async (NuvashaLauncherFoo *self,
                                GCancellable *cancellable,
                                GAsyncReadyCallback callback,
                                gpointer user_data);
NuvashaLauncherResult *nuvashalauncher_foo_finish (GAsyncResult *result, GError **error);
```

`src/core/accounts/minecraft-services.c` is a compact real example: it creates a `NuvashaLauncherTaskScope`, tags it, stores the operation in the task data, starts the I/O with the scope's cancellable, and returns the scope.

Completion callbacks call `nuvashalauncher_task_scope_return_error()` or `nuvashalauncher_task_scope_return_pointer()`. Never invoke the caller's callback synchronously from `_async()`; use the deferred return helpers when there is nothing to wait for. See [Errors and async work](errors-async.md) and `src/core/util/task.h`.

## Checklist

1. Add `foo.h` and `foo.c` in the right subsystem.
2. Give the error domain a unique quark and enum in the header.
3. Document ownership and failure in the header.
4. Add the user-facing mapping in `src/core/util/errors.c` if the module introduces a new domain or code.
5. Add a test under the matching subsystem in `tests/core/` using `tests/support/test-common.h` helpers.
6. Update [Architecture](../architecture.md) if the module layout changes.
