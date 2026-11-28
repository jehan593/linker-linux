#include "private_window.h"
#include <string.h>

typedef struct {
    const gchar *argument;
    const gchar *const *terms;
} Rule;

static const gchar *const FIREFOX_TERMS[] = {"firefox", "mullvad", "tor", "librewolf", "waterfox", NULL};
static const gchar *const EDGE_TERMS[] = {"msedge", "microsoft-edge", "edge", NULL};
static const gchar *const OPERA_TERMS[] = {"opera", NULL};
static const gchar *const CHROMIUM_TERMS[] = {"brave", "chrome", "chromium", "vivaldi", "google-chrome", NULL};

static const Rule RULES[] = {
    {"-private-window", FIREFOX_TERMS},
    {"--inprivate", EDGE_TERMS},
    {"--private", OPERA_TERMS},
    {"--incognito", CHROMIUM_TERMS},
};

static gboolean matches_any(const gchar *value, const gchar *const *terms) {
    if (!value || !*value) return FALSE;
    for (gint i = 0; terms[i]; i++) {
        if (strstr(value, terms[i])) return TRUE;
    }
    return FALSE;
}

static gchar *lower_ascii(const gchar *value) {
    if (!value) return g_strdup("");
    gchar *lower = g_ascii_strdown(value, -1);
    return lower;
}

gchar *private_window_detect_argument(const gchar *executable_path, const gchar *system_label) {
    gchar *name = NULL;
    if (executable_path && *executable_path) {
        gchar *trimmed = g_strdup(executable_path);
        g_strstrip(trimmed);
        /* strip surrounding quotes if present */
        gsize len = strlen(trimmed);
        if (len >= 2 && trimmed[0] == '"' && trimmed[len - 1] == '"') {
            trimmed[len - 1] = '\0';
            name = g_path_get_basename(trimmed + 1);
        } else {
            name = g_path_get_basename(trimmed);
        }
        g_free(trimmed);
    }
    if (!name || !*name) {
        g_free(name);
        name = g_strdup(system_label ? system_label : "");
    }

    gchar *name_lower = lower_ascii(name);
    gchar *label_lower = lower_ascii(system_label);
    g_free(name);

    const gchar *found = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(RULES); i++) {
        if (matches_any(name_lower, RULES[i].terms) || matches_any(label_lower, RULES[i].terms)) {
            found = RULES[i].argument;
            break;
        }
    }
    g_free(name_lower);
    g_free(label_lower);
    return found ? g_strdup(found) : NULL;
}
