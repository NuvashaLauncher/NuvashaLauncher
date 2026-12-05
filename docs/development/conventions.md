# Coding conventions and memory management

The source follows GNOME C style. `CONTRIBUTING.md` states the rules; this page shows how they look in practice.

## Style

- C17, two-space indentation, no tabs.
- Braces on their own line:
  ```c
  if (value != NULL)
    {
      use (value);
    }
  ```
- A function's return type and name each start a line:
  ```c
  static gboolean
  parse_thing (const char *text, GError **error)
  ```
- Pointer stars bind to the name: `char *name`, `GError **error`.
- Lines are kept readable; the project tolerates long string literals (`-Wno-overlength-strings`).
- Use `/* ... */` comments. Explain *why*, as the existing headers do, not what the next line does.
- Every source file starts with the copyright and `SPDX-License-Identifier: GPL-3.0-only`.

## Naming

- Types: `NuvashaLauncherFoo`.
- Functions: `nuvashalauncher_foo_action ()`.
- Constants and enum values: `NUVASHALAUNCHER_FOO_BAR`.
- Private headers: `foo-private.h`.
- The same file name must not exist twice under `src/`.

## Preconditions

Public functions check their arguments and return early:

```c
g_return_val_if_fail (NUVASHALAUNCHER_IS_FOO (self), NULL);
g_return_val_if_fail (error == NULL || *error == NULL, FALSE);
```

Use `g_return_val_if_fail` when a value is returned, `g_return_if_fail` otherwise. Preconditions are programmer errors, not user errors: they do not set `GError`.

## Ownership and automatic cleanup

Headers say who owns every returned value. Use GLib's cleanup macros instead of manual `goto` chains:

```c
g_autoptr (GError) error = NULL;
g_autofree char *name = g_strdup (text);
g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_free);
```

Other idioms used throughout the tree:

| Idiom | Use |
| --- | --- |
| `g_clear_object (&obj)` | Unref a GObject and reset it to NULL. |
| `g_clear_pointer (&ptr, free_func)` | Same for non-GObjects. |
| `g_steal_pointer (&ptr)` | Transfer ownership out while nulling the source. |
| `g_set_object (&field, value)` | Replace an owned GObject reference safely. |
| `g_new0 (Type, 1)` | Allocate zero-filled memory for structs. |
| `g_ptr_array_new_with_free_func` | Arrays that own their elements. |

A `g_autoptr` variable is released at scope exit. Do not keep a borrowed pointer to it after that; take a reference or steal it.

## GObject lifecycle

```c
static void
nuvashalauncher_foo_dispose (GObject *object)
{
  NuvashaLauncherFoo *self = NUVASHALAUNCHER_FOO (object);

  g_clear_object (&self->settings);
  g_clear_handle_id (&self->source_id, g_source_remove);

  if (self->template_child != NULL)
    gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_FOO);

  G_OBJECT_CLASS (nuvashalauncher_foo_parent_class)->dispose (object);
}
```

- `dispose` handles references and source IDs; `finalize` frees plain memory.
- Always chain up.
- Cancel outstanding operations in `dispose` (`g_cancellable_cancel`).

## Signals

Use `g_signal_connect_object (widget, "clicked", G_CALLBACK (handler), self, 0)` in UI code so the handler disconnects when `self` is destroyed. Plain `g_signal_connect` is for objects whose lifetime is already controlled.

## Dependencies

Do not add a runtime or build dependency for something GLib, GTK, libsoup, json-glib, libarchive or the existing tree already does. The packaging recipes must stay in sync with any new dependency.
