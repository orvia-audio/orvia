#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

uint32_t orvia_host_japanese(void) {
    const char *name = getenv("LC_ALL");
    if (!name || !*name) name = getenv("LC_MESSAGES");
    if (!name || !*name) name = getenv("LANG");
    return name && !strncmp(name, "ja", 2);
}

static xcb_atom_t atom(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, strlen(name), name), NULL);
    if (!r) return XCB_ATOM_NONE;
    xcb_atom_t result = r->atom;
    free(r);
    return result;
}

// Window managers can reparent the client. Query the PID published by the
// toolkit once, then retain its XID even when the window is unmapped.
static xcb_window_t locate(xcb_connection_t *c, xcb_window_t parent, xcb_atom_t pid, int depth) {
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, parent), NULL);
    if (!tree) return 0;
    xcb_window_t found = 0;
    xcb_window_t *ids = xcb_query_tree_children(tree);
    for (int i = xcb_query_tree_children_length(tree)-1; i >= 0 && !found; --i) {
        xcb_get_property_reply_t *r = xcb_get_property_reply(c,
            xcb_get_property(c, 0, ids[i], pid, XCB_ATOM_CARDINAL, 0, 1), NULL);
        if (r && r->format == 32 && xcb_get_property_value_length(r) == 4 &&
            *(uint32_t *)xcb_get_property_value(r) == (uint32_t)getpid()) found = ids[i];
        free(r);
        if (!found && depth > 0) found = locate(c, ids[i], pid, depth-1);
    }
    free(tree);
    return found;
}

uint32_t orvia_host_visible(uint32_t raise) {
    static xcb_connection_t *c;
    static xcb_window_t win, root;
    static int attempted;
    if (!attempted && getenv("DISPLAY")) {
        attempted = 1;
        int screen = 0;
        c = xcb_connect(NULL, &screen);
        if (c && !xcb_connection_has_error(c)) {
            xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
            while (it.rem && screen-- > 0) xcb_screen_next(&it);
            if (it.rem) {
                root = it.data->root;
                win = locate(c, root, atom(c, "_NET_WM_PID"), 2);
            }
        }
        if (!win && c) { xcb_disconnect(c); c = NULL; }
    }
    // A native Wayland session does not expose other clients' visibility.
    if (!win) return 1;
    if (raise) {
        xcb_map_window(c, win);
        xcb_client_message_event_t e = { .response_type = XCB_CLIENT_MESSAGE, .format = 32,
            .window = win, .type = atom(c, "_NET_ACTIVE_WINDOW"), .data.data32 = {1, XCB_CURRENT_TIME} };
        xcb_send_event(c, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                       (const char *)&e);
        xcb_flush(c);
    }
    xcb_get_window_attributes_reply_t *r = xcb_get_window_attributes_reply(c, xcb_get_window_attributes(c, win), NULL);
    if (!r) return 0;
    int visible = r->map_state == XCB_MAP_STATE_VIEWABLE;
    free(r);
    return visible;
}
