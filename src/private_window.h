/* Detects or resolves a browser's private/incognito window argument. */
#ifndef LINKER_PRIVATE_WINDOW_H
#define LINKER_PRIVATE_WINDOW_H

#include <glib.h>

/* Returns a newly-allocated detected private-window flag for a browser,
 * based on executable basename and system label, or NULL if unknown. */
gchar *private_window_detect_argument(const gchar *executable_path, const gchar *system_label);

#endif
