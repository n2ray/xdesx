// Outside the image: exercise the same public portal interface as a desktop app.
#include <gio/gio.h>

int main(void) {
    GError *error = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (bus) {
        GVariant *request = g_dbus_connection_call_sync(bus,
            "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.FileChooser", "OpenFile",
            g_variant_new("(ssa{sv})", "", "xdesx-picker-test", NULL),
            G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 15000, NULL, &error);
        if (request) {
            g_variant_unref(request);
            // Keep the caller connected until the window test observes the dialog.
            g_usleep(20 * G_USEC_PER_SEC);
            return 0;
        }
    }
    g_printerr("OpenFile: %s\n", error->message);
    return 1;
}
