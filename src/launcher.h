/* Launches the chosen browser. Shell-splits the command, appends the URL, spawns. */
#ifndef LINKER_LAUNCHER_H
#define LINKER_LAUNCHER_H

#include <glib.h>
#include "browsers.h"

/* Shell-splits the effective command and extra_arguments, appends the URL, and
 * spawns asynchronously. Returns FALSE on failure. */
gboolean launcher_open_browser(const BrowserListItem *item, const gchar *url, GError **error);

/* Like launcher_open_browser, but prepends the browser's private-window argument.
 * Returns FALSE if the browser has no private-window argument configured. */
gboolean launcher_open_browser_private(const BrowserListItem *item, const gchar *url, GError **error);

#endif
