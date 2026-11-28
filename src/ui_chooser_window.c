#include "ui_chooser_window.h"
#include "ui_main_window.h"
#include "ui_widgets.h"
#include "browsers.h"
#include "launcher.h"
#include "icon_resolve.h"
#include "toast.h"
#include "util.h"
#include "window_geometry.h"

/* The URL box always shows exactly this many rows, scrolling past it. */
#define URL_TEXTVIEW_ROWS 5

/* The browser list shows this many rows without scrolling. */
#define BROWSER_ROWS_VISIBLE 5
#define CHOOSER_ROW_SPACING 8
#define CHOOSER_ROW_HEIGHT 52

/* Locks the URL scroller to a fixed pixel height for `rows` lines of rendered text.
 * Must run after realize: that's the first point the font is resolved. */
static void fixate_textview_rows(GtkTextView *view, GtkWidget *scroller, gint rows) {
    PangoFontDescription *font = NULL;
    gtk_style_context_get(gtk_widget_get_style_context(GTK_WIDGET(view)),
                          gtk_widget_get_state_flags(GTK_WIDGET(view)),
                          "font", &font, NULL);
    if (!font) return;

    PangoLayout *layout = pango_layout_new(gtk_widget_get_pango_context(GTK_WIDGET(view)));
    pango_layout_set_font_description(layout, font);
    pango_layout_set_text(layout, "Ag", -1);
    gint line_height = 0;
    pango_layout_get_pixel_size(layout, NULL, &line_height);
    g_object_unref(layout);
    pango_font_description_free(font);
    if (line_height <= 0) return;

    /* +4 covers the outlined 1px borders on both the scroller and the textview. */
    gint vinset = gtk_text_view_get_top_margin(view) + gtk_text_view_get_bottom_margin(view) + 4;
    gtk_widget_set_size_request(scroller, -1, line_height * rows + vinset);
}

static void on_url_textview_realized(GtkWidget *widget, gpointer user_data) {
    fixate_textview_rows(GTK_TEXT_VIEW(widget), GTK_WIDGET(user_data), URL_TEXTVIEW_ROWS);
}

static gchar *current_url_text(GtkWidget *window) {
    GtkWidget *url_textview = g_object_get_data(G_OBJECT(window), "url-textview");
    gchar *url = ui_textview_get_text(GTK_TEXT_VIEW(url_textview));
    g_strstrip(url);
    return url;
}

static void update_host_label(GtkWidget *window) {
    GtkWidget *host_label = g_object_get_data(G_OBJECT(window), "host-label");
    gchar *url = current_url_text(window);
    gchar *host = linker_url_to_host(url);
    gtk_label_set_text(GTK_LABEL(host_label), (host && *host) ? host : "Open link");
    g_free(host);
    g_free(url);
}

static GtkWidget *build_browser_row(GtkWidget *window, const BrowserListItem *item);
static gboolean fix_scroller_height_idle(gpointer user_data);
static void reload_browsers(GtkWidget *window);

static void update_save_icon(GtkWidget *window) {
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    GtkWidget *save_btn = g_object_get_data(G_OBJECT(window), "save-btn");
    gchar *url = current_url_text(window);
    gboolean saved = *url && linker_data_find_saved_link_by_url(state->data, url) != NULL;
    GtkWidget *image = gtk_image_new_from_icon_name(saved ? "starred-symbolic" : "non-starred-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_button_set_image(GTK_BUTTON(save_btn), image);
    gtk_widget_set_tooltip_text(save_btn, saved ? "Delete saved link" : "Save link");
    atk_object_set_name(gtk_widget_get_accessible(save_btn), saved ? "Delete saved link" : "Save link");
    g_free(url);
}

static void on_url_buffer_changed(GtkTextBuffer *buffer, gpointer user_data) {
    (void) buffer;
    GtkWidget *window = GTK_WIDGET(user_data);
    update_host_label(window);
    update_save_icon(window);
}

static void on_copy_clicked(GtkButton *btn, gpointer user_data) {
    (void) btn;
    GtkWidget *window = GTK_WIDGET(user_data);
    GtkWidget *toast_host = g_object_get_data(G_OBJECT(window), "toast-host");
    gchar *url = current_url_text(window);
    gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), url, -1);
    toast_host_show(toast_host, "Copied to clipboard");
    g_free(url);
}

static void on_save_clicked(GtkButton *btn, gpointer user_data) {
    (void) btn;
    GtkWidget *window = GTK_WIDGET(user_data);
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    GtkWidget *toast_host = g_object_get_data(G_OBJECT(window), "toast-host");
    gchar *url = current_url_text(window);
    if (*url) {
        SavedLinkEntity *existing = linker_data_find_saved_link_by_url(state->data, url);
        if (existing) {
            if (!ui_confirm_delete(GTK_WINDOW(window), "Delete saved link?",
                                   "This removes the link from your saved links.")) {
                g_free(url);
                return;
            }
            /* saved_links is a free-func array, so removal already frees the entity */
            g_ptr_array_remove(state->data->saved_links, existing);
            toast_host_show(toast_host, "Removed from saved links");
        } else {
            SavedLinkEntity *entity = saved_link_entity_new(state->data->next_saved_link_id++, url, linker_now_millis());
            g_ptr_array_add(state->data->saved_links, entity);
            toast_host_show(toast_host, "Saved");
        }
        app_state_save(state, toast_host);
        update_save_icon(window);
    }
    g_free(url);
}

static gboolean fix_scroller_height_idle(gpointer user_data) {
    GtkWidget *window = GTK_WIDGET(user_data);
    if (!GTK_IS_WINDOW(window)) return G_SOURCE_REMOVE;

    GtkWidget *browsers_box = g_object_get_data(G_OBJECT(window), "browsers-box");
    GtkWidget *list_scroller = g_object_get_data(G_OBJECT(window), "list-scroller");
    GPtrArray *visible = g_object_get_data(G_OBJECT(window), "browsers-list");
    if (!browsers_box || !list_scroller || !visible || visible->len == 0) return G_SOURCE_REMOVE;

    guint n = MIN(visible->len, BROWSER_ROWS_VISIBLE);
    gint total = 0;
    guint i = 0;
    GList *children = gtk_container_get_children(GTK_CONTAINER(browsers_box));
    for (GList *l = children; l && i < n; l = l->next, i++) {
        GtkWidget *row = GTK_WIDGET(l->data);
        gint h = gtk_widget_get_allocated_height(row);
        if (h <= 1) {
            gint min_h = 0, nat_h = 0;
            gtk_widget_get_preferred_height(row, &min_h, &nat_h);
            h = MAX(min_h, nat_h);
        }
        total += h;
    }
    g_list_free(children);

    if (i > 0) {
        gint gaps = ((gint) i - 1) * CHOOSER_ROW_SPACING;
        gint height = total + gaps + 4; /* browsers_box margins 2+2 */
        gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(list_scroller), height);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(list_scroller), height);
    }
    return G_SOURCE_REMOVE;
}

static void reload_browsers(GtkWidget *window) {
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    GtkWidget *browsers_box = g_object_get_data(G_OBJECT(window), "browsers-box");
    GtkWidget *empty_label = g_object_get_data(G_OBJECT(window), "empty-label");
    GtkWidget *list_scroller = g_object_get_data(G_OBJECT(window), "list-scroller");

    GList *children = gtk_container_get_children(GTK_CONTAINER(browsers_box));
    for (GList *l = children; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    GPtrArray *visible = browsers_get_visible_list(state->data);
    app_state_save(state, NULL);
    g_object_set_data_full(G_OBJECT(window), "browsers-list", visible, (GDestroyNotify) browsers_free_list);

    GtkWidget *first_row = NULL;
    if (visible->len == 0) {
        gtk_widget_show(empty_label);
        gtk_widget_hide(list_scroller);
    } else {
        gtk_widget_hide(empty_label);
        gtk_widget_show(list_scroller);
        for (guint i = 0; i < visible->len; i++) {
            BrowserListItem *item = g_ptr_array_index(visible, i);
            GtkWidget *row = build_browser_row(window, item);
            if (!first_row) first_row = row;
            gtk_box_pack_start(GTK_BOX(browsers_box), row, FALSE, FALSE, 0);
        }
    }
    g_object_set_data(G_OBJECT(window), "first-row", first_row);
    gtk_widget_show_all(browsers_box);
    gtk_widget_set_visible(empty_label, visible->len == 0);
    gtk_widget_set_visible(list_scroller, visible->len != 0);

    if (visible->len > 0) {
        guint n = MIN(visible->len, BROWSER_ROWS_VISIBLE);
        gint total = 0;
        GList *row_children = gtk_container_get_children(GTK_CONTAINER(browsers_box));
        guint i = 0;
        for (GList *l = row_children; l && i < n; l = l->next, i++) {
            gint min_h = 0, nat_h = 0;
            gtk_widget_get_preferred_height(GTK_WIDGET(l->data), &min_h, &nat_h);
            total += MAX(min_h, nat_h);
        }
        g_list_free(row_children);
        if (i > 0) {
            gint gaps = ((gint) i - 1) * CHOOSER_ROW_SPACING;
            gint height = total + gaps + 4;
            gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(list_scroller), height);
            gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(list_scroller), height);
        }
        g_idle_add(fix_scroller_height_idle, window);
    }
}

static void on_browser_row_click(GtkButton *btn, gpointer user_data) {
    GtkWidget *window = GTK_WIDGET(user_data);

    /* Nested private button sits inside the row button; ignore row activation when
     * the click actually targeted the private button. */
    GtkWidget *private_btn = g_object_get_data(G_OBJECT(btn), "private-button");
    if (private_btn) {
        GdkEvent *ev = gtk_get_current_event();
        if (ev) {
            GtkWidget *ew = gtk_get_event_widget(ev);
            gdk_event_free(ev);
            if (ew && (ew == private_btn || gtk_widget_is_ancestor(ew, private_btn))) return;
        }
    }

    BrowserListItem *item = g_object_get_data(G_OBJECT(btn), "browser-item");
    GtkWidget *toast_host = g_object_get_data(G_OBJECT(window), "toast-host");
    gchar *url = current_url_text(window);

    GError *error = NULL;
    if (!launcher_open_browser(item, url, &error)) {
        g_warning("could not open browser: %s", error ? error->message : "unknown error");
        toast_host_show(toast_host, "Couldn't open that link");
        g_clear_error(&error);
        g_free(url);
        return;
    }
    g_free(url);
    gtk_widget_destroy(window);
}

static void open_private_browser(GtkWidget *window, BrowserListItem *item) {
    GtkWidget *toast_host = g_object_get_data(G_OBJECT(window), "toast-host");
    gchar *url = current_url_text(window);

    GError *error = NULL;
    if (!launcher_open_browser_private(item, url, &error)) {
        g_warning("could not open browser in private window: %s", error ? error->message : "unknown error");
        toast_host_show(toast_host, "Couldn't open that link");
        g_clear_error(&error);
        g_free(url);
        return;
    }
    g_free(url);
    gtk_widget_destroy(window);
}

static gboolean on_private_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    if (event->button != GDK_BUTTON_PRIMARY) return FALSE;
    GtkWidget *window = GTK_WIDGET(user_data);
    BrowserListItem *item = g_object_get_data(G_OBJECT(widget), "browser-item");
    open_private_browser(window, item);
    return TRUE;
}

static gboolean on_row_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    if (event->button != GDK_BUTTON_PRIMARY) return FALSE;
    GtkWidget *window = GTK_WIDGET(user_data);
    GtkWidget *private_btn = g_object_get_data(G_OBJECT(widget), "private-button");
    if (!private_btn || !gtk_widget_get_visible(private_btn)) return FALSE;

    GtkWidget *event_widget = gtk_get_event_widget((GdkEvent *) event);
    if (!event_widget) return FALSE;
    gint bx = 0, by = 0;
    if (!gtk_widget_translate_coordinates(event_widget, private_btn,
                                          (gint) event->x, (gint) event->y, &bx, &by))
        return FALSE;
    if (bx >= 0 && by >= 0 &&
        bx < gtk_widget_get_allocated_width(private_btn) &&
        by < gtk_widget_get_allocated_height(private_btn)) {
        BrowserListItem *item = g_object_get_data(G_OBJECT(private_btn), "browser-item");
        open_private_browser(window, item);
        return TRUE;
    }
    return FALSE;
}

static void on_manage_window_destroy(GtkWidget *manage_window, gpointer user_data) {
    GtkWidget *window = GTK_WIDGET(user_data);
    g_object_set_data(G_OBJECT(window), "manage-window", NULL);
    if (!GTK_IS_WINDOW(window)) return;
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    app_state_reload(state);
    reload_browsers(window);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_present(GTK_WINDOW(window));
    (void) manage_window;
}

static gboolean on_manage_window_focus_in(GtkWidget *manage_window, GdkEventFocus *event, gpointer user_data) {
    (void) manage_window;
    (void) event;
    GtkWidget *window = GTK_WIDGET(user_data);
    if (!GTK_IS_WINDOW(window)) return FALSE;
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    app_state_reload(state);
    reload_browsers(window);
    return FALSE;
}

static void on_manage_clicked(GtkButton *btn, gpointer user_data) {
    (void) btn;
    GtkWidget *window = GTK_WIDGET(user_data);
    AppState *state = g_object_get_data(G_OBJECT(window), "state");
    GtkApplication *app = g_object_get_data(G_OBJECT(window), "app");

    GtkWidget *existing = g_object_get_data(G_OBJECT(window), "manage-window");
    if (existing && GTK_IS_WINDOW(existing)) {
        gtk_window_present(GTK_WINDOW(existing));
        return;
    }

    /* Let manage window sit in front of chooser; chooser stays open. */
    gtk_window_set_keep_above(GTK_WINDOW(window), FALSE);
    GtkWidget *main_window = ui_main_window_show(app, state);
    g_object_set_data(G_OBJECT(window), "manage-window", main_window);
    g_signal_connect(main_window, "destroy", G_CALLBACK(on_manage_window_destroy), window);
    g_signal_connect(main_window, "focus-in-event", G_CALLBACK(on_manage_window_focus_in), window);
    /* After presenting the manage window, explicitly raise it above chooser. */
    gtk_window_present(GTK_WINDOW(main_window));
}

static void on_cancel_clicked(GtkButton *btn, gpointer user_data) {
    (void) btn;
    gtk_widget_destroy(GTK_WIDGET(user_data));
}

static gboolean on_window_key_press(GtkWidget *widget, GdkEventKey *event, gpointer user_data) {
    (void) widget;
    GtkWidget *window = GTK_WIDGET(user_data);

    if (event->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(window);
        return TRUE;
    }

    GtkWidget *focused = gtk_window_get_focus(GTK_WINDOW(window));
    GtkWidget *first_row = g_object_get_data(G_OBJECT(window), "first-row");
    GtkWidget *url_textview = g_object_get_data(G_OBJECT(window), "url-textview");

    /* When the window opens, nothing is focused until the user explicitly uses the keyboard.
     * If nothing is focused yet:
     * - Tab or Down arrow moves focus directly to the first browser row.
     * - Shift+Tab or Up arrow moves focus to the URL textview.
     * - Return / Enter activates the first browser row. */
    if (!focused) {
        if (event->keyval == GDK_KEY_Tab || event->keyval == GDK_KEY_KP_Tab ||
            event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down) {
            if (event->state & GDK_SHIFT_MASK) {
                if (url_textview) gtk_window_set_focus(GTK_WINDOW(window), url_textview);
            } else if (first_row) {
                gtk_window_set_focus(GTK_WINDOW(window), first_row);
            }
            return TRUE;
        }
        if (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up) {
            if (url_textview) gtk_window_set_focus(GTK_WINDOW(window), url_textview);
            return TRUE;
        }
        if ((event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) &&
            !(event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_MOD1_MASK))) {
            if (first_row) {
                gtk_button_clicked(GTK_BUTTON(first_row));
                return TRUE;
            }
        }
        return FALSE;
    }

    /* Keyboard navigation for browser rows and their private buttons. */
    if (focused && g_object_get_data(G_OBJECT(focused), "browser-item")) {
        GtkWidget *row_button = g_object_get_data(G_OBJECT(focused), "row-button");
        gboolean on_private = row_button != NULL;
        GtkWidget *row = on_private ? row_button : focused;
        GtkWidget *private_btn = g_object_get_data(G_OBJECT(row), "private-button");

        /* Enter/Space on focused private control activates it. */
        if (on_private && (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter ||
                           event->keyval == GDK_KEY_space || event->keyval == GDK_KEY_KP_Space)) {
            BrowserListItem *item = g_object_get_data(G_OBJECT(focused), "browser-item");
            open_private_browser(window, item);
            return TRUE;
        }

        GtkWidget *browsers_box = g_object_get_data(G_OBJECT(window), "browsers-box");
        if (browsers_box) {
            GList *children = gtk_container_get_children(GTK_CONTAINER(browsers_box));
            gint idx = g_list_index(children, row);
            if (idx >= 0) {
                gboolean is_tab = (event->keyval == GDK_KEY_Tab || event->keyval == GDK_KEY_KP_Tab ||
                                   event->keyval == GDK_KEY_ISO_Left_Tab);
                gboolean shift = (event->state & GDK_SHIFT_MASK) != 0;

                if (is_tab && !shift && !on_private && private_btn) {
                    gtk_window_set_focus(GTK_WINDOW(window), private_btn);
                    g_list_free(children);
                    return TRUE;
                }
                if (is_tab && !shift && on_private) {
                    GList *next = g_list_nth(children, idx + 1);
                    if (next) gtk_window_set_focus(GTK_WINDOW(window), GTK_WIDGET(next->data));
                    else gtk_window_set_focus(GTK_WINDOW(window), NULL); /* let GTK move to bottom controls */
                    g_list_free(children);
                    return next != NULL;
                }
                if (is_tab && shift && on_private) {
                    gtk_window_set_focus(GTK_WINDOW(window), row);
                    g_list_free(children);
                    return TRUE;
                }
                if (is_tab && shift && !on_private) {
                    if (idx > 0) {
                        GList *prev = g_list_nth(children, idx - 1);
                        GtkWidget *prev_row = GTK_WIDGET(prev->data);
                        GtkWidget *prev_private = g_object_get_data(G_OBJECT(prev_row), "private-button");
                        gtk_window_set_focus(GTK_WINDOW(window), prev_private ? prev_private : prev_row);
                        g_list_free(children);
                        return TRUE;
                    }
                    g_list_free(children);
                    return FALSE; /* allow focus to move to URL/previous controls */
                }

                if (event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down) {
                    GList *next = g_list_nth(children, idx + 1);
                    if (next) {
                        GtkWidget *next_row = GTK_WIDGET(next->data);
                        GtkWidget *next_private = g_object_get_data(G_OBJECT(next_row), "private-button");
                        gtk_window_set_focus(GTK_WINDOW(window),
                                             (on_private && next_private) ? next_private : next_row);
                    }
                    g_list_free(children);
                    return TRUE;
                } else if (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up) {
                    if (idx > 0) {
                        GList *prev = g_list_nth(children, idx - 1);
                        GtkWidget *prev_row = GTK_WIDGET(prev->data);
                        GtkWidget *prev_private = g_object_get_data(G_OBJECT(prev_row), "private-button");
                        gtk_window_set_focus(GTK_WINDOW(window),
                                             (on_private && prev_private) ? prev_private : prev_row);
                    } else if (url_textview) {
                        gtk_window_set_focus(GTK_WINDOW(window), url_textview);
                    }
                    g_list_free(children);
                    return TRUE;
                }
            }
            g_list_free(children);
        }
    }

    return FALSE;
}

static GtkWidget *build_browser_row(GtkWidget *window, const BrowserListItem *item) {
    GtkWidget *event_box = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(event_box), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(event_box), "flat");
    gtk_style_context_add_class(gtk_widget_get_style_context(event_box), "chooser-row");
    gtk_widget_set_size_request(event_box, -1, CHOOSER_ROW_HEIGHT);
    atk_object_set_name(gtk_widget_get_accessible(event_box), item->display_label);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(row, 12);
    gtk_widget_set_margin_end(row, 12);
    gtk_widget_set_margin_top(row, 8);
    gtk_widget_set_margin_bottom(row, 8);
    gtk_widget_set_valign(row, GTK_ALIGN_CENTER);

    GdkPixbuf *pixbuf = icon_resolve_browser_icon(browser_list_item_icon_field(item), 28);
    GtkWidget *icon_img = gtk_image_new_from_pixbuf(pixbuf);
    g_object_unref(pixbuf);

    GtkWidget *label = gtk_label_new(item->display_label);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);

    gtk_box_pack_start(GTK_BOX(row), icon_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), label, TRUE, TRUE, 0);

    GtkWidget *private_btn = NULL;
    if (item->private_window_argument && *item->private_window_argument) {
        /* Use EventBox, not GtkButton: nesting GtkButton inside the row GtkButton
         * breaks mouse click delivery on GTK3. Keyboard activation is handled in
         * on_window_key_press. */
        /* EventBox nested inside row GtkButton; catch button-press before row activates. */
        private_btn = gtk_event_box_new();
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(private_btn), FALSE);
        gtk_event_box_set_above_child(GTK_EVENT_BOX(private_btn), TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(private_btn), "icon-button");
        gtk_style_context_add_class(gtk_widget_get_style_context(private_btn), "icon-button-small");
        gtk_widget_set_tooltip_text(private_btn, "Open in a private window");
        atk_object_set_name(gtk_widget_get_accessible(private_btn), "Open in a private window");
        gtk_widget_set_valign(private_btn, GTK_ALIGN_CENTER);
        gtk_widget_set_halign(private_btn, GTK_ALIGN_CENTER);
        gtk_widget_set_can_focus(private_btn, TRUE);
        gtk_widget_add_events(private_btn, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
        GtkWidget *private_img = gtk_image_new_from_icon_name("view-private-symbolic", GTK_ICON_SIZE_MENU);
        gtk_container_add(GTK_CONTAINER(private_btn), private_img);
        g_object_set_data(G_OBJECT(private_btn), "browser-item", (gpointer) item);
        g_object_set_data(G_OBJECT(private_btn), "row-button", event_box);
        g_signal_connect(private_btn, "button-press-event", G_CALLBACK(on_private_button_press), window);
        gtk_box_pack_start(GTK_BOX(row), private_btn, FALSE, FALSE, 0);
    }

    gtk_container_add(GTK_CONTAINER(event_box), row);

    g_object_set_data(G_OBJECT(event_box), "browser-item", (gpointer) item);
    g_object_set_data(G_OBJECT(event_box), "private-button", private_btn);
    g_signal_connect(event_box, "button-press-event", G_CALLBACK(on_row_button_press), window);
    g_signal_connect(event_box, "clicked", G_CALLBACK(on_browser_row_click), window);

    return event_box;
}

GtkWidget *ui_chooser_window_new(GtkApplication *app, AppState *state, const gchar *url) {
    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Linker");
    gtk_widget_set_size_request(window, 380, -1);
    gtk_window_set_default_size(GTK_WINDOW(window), 440, -1);
    window_geometry_apply(GTK_WINDOW(window), "chooser");
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_DIALOG);
    if (state->icon_256_path && g_file_test(state->icon_256_path, G_FILE_TEST_EXISTS)) {
        gtk_window_set_icon_from_file(GTK_WINDOW(window), state->icon_256_path, NULL);
    }

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(root), "content-pad-16");
    gtk_container_add(GTK_CONTAINER(window), root);

    /* domain header row */
    GtkWidget *header_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *globe_icon = gtk_image_new_from_icon_name("web-browser-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_style_context_add_class(gtk_widget_get_style_context(globe_icon), "icon-tint-primary");
    GtkWidget *host_label = gtk_label_new("Open link");
    gtk_style_context_add_class(gtk_widget_get_style_context(host_label), "linker-title");
    gtk_label_set_ellipsize(GTK_LABEL(host_label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(host_label), 0.0);
    gtk_widget_set_hexpand(host_label, TRUE);

    GtkWidget *copy_btn = ui_icon_button_new("edit-copy-symbolic", "Copy link", FALSE);
    GtkWidget *save_btn = ui_icon_button_new("non-starred-symbolic", "Save link", FALSE);

    gtk_box_pack_start(GTK_BOX(header_row), globe_icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header_row), host_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(header_row), copy_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header_row), save_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), header_row, FALSE, FALSE, 0);

    /* editable URL box: fixed at URL_TEXTVIEW_ROWS once realized; longer content
     * scrolls inside that fixed height instead of growing the window. */
    GtkWidget *url_textview_widget = NULL;
    GtkWidget *url_scroller = ui_outlined_textview_new(&url_textview_widget);
    atk_object_set_name(gtk_widget_get_accessible(url_textview_widget), "Link");
    gtk_box_pack_start(GTK_BOX(root), url_scroller, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(root), ui_hairline_new(), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), ui_label_label_new("Open with"), FALSE, FALSE, 0);

    /* browser list area */
    GtkWidget *list_area = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(list_area, -1, 120);
    gtk_widget_set_vexpand(list_area, TRUE);

    GtkWidget *empty_label = ui_body_small_label_new(
        "No browsers enabled.\nChoose one in Manage browsers.");
    gtk_label_set_line_wrap(GTK_LABEL(empty_label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(empty_label), 46);
    gtk_label_set_justify(GTK_LABEL(empty_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(empty_label, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(empty_label, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(empty_label, TRUE);

    GtkWidget *list_scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(list_scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(list_scroller), TRUE);
    GtkWidget *browsers_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, CHOOSER_ROW_SPACING);
    gtk_widget_set_margin_start(browsers_box, 2);
    gtk_widget_set_margin_end(browsers_box, 10); /* space before scrollbar */
    gtk_widget_set_margin_top(browsers_box, 2);
    gtk_widget_set_margin_bottom(browsers_box, 2);
    gtk_container_add(GTK_CONTAINER(list_scroller), browsers_box);
    g_object_set_data(G_OBJECT(window), "browsers-box", browsers_box);
    g_object_set_data(G_OBJECT(window), "empty-label", empty_label);
    g_object_set_data(G_OBJECT(window), "list-scroller", list_scroller);

    gtk_box_pack_start(GTK_BOX(list_area), empty_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(list_area), list_scroller, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), list_area, TRUE, TRUE, 0);

    /* toast host: a fixed-height row here (not an overlay), unlike MainWindow */
    GtkWidget *toast_host = toast_host_new();
    gtk_widget_set_size_request(toast_host, -1, 34);
    gtk_box_pack_start(GTK_BOX(root), toast_host, FALSE, FALSE, 0);

    /* bottom row: Manage browsers left, Cancel right */
    GtkWidget *bottom_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *manage_btn = ui_text_button_new("Manage browsers", "text-button-neutral");
    GtkWidget *cancel_btn = ui_text_button_new("Cancel", "text-button-neutral");
    GtkWidget *bottom_spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(bottom_spacer, TRUE);
    gtk_box_pack_start(GTK_BOX(bottom_row), manage_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bottom_row), bottom_spacer, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bottom_row), cancel_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), bottom_row, FALSE, FALSE, 0);

    g_object_set_data(G_OBJECT(window), "app", app);
    g_object_set_data(G_OBJECT(window), "state", state);
    g_object_set_data(G_OBJECT(window), "toast-host", toast_host);
    g_object_set_data(G_OBJECT(window), "host-label", host_label);
    g_object_set_data(G_OBJECT(window), "save-btn", save_btn);
    g_object_set_data(G_OBJECT(window), "url-textview", url_textview_widget);

    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(url_textview_widget)), "changed",
                      G_CALLBACK(on_url_buffer_changed), window);
    g_signal_connect(url_textview_widget, "realize", G_CALLBACK(on_url_textview_realized), url_scroller);
    g_signal_connect(copy_btn, "clicked", G_CALLBACK(on_copy_clicked), window);
    g_signal_connect(save_btn, "clicked", G_CALLBACK(on_save_clicked), window);
    g_signal_connect(manage_btn, "clicked", G_CALLBACK(on_manage_clicked), window);
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel_clicked), window);
    /* Escape closes the chooser, like Cancel; keyboard navigation handled. */
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_window_key_press), window);

    /* setting the initial text fires the buffer's "changed" signal above, which
     * populates the host label and save icon from the real starting URL */
    ui_textview_set_text(GTK_TEXT_VIEW(url_textview_widget), url);

    GPtrArray *visible = browsers_get_visible_list(state->data);
    app_state_save(state, NULL);
    g_object_set_data_full(G_OBJECT(window), "browsers-list", visible, (GDestroyNotify) browsers_free_list);

    reload_browsers(window);
    gtk_widget_show_all(window);
    /* Recompute height after show_all so preferred sizes are accurate. */
    reload_browsers(window);
    gtk_window_set_focus(GTK_WINDOW(window), NULL);

    return window;
}
