#pragma once

#include "launcher/launcher.h"

typedef struct
{
  GMainLoop *loop;
  guint watchdog;
  gboolean timed_out;

  NuvashaLauncher *launcher;
  NuvashaLauncherLaunchState wanted;
  NuvashaLauncherLaunchState state;
  const char *line;
  char *detail;
  guint changes;
} Watch;

static gboolean
watchdog_fired (gpointer user_data)
{
  Watch *watch = user_data;

  watch->timed_out = TRUE;
  g_main_loop_quit (watch->loop);

  return G_SOURCE_REMOVE;
}
