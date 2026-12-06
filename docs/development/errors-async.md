# Error handling and asynchronous operations

## Errors

Every subsystem that can fail owns a `GQuark` domain and an enum of codes, declared in its public header:

```c
#define NUVASHALAUNCHER_DOWNLOAD_ERROR (nuvashalauncher_download_error_quark ())
typedef enum {
  NUVASHALAUNCHER_DOWNLOAD_ERROR_NETWORK,  /* connection, DNS, socket, timeout */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_HTTP,     /* an HTTP status that is not success */
  NUVASHALAUNCHER_DOWNLOAD_ERROR_CHECKSUM  /* received bytes have the wrong hash */
} NuvashaLauncherDownloadError;
```

The `.c` file returns a static quark:

```c
return g_quark_from_static_string ("nuvashalauncher-download-error");
```

Rules:

- `GError **error` is the last parameter; check `error == NULL || *error == NULL` first.
- Set the error where the cause is known, with a diagnostic message that includes the status, path or library message.
- Return the natural failure value: `FALSE`, `NULL` or `0`.
- Never put tokens or credentials in an error. The launcher redacts launch secrets from logs; do not rely on that for new messages.
- Cancellation is a normal outcome: `G_IO_ERROR_CANCELLED` and the subsystem's `_CANCELLED` codes are recognised by `nuvashalauncher_error_is_cancelled()` in `src/core/util/errors.c`.

### User-facing summaries

Raw errors are diagnostics. The friendly sentence shown to users comes from `nuvashalauncher_error_message()` in `src/core/util/errors.c`, which maps domains and codes (network, invalid response, HTTP failure, rate limit, checksum, permissions, disk space, Java, loader, instance, launch, …).

When you add a domain or a code users can hit, add its mapping there too. Otherwise it falls through to “The operation failed. See Technical Details for more information.”

### Presentation

Use the helpers in `src/ui/widgets/ui-feedback.h` rather than showing raw `error->message`:

| Helper | Surface |
| --- | --- |
| `nuvashalauncher_ui_error_toast()` | Short-lived toast over a page or dialog. |
| `nuvashalauncher_ui_error_banner()` | Persistent banner. |
| `nuvashalauncher_ui_error_label()` | Inline label; the raw diagnostic stays in its tooltip. |
| `nuvashalauncher_ui_show_error()` | Alert dialog with Title + friendly summary. |

The toast, alert, and banner helpers ignore cancelled operations. Callers of the inline label helper handle cancellation themselves. The modpack dialog uses a status page with Back and a retry action when available. The Java release list uses a status page with Retry.

## Async operations

Public APIs follow GLib's pair convention:

```c
void nuvashalauncher_foo_async (NuvashaLauncherFoo *self,
                                GCancellable *cancellable,
                                GAsyncReadyCallback callback,
                                gpointer user_data);
FooResult *nuvashalauncher_foo_finish (GAsyncResult *result, GError **error);
```

`_async()` returns immediately and `_finish()` consumes the `GAsyncResult` exactly once.

### Task scopes and sequences

`src/core/util/task.h` documents the two ownership primitives:

- `NuvashaLauncherTaskScope` owns one operation: its cancellable, tracked GLib source IDs and lifecycle state. Hold a reference until you no longer need the operation.
- `NuvashaLauncherTaskSequence` runs a chain of async steps, each calling `nuvashalauncher_task_sequence_next()` from its completion callback.

`src/core/accounts/minecraft-services.c` shows the pattern:

```c
scope = nuvashalauncher_task_scope_new (NULL, cancellable, callback, user_data);
nuvashalauncher_task_scope_set_source_tag (scope, "nuvashalauncher_minecraft_services_send_async");
send = g_new0 (MinecraftSend, 1);
send->scope = nuvashalauncher_task_scope_ref (scope);
soup_session_send_and_read_async (..., nuvashalauncher_task_scope_get_cancellable (scope),
                                  minecraft_send_done, send);
return g_steal_pointer (&scope);
```

The completion callback finishes with:

```c
nuvashalauncher_task_scope_return_error (send->scope, g_steal_pointer (&error));
/* or */
nuvashalauncher_task_scope_return_pointer (send->scope, result, g_free);
```

### Rules that prevent use-after-free

- **Never assume the widget still exists.** Store state in scope-owned data, not in the dialog that started the work.
- **Do not call the callback synchronously.** When there is nothing to wait for, use `nuvashalauncher_task_scope_return_*_deferred()`, which completes from an idle.
- **Track timeouts and idle sources with the scope** (`nuvashalauncher_task_scope_track_source`) instead of keeping raw source IDs in widgets.
- **Tie the operation to its owner**: `nuvashalauncher_task_scope_follow_cancellable()` when the cancel button belongs to another object, `nuvashalauncher_task_scope_release_when_done()` when nobody waits for the result.
- **Connect signals with `g_signal_connect_object()`** so handlers disappear with their owner.
- **Cancel in `dispose`** and let the completion callback check `nuvashalauncher_error_is_cancelled()`.

`src/ui/widgets/loader-row.c` is a good example of a reusable object holding a cancellable and a task scope across reloads.
