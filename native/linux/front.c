// The app in front on GNOME, which tells nobody. Its apps say of their windows which one is in use, to whatever helps
// the user to read them. That is all we ask for. Apps made with other toolkits only do so when such help is turned on.
#include "window.h"
#include <unistd.h>

#define READABLE "org.a11y.atspi.Accessible"
// The number of the bit "active" in a window's state.
#define ACTIVE 1

static unsigned left;
static char *front; // whose window is the active one, as the bus knows it

static void send_to(DBusConnection *bus, const char *who, const char *path, const char *what, DBusPendingCallNotifyFunction done) {
    DBusMessage *call = dbus_message_new_method_call(who, path, READABLE, what);
    DBusPendingCall *pending = NULL;
    if (call && dbus_connection_send_with_reply(bus, call, &pending, 1000) && pending) {
        left++;
        dbus_pending_call_set_notify(pending, done, bus, NULL);
        dbus_pending_call_unref(pending);
    }
    if (call) dbus_message_unref(call);
}

static void state_came(DBusPendingCall *pending, void *bus) {
    (void)bus;
    DBusMessage *answer = dbus_pending_call_steal_reply(pending);
    const dbus_uint32_t *bits = NULL;
    int count = 0;
    left--;
    if (!front && dbus_message_get_args(answer, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_UINT32, &bits, &count, DBUS_TYPE_INVALID) && count && bits[0] >> ACTIVE & 1) front = strdup(dbus_message_get_sender(answer));
    dbus_message_unref(answer);
}

// Asks each of the things in `answer`, a list of names on the bus and paths.
static void ask_each(DBusConnection *bus, DBusMessage *answer, const char *what, DBusPendingCallNotifyFunction done) {
    DBusMessageIter all, list;
    if (!dbus_message_has_signature(answer, "a(so)")) return;
    // We are in no state to answer meanwhile.
    const char *us = bloodcast_reader_name();
    dbus_message_iter_init(answer, &all);
    dbus_message_iter_recurse(&all, &list);
    for (int i = 0; i < 100 && dbus_message_iter_get_arg_type(&list) == DBUS_TYPE_STRUCT; i++, dbus_message_iter_next(&list)) {
        DBusMessageIter one;
        const char *who, *path;
        dbus_message_iter_recurse(&list, &one);
        dbus_message_iter_get_basic(&one, &who);
        dbus_message_iter_next(&one);
        dbus_message_iter_get_basic(&one, &path);
        if (*who && (!us || strcmp(who, us))) send_to(bus, who, path, what, done);
    }
}

static void windows_came(DBusPendingCall *pending, void *bus) {
    DBusMessage *answer = dbus_pending_call_steal_reply(pending);
    left--;
    ask_each(bus, answer, "GetState", state_came);
    dbus_message_unref(answer);
}

static DBusMessage *answer_to(DBusConnection *bus, DBusMessage *call) {
    dbus_message_set_auto_start(call, FALSE);
    DBusMessage *answer = dbus_connection_send_with_reply_and_block(bus, call, 100, NULL);
    dbus_message_unref(call);
    return answer;
}

// The name an app has for itself, which most often is that of its program or desktop file, to free.
static char *own_name(DBusConnection *bus, const char *who) {
    const char *of = READABLE, *key = "Name", *name;
    DBusMessage *call = dbus_message_new_method_call(who, "/org/a11y/atspi/accessible/root", DBUS_INTERFACE_PROPERTIES, "Get");
    dbus_message_append_args(call, DBUS_TYPE_STRING, &of, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID);
    DBusMessage *answer = answer_to(bus, call);
    char *found = NULL;
    if (answer && dbus_message_has_signature(answer, "v") && bloodcast_variant(answer, DBUS_TYPE_STRING, &name)) found = strdup(name);
    if (answer) dbus_message_unref(answer);
    return found;
}

static char *program_of(DBusConnection *bus, const char *who) {
    DBusMessage *call = dbus_message_new_method_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, "GetConnectionUnixProcessID");
    dbus_message_append_args(call, DBUS_TYPE_STRING, &who, DBUS_TYPE_INVALID);
    DBusMessage *answer = answer_to(bus, call);
    dbus_uint32_t pid = 0;
    char at[64], program[4096];
    ssize_t n = -1;
    if (answer && dbus_message_get_args(answer, NULL, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID)) {
        snprintf(at, sizeof at, "/proc/%u/exe", pid);
        n = readlink(at, program, sizeof program - 1);
    }
    if (answer) dbus_message_unref(answer);
    if (n <= 0) return NULL;
    program[n] = 0;
    return strdup(strrchr(program, '/') + 1);
}

static char *ask(void) {
    if (!bloodcast_bus()) return NULL;
    const char *address = NULL;
    DBusMessage *where = answer_to(bloodcast_bus(), dbus_message_new_method_call("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress"));
    DBusConnection *bus = where && dbus_message_get_args(where, NULL, DBUS_TYPE_STRING, &address, DBUS_TYPE_INVALID) ? dbus_connection_open_private(address, NULL) : NULL;
    if (where) dbus_message_unref(where);
    if (!bus) return NULL;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    char *name = NULL;
    DBusMessage *apps = dbus_bus_register(bus, NULL) ? answer_to(bus, dbus_message_new_method_call("org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root", READABLE, "GetChildren")) : NULL;
    if (apps) {
        left = 0;
        ask_each(bus, apps, "GetChildren", windows_came);
        dbus_message_unref(apps);
        // One that hangs is not waited for.
        uint64_t end = bloodcast_now_ns() + 60000000u;
        for (uint64_t now; left && !front && (now = bloodcast_now_ns()) < end;) if (!dbus_connection_read_write_dispatch(bus, (int)((end - now) / 1000000u) + 1)) break;
    }
    if (front) {
        name = own_name(bus, front);
        if (!bloodcast_app_of(name)) {
            char *program = program_of(bus, front);
            if (!name || bloodcast_app_of(program)) free(name), name = program;
            else free(program);
        }
    }
    free(front);
    front = NULL;
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return name;
}

// What the app in front is called, as `bloodcast_app_of` takes it, to free, or NULL when no app says that it is.
char *bloodcast_gnome_front(void) {
    static char *last;
    static uint64_t asked_at;
    // The palette asks twice when it opens.
    if (!asked_at || bloodcast_now_ns() - asked_at > 100000000u) free(last), last = ask();
    asked_at = bloodcast_now_ns();
    return last ? strdup(last) : NULL;
}
