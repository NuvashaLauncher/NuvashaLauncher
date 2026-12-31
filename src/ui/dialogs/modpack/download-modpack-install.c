/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "download-modpack-dialog-private.h"
#include "modpack/modpack.h"
#include "widgets/icons.h"

char *
modpack_install_unique_instance_name (NuvashaLauncherInstanceManager *manager,
                      const char                     *base_name)
{
  if (manager == NULL || base_name == NULL || *base_name == '\0')
    return g_strdup (base_name != NULL && *base_name != '\0' ? base_name : "modpack");

  GListStore *store = nuvashalauncher_instance_manager_get_instances (manager);
  guint n = store != NULL ? g_list_model_get_n_items (G_LIST_MODEL (store)) : 0;
  g_autoptr (GHashTable) existing =
    g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  for (guint i = 0; i < n; i++)
    {
      g_autoptr (NuvashaLauncherInstance) inst =
        g_list_model_get_item (G_LIST_MODEL (store), i);
      g_autofree char *inst_name = NULL;
      g_object_get (inst, "name", &inst_name, NULL);
      if (inst_name != NULL)
        g_hash_table_add (existing, g_steal_pointer (&inst_name));
    }

  if (!g_hash_table_contains (existing, base_name))
    return g_strdup (base_name);

  for (guint suffix = 2; suffix < 10000; suffix++)
    {
      g_autofree char *candidate = g_strdup_printf ("%s (%u)", base_name, suffix);
      if (!g_hash_table_contains (existing, candidate))
        return g_steal_pointer (&candidate);
    }

  return g_strdup (base_name);
}

void
modpack_install_on_icon_finished (GObject *source G_GNUC_UNUSED,
                                  GAsyncResult *result,
                                  gpointer user_data)
{
  ModpackInstallIconData *data = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *path = nuvashalauncher_icon_load_finish (result, &error);

  if (path != NULL && nuvashalauncher_modpack_icon_is_regular (path))
    nuvashalauncher_modpack_install_icon (data->manager, data->instance, path, NULL);

  g_clear_object (&data->manager);
  g_clear_object (&data->instance);
  if (data->scope != NULL)
    nuvashalauncher_task_scope_unref (data->scope);
  g_free (data);
}
