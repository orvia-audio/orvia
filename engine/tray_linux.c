// The engine only needs the session bus. Keep the display and graphics
// libraries in the mixer even on desktops with no notification area.
#include <gio/gio.h>
#include <libdbusmenu-glib/menuitem.h>
#include <libdbusmenu-glib/server.h>
#include <stdint.h>

#define WATCHER "org.kde.StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define MENU "/Menu"
#define XY "<arg type='i'/><arg type='i'/>"
#define PROPERTY(name, type) "<property name='" name "' type='" type "' access='read'/>"
static const char xml[] =
    "<node><interface name='" ITEM "'>"
    PROPERTY("Category", "s") PROPERTY("Id", "s") PROPERTY("Title", "s")
    PROPERTY("Status", "s") PROPERTY("IconName", "s") PROPERTY("Menu", "o")
    PROPERTY("ItemIsMenu", "b") PROPERTY("WindowId", "i")
    "<method name='Activate'>" XY "</method>"
    "<method name='SecondaryActivate'>" XY "</method>"
    "<method name='ContextMenu'>" XY "</method>"
    "<method name='Scroll'><arg type='i'/><arg type='s'/></method>"
    "</interface></node>";

static GDBusConnection *bus;
static DbusmenuServer *server;
static DbusmenuMenuitem *show, *quit;
static guint watcher, item;
static int language = -1;
static uint32_t selection;

static GVariant *property(GDBusConnection *connection, const gchar *sender, const gchar *path,
                          const gchar *interface, const gchar *name, GError **error, gpointer data) {
    if (g_str_equal(name, "Category")) return g_variant_new_string("ApplicationStatus");
    if (g_str_equal(name, "Status")) return g_variant_new_string("Active");
    if (g_str_equal(name, "Title")) return g_variant_new_string("Orvia");
    if (g_str_equal(name, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
    if (g_str_equal(name, "WindowId")) return g_variant_new_int32(0);
    if (g_str_equal(name, "Menu")) return g_variant_new_object_path(MENU);
    return g_variant_new_string("orvia"); // Id and installed hicolor icon
}

static void method(GDBusConnection *connection, const gchar *sender, const gchar *path,
                   const gchar *interface, const gchar *name, GVariant *parameters,
                   GDBusMethodInvocation *invocation, gpointer data) {
    if (g_str_equal(name, "Activate")) selection = 1;
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static void activated(DbusmenuMenuitem *entry, guint timestamp, gpointer data) {
    selection = GPOINTER_TO_UINT(data);
}

static DbusmenuMenuitem *option(DbusmenuMenuitem *root, unsigned command) {
    DbusmenuMenuitem *entry = dbusmenu_menuitem_new_with_id(command);
    dbusmenu_menuitem_child_append(root, entry);
    g_signal_connect(entry, DBUSMENU_MENUITEM_SIGNAL_ITEM_ACTIVATED,
                     G_CALLBACK(activated), GUINT_TO_POINTER(command));
    return entry;
}

static void labels(void) {
    dbusmenu_menuitem_property_set(show, DBUSMENU_MENUITEM_PROP_LABEL, language ? "Orvia を開く" : "Open Orvia");
    dbusmenu_menuitem_property_set(quit, DBUSMENU_MENUITEM_PROP_LABEL, language ? "Orvia を終了" : "Quit Orvia");
}

static void detach(void) {
    if (item) g_dbus_connection_unregister_object(bus, item);
    item = 0;
    g_clear_object(&show);
    g_clear_object(&quit);
    g_clear_object(&server);
    g_clear_object(&bus);
}

static void appeared(GDBusConnection *connection, const gchar *name, const gchar *owner, gpointer data) {
    if (!watcher) return;
    if (!item || bus != connection) {
        detach();
        bus = g_object_ref(connection);
        g_dbus_connection_set_exit_on_close(bus, FALSE);
        GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
        if (!info) return;
        static const GDBusInterfaceVTable table = { .method_call = method, .get_property = property };
        item = g_dbus_connection_register_object(bus, "/StatusNotifierItem", info->interfaces[0],
                                                 &table, NULL, NULL, NULL);
        g_dbus_node_info_unref(info);
        if (!item) return;
        server = dbusmenu_server_new(MENU);
        DbusmenuMenuitem *root = dbusmenu_menuitem_new_with_id(0);
        show = option(root, 1);
        quit = option(root, 2);
        labels();
        dbusmenu_server_set_root(server, root);
        g_object_unref(root);
    }
    // Repeat registration if the shell or panel was restarted.
    g_dbus_connection_call(bus, owner, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem",
                           g_variant_new("(s)", g_dbus_connection_get_unique_name(bus)),
                           NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL, NULL);
}

static gboolean elapsed(gpointer data) { *(int *)data = 1; return G_SOURCE_REMOVE; }

uint32_t orvia_tray_poll(uint32_t ja, uint32_t ms) {
    if (!watcher) watcher = g_bus_watch_name(G_BUS_TYPE_SESSION, WATCHER, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                               appeared, NULL, NULL, NULL);
    if (language != (int)ja) {
        language = ja;
        if (server) labels();
    }
    int done = 0;
    guint timeout = g_timeout_add(ms, elapsed, &done);
    while (!done && !selection) g_main_context_iteration(NULL, TRUE);
    if (!done) g_source_remove(timeout);
    uint32_t result = selection;
    selection = 0;
    return result;
}

void orvia_tray_close(void) {
    if (watcher) g_bus_unwatch_name(watcher);
    watcher = 0;
    detach();
}
