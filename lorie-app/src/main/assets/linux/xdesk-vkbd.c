/*
 * XDesk's virtual-keyboard stub (INPUT.md §5.2): owns org.fcitx.Fcitx5.VirtualKeyboard on the session bus and answers
 * every method call with an empty reply, which is what `dbus-test-tool echo --name=...` does.
 *
 * An fcitx5 built for Android (Termux's) starts in on-screen-keyboard mode and only draws candidates once a virtual
 * keyboard owns that name. A Linux fcitx5 does not need this; the guest's own does not.
 *
 * Built by `xdesk ime start` with the gcc the image has, because the image ships libdbus but not its headers: the
 * dozen functions used here are declared below. Nothing here writes anything.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef struct DBusError {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1, dummy2 : 1, dummy3 : 1, dummy4 : 1, dummy5 : 1;
    void *padding1;
} DBusError;

extern void dbus_error_init(DBusError *error);
extern int dbus_error_is_set(const DBusError *error);
extern void dbus_error_free(DBusError *error);
extern DBusConnection *dbus_bus_get(int type, DBusError *error);
extern int dbus_bus_request_name(DBusConnection *connection, const char *name, unsigned int flags, DBusError *error);
extern int dbus_connection_read_write_dispatch(DBusConnection *connection, int timeout_milliseconds);
extern void dbus_connection_add_filter(DBusConnection *connection,
                                       int (*filter)(DBusConnection *, DBusMessage *, void *),
                                       void *user_data, void (*free_data_function)(void *));
extern int dbus_message_get_type(DBusMessage *message);
extern DBusMessage *dbus_message_new_method_return(DBusMessage *method_call);
extern int dbus_connection_send(DBusConnection *connection, DBusMessage *message, unsigned int *client_serial);
extern void dbus_connection_flush(DBusConnection *connection);
extern void dbus_message_unref(DBusMessage *message);

#define DBUS_BUS_SESSION 0
#define DBUS_MESSAGE_TYPE_METHOD_CALL 1
#define DBUS_NAME_FLAG_DO_NOT_QUEUE 0x4
#define DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER 1
#define DBUS_HANDLER_RESULT_HANDLED 1
#define DBUS_HANDLER_RESULT_NOT_YET_HANDLED 0

static int answer(DBusConnection *connection, DBusMessage *message, void *data) {
    (void) data;
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    DBusMessage *reply = dbus_message_new_method_return(message);
    if (reply) {
        dbus_connection_send(connection, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(connection);
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "org.fcitx.Fcitx5.VirtualKeyboard";
    DBusError error;
    dbus_error_init(&error);
    DBusConnection *connection = dbus_bus_get(DBUS_BUS_SESSION, &error);
    if (!connection) {
        fprintf(stderr, "xdesk-vkbd: no session bus (%s)\n",
                dbus_error_is_set(&error) && error.name ? error.name : "DBUS_SESSION_BUS_ADDRESS unset");
        dbus_error_free(&error);
        return 1;
    }
    int reply = dbus_bus_request_name(connection, name, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    if (reply != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        fprintf(stderr, "xdesk-vkbd: %s is already owned (%d)\n", name, reply);
        dbus_error_free(&error);
        return 2;
    }
    dbus_error_free(&error);
    dbus_connection_add_filter(connection, answer, NULL, NULL);
    printf("%s\n", name);
    fflush(stdout);
    while (dbus_connection_read_write_dispatch(connection, 500))
        ;
    return 0;
}
