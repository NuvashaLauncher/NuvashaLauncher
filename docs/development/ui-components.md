# UI components

All UI code lives under `src/ui/` and uses GTK 4 with libadwaita. Widgets never contain launcher logic; they call core APIs and display the result.

## Areas

| Directory | Holds |
| --- | --- |
| `src/ui/window/` | Main window, actions, menus and window-level state. |
| `src/ui/pages/` | Pages inside the main window (instances, content, worlds, servers, logs, …). |
| `src/ui/dialogs/` | Modal dialogs and their workflows. |
| `src/ui/widgets/` | Reusable controls and helpers. |
| `src/ui/users/` | Account, skin and cape UI. |

## Template-based dialog

`src/ui/dialogs/offline-account-dialog.c` is the smallest complete example.

**Header** (`offline-account-dialog.h`): declare the final type and the public constructors.

```c
#define NUVASHALAUNCHER_TYPE_OFFLINE_ACCOUNT_DIALOG \
  (nuvashalauncher_offline_account_dialog_get_type ())

G_DECLARE_FINAL_TYPE (NuvashaLauncherOfflineAccountDialog,
                      nuvashalauncher_offline_account_dialog,
                      NUVASHALAUNCHER, OFFLINE_ACCOUNT_DIALOG, AdwDialog)
```

**C file**: keep template children in the instance struct.

```c
struct _NuvashaLauncherOfflineAccountDialog
{
  AdwDialog parent_instance;

  AdwEntryRow *name_row;
  GtkLabel *error_label;
  GtkButton *add_button;
  GtkButton *cancel_button;
  GtkBox *content;
  NuvashaLauncherAccounts *accounts;
};

G_DEFINE_FINAL_TYPE (NuvashaLauncherOfflineAccountDialog,
                     nuvashalauncher_offline_account_dialog, ADW_TYPE_DIALOG)
```

**`class_init`** loads the template and binds children by the `id` used in the `.ui` file:

```c
gtk_widget_class_set_template_from_resource (widget_class,
    "/io/github/nuvashalauncher/nuvashalauncher/ui/offline-account.ui");
gtk_widget_class_bind_template_child (widget_class,
    NuvashaLauncherOfflineAccountDialog, name_row);
```

**`init`** calls `gtk_widget_init_template (GTK_WIDGET (self))`, then configures rows, connects signals with `g_signal_connect_object()`, and sets the default widget.

**`dispose`** releases non-widget references and disposes the template before chaining up:

```c
g_clear_object (&self->accounts);
gtk_widget_dispose_template (GTK_WIDGET (self), NUVASHALAUNCHER_TYPE_OFFLINE_ACCOUNT_DIALOG);
G_OBJECT_CLASS (nuvashalauncher_offline_account_dialog_parent_class)->dispose (object);
```

**The `.ui` file** (`data/resources/ui/offline-account.ui`) starts with `<template class="NuvashaLauncherOfflineAccountDialog" parent="AdwDialog">` and gives every bound child an `id`.

**Register it** in `data/resources/nuvashalauncher.gresource.xml`:

```xml
<file>ui/offline-account.ui</file>
```

## Reusable controls

Not every component is a `GtkWidget`. `src/ui/widgets/loader-row.c` is a plain `GObject` that creates two `AdwComboRow`s and hands them to whichever preferences group wants them. Use this shape when a control is really a behaviour over existing Adwaita rows.

For a real widget, follow the same lifecycle as the dialog: `G_DECLARE_FINAL_TYPE` in the header, a template (or programmatic construction), `dispose` for owned references.

## Feedback helpers

Use the shared helpers instead of building error widgets by hand (`src/ui/widgets/ui-feedback.h`):

- `nuvashalauncher_ui_show_error()` for a modal alert.
- `nuvashalauncher_ui_error_toast()` for a transient failure.
- `nuvashalauncher_ui_error_label()` for an inline message; it keeps the raw diagnostic as a tooltip.
- `nuvashalauncher_ui_error_banner()` for a persistent banner.
- `nuvashalauncher_ui_cancel_dialog()` as the Cancel handler.
- `nuvashalauncher_dialog_add_content_margin_breakpoint()` for responsive dialog margins.

All user-visible strings go through `_()` from `i18n.h`. CSS classes come from Adwaita first (`suggested-action`, `error`, `flat`); custom styles belong in `data/resources/nuvashalauncher.css`.

## Adding a UI file

1. Write `data/resources/ui/name.ui` with a `<template>` root.
2. Add it to `data/resources/nuvashalauncher.gresource.xml`.
3. Add it to `po/POTFILES.in` if it contains `translatable="yes"`.
4. Reference it by its full GResource path in `class_init`.
5. Test it with `meson test -C build test-ui-templates`.
