// The session's D-Bus, as part of the loop.
#include "host.h"
#include <unistd.h>

static DBusConnection *bus;
static DBusConnection *joined[2]; // all that the loop listens to

static void readable(void *watch) {
    dbus_watch_handle(watch, DBUS_WATCH_READABLE);
}

static dbus_bool_t add_watch(DBusWatch *watch, void *unused) {
    (void)unused;
    if (dbus_watch_get_enabled(watch) && dbus_watch_get_flags(watch) & DBUS_WATCH_READABLE) bloodcast_watch(dbus_watch_get_unix_fd(watch), readable, watch);
    return TRUE;
}

static void remove_watch(DBusWatch *watch, void *unused) {
    (void)unused;
    if (dbus_watch_get_flags(watch) & DBUS_WATCH_READABLE) bloodcast_unwatch(dbus_watch_get_unix_fd(watch));
}

static void toggle_watch(DBusWatch *watch, void *unused) {
    if (dbus_watch_get_enabled(watch)) add_watch(watch, unused);
    else remove_watch(watch, unused);
}

static void due(void *timeout) {
    dbus_timeout_set_data(timeout, NULL, NULL);
    dbus_timeout_handle(timeout);
}

static dbus_bool_t add_timeout(DBusTimeout *timeout, void *unused) {
    (void)unused;
    if (dbus_timeout_get_enabled(timeout)) dbus_timeout_set_data(timeout, (void *)(uintptr_t)bloodcast_after((uint32_t)dbus_timeout_get_interval(timeout), due, timeout), NULL);
    return TRUE;
}

static void remove_timeout(DBusTimeout *timeout, void *unused) {
    (void)unused;
    bloodcast_cancel((unsigned)(uintptr_t)dbus_timeout_get_data(timeout));
    dbus_timeout_set_data(timeout, NULL, NULL);
}

static void toggle_timeout(DBusTimeout *timeout, void *unused) {
    remove_timeout(timeout, unused);
    add_timeout(timeout, unused);
}

static bool turn(void) {
    bool any = false;
    for (int i = 0; i < 2; i++) {
        while (joined[i] && dbus_connection_get_dispatch_status(joined[i]) == DBUS_DISPATCH_DATA_REMAINS) {
            dbus_connection_dispatch(joined[i]);
            any = true;
        }
        if (joined[i]) dbus_connection_flush(joined[i]);
    }
    return any;
}

void bloodcast_join_bus(DBusConnection *with) {
    static bool turns;
    // It may end before the app does.
    dbus_connection_set_exit_on_disconnect(with, FALSE);
    joined[joined[0] != NULL] = with;
    dbus_connection_set_watch_functions(with, add_watch, remove_watch, toggle_watch, NULL, NULL);
    dbus_connection_set_timeout_functions(with, add_timeout, remove_timeout, toggle_timeout, NULL, NULL);
    if (!turns) bloodcast_each_turn(turn);
    turns = true;
}

void bloodcast_part_bus(DBusConnection *with) {
    for (int i = 0; i < 2; i++) if (joined[i] == with) joined[i] = NULL;
    dbus_connection_set_watch_functions(with, NULL, NULL, NULL, NULL, NULL);
    dbus_connection_set_timeout_functions(with, NULL, NULL, NULL, NULL, NULL);
    dbus_connection_close(with);
    dbus_connection_unref(with);
}

static int old_bus = -1;

void bloodcast_leave_old_bus(void) {
    if (old_bus >= 0) close(old_bus);
    old_bus = -1;
}

static void leave_old_bus(void *unused) { (void)unused, bloodcast_leave_old_bus(); }

void bloodcast_keep_old_bus(int fd) {
    old_bus = fd;
    bloodcast_after(3000, leave_old_bus, NULL);
}

int bloodcast_bus_fd(void) {
    int fd = -1;
    return bus && dbus_connection_get_socket(bus, &fd) ? fd : -1;
}

DBusConnection *bloodcast_bus(void) {
    static bool tried;
    if (tried) return bus;
    tried = true;
    DBusError why = DBUS_ERROR_INIT;
    DBusConnection *made = dbus_bus_get_private(DBUS_BUS_SESSION, &why);
    dbus_error_free(&why);
    if (!made) return NULL;
    bloodcast_join_bus(bus = made);
    return bus;
}

typedef struct { void (*done)(DBusMessage *, void *); void *data; } Asked;

static void answered(DBusPendingCall *pending, void *data) {
    Asked *asked = data;
    DBusMessage *answer = dbus_pending_call_steal_reply(pending);
    if (asked->done) asked->done(answer && dbus_message_get_type(answer) == DBUS_MESSAGE_TYPE_METHOD_RETURN ? answer : NULL, asked->data);
    if (answer) dbus_message_unref(answer);
    dbus_pending_call_unref(pending);
}

void bloodcast_ask(DBusConnection *on, DBusMessage *call, int timeout_ms, void (*done)(DBusMessage *, void *), void *data) {
    DBusPendingCall *pending = NULL;
    Asked *asked = malloc(sizeof *asked);
    if (asked) *asked = (Asked){ done, data };
    if (asked && on && call && dbus_connection_send_with_reply(on, call, &pending, timeout_ms) && pending) dbus_pending_call_set_notify(pending, answered, asked, free);
    else {
        free(asked);
        if (done) done(NULL, data);
    }
    if (call) dbus_message_unref(call);
}

bool bloodcast_portal_listen(bool *listens, DBusHandleMessageFunction heard) {
    if (*listens) return false;
    *listens = true;
    dbus_bus_add_match(bloodcast_bus(), "type='signal',interface='org.freedesktop.portal.Request',member='Response'", NULL);
    dbus_connection_add_filter(bloodcast_bus(), heard, NULL, NULL);
    return true;
}

char *bloodcast_portal_request(const char *name) {
    char *us = strdup(dbus_bus_get_unique_name(bloodcast_bus()) + 1);
    for (char *c = us; *c; c++) if (*c == '.') *c = '_';
    char *at = bloodcast_format("/org/freedesktop/portal/desktop/request/%s/%s", us, name);
    free(us);
    return at;
}

bool bloodcast_portal_said(DBusMessage *m, char **awaited, uint32_t *said, DBusMessageIter *rest) {
    const char *path = dbus_message_get_path(m);
    if (!*awaited || !path || !dbus_message_is_signal(m, "org.freedesktop.portal.Request", "Response") || strcmp(path, *awaited)) return false;
    free(*awaited);
    *awaited = NULL;
    *said = 2;
    dbus_message_iter_init(m, rest);
    dbus_message_iter_get_basic(rest, said);
    dbus_message_iter_next(rest);
    return true;
}

void bloodcast_add_option(DBusMessageIter *list, const char *key, int type, const void *value) {
    DBusMessageIter pair, inside;
    dbus_message_iter_open_container(list, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
    dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, (char[]){ (char)type, 0 }, &inside);
    dbus_message_iter_append_basic(&inside, type, value);
    dbus_message_iter_close_container(&pair, &inside);
    dbus_message_iter_close_container(list, &pair);
}

bool bloodcast_option(DBusMessageIter *dict, const char *key, int type, DBusMessageIter *value) {
    DBusMessageIter at;
    for (dbus_message_iter_recurse(dict, &at); dbus_message_iter_get_arg_type(&at) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&at)) {
        DBusMessageIter pair;
        const char *name;
        dbus_message_iter_recurse(&at, &pair);
        dbus_message_iter_get_basic(&pair, &name);
        dbus_message_iter_next(&pair);
        dbus_message_iter_recurse(&pair, value);
        if (!strcmp(name, key) && dbus_message_iter_get_arg_type(value) == type) return true;
    }
    return false;
}

bool bloodcast_variant(DBusMessage *answer, int type, void *out) {
    DBusMessageIter all, value;
    if (!answer || !dbus_message_iter_init(answer, &all) || dbus_message_iter_get_arg_type(&all) != DBUS_TYPE_VARIANT) return false;
    dbus_message_iter_recurse(&all, &value);
    if (dbus_message_iter_get_arg_type(&value) != type) return false;
    dbus_message_iter_get_basic(&value, out);
    return true;
}

void bloodcast_ask_version(const char *of, void (*done)(DBusMessage *, void *)) {
    const char *what = "version";
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.DBus.Properties", "Get");
    dbus_message_append_args(call, DBUS_TYPE_STRING, &of, DBUS_TYPE_STRING, &what, DBUS_TYPE_INVALID);
    bloodcast_ask(bloodcast_bus(), call, 10000, done, NULL);
}
