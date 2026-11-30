#include <filedialogbridge/linux.h>
#include <gio/gio.h>
#include <string.h>

#include "request.h"

#define PORTAL "org.freedesktop.portal.Desktop"
#define DESKTOP "/org/freedesktop/portal/desktop"
#define CHOOSER "org.freedesktop.portal.FileChooser"
#define REQUEST "org.freedesktop.portal.Request"

typedef struct LinuxRequest LinuxRequest;
struct LinuxRequest {
    filedialogbridge_request handle;
    gatomicrefcount references;
    GThread *thread;
    GMainContext *context;
    char *parent;
    char *title;
    char *token;
    GVariant *options;
    bool save;
    bool multiple;
    LinuxRequest *next;
    GDBusProxy *proxy;
    char *owner;
    char *path;
    guint response_id;
    gulong owner_id;
    bool calling;
    bool closing;
    GVariant *early_response;
    filedialogbridge_result result;
    char **paths;
};

G_LOCK_DEFINE_STATIC(parent_requests);
static LinuxRequest *parents;

static bool attach_parent(LinuxRequest *request)
{
    G_LOCK(parent_requests);
    for (LinuxRequest *record = parents; record; record = record->next) {
        if (strcmp(record->parent, request->parent) == 0) {
            G_UNLOCK(parent_requests);
            return false;
        }
    }
    request->next = parents;
    parents = request;
    G_UNLOCK(parent_requests);
    return true;
}

static void detach_parent(LinuxRequest *request)
{
    G_LOCK(parent_requests);
    LinuxRequest **link = &parents;
    while (*link != request) {
        link = &(*link)->next;
    }
    *link = request->next;
    G_UNLOCK(parent_requests);
}

static LinuxRequest *retain(LinuxRequest *request)
{
    g_atomic_ref_count_inc(&request->references);
    return request;
}

static void release(gpointer data)
{
    LinuxRequest *request = data;
    if (!g_atomic_ref_count_dec(&request->references)) {
        return;
    }
    g_strfreev(request->paths);
    g_clear_pointer(&request->early_response, g_variant_unref);
    g_clear_pointer(&request->options, g_variant_unref);
    g_clear_object(&request->proxy);
    g_main_context_unref(request->context);
    g_thread_unref(request->thread);
    g_free(request->parent);
    g_free(request->title);
    g_free(request->token);
    g_free(request->owner);
    g_free(request->path);
    g_free(request);
}

static char *copy_parent(const char *parent)
{
    if (!parent) {
        return NULL;
    }
    if (g_str_has_prefix(parent, "x11:")) {
        guint32 xid = 0;
        for (const char *digit = parent + 4; *digit; ++digit) {
            int n = g_ascii_xdigit_value(*digit);
            if (n < 0 || xid > (G_MAXUINT32 - (guint32)n) / 16) {
                return NULL;
            }
            xid = xid * 16 + (guint32)n;
        }
        return xid ? g_strdup_printf("x11:%x", (unsigned int)xid) : NULL;
    }
    if (g_str_has_prefix(parent, "wayland:") && parent[8] && g_utf8_validate(parent, -1, NULL)) {
        for (const char *p = parent + 8; *p; p = g_utf8_next_char(p)) {
            gunichar c = g_utf8_get_char(p);
            if (g_unichar_isspace(c) || g_unichar_iscntrl(c)) {
                return NULL;
            }
        }
        return g_strdup(parent);
    }
    return NULL;
}

static bool utf8(const char *value)
{
    return !value || g_utf8_validate(value, -1, NULL);
}

static const char *extension_suffix(const char *extension)
{
    if (!extension || !utf8(extension)) {
        return NULL;
    }
    const char *suffix = extension + (extension[0] == '.');
    if (!*suffix || strpbrk(suffix, "./\\:*?[]")) {
        return NULL;
    }
    for (const char *p = suffix; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isspace(c) || g_unichar_iscntrl(c)) {
            return NULL;
        }
    }
    return suffix;
}

static char *extension_pattern(const char *suffix)
{
    GString *pattern = g_string_new("*.");
    for (const char *p = suffix; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        gunichar lower = g_unichar_tolower(c);
        gunichar upper = g_unichar_toupper(c);
        if (lower != upper) {
            g_string_append_c(pattern, '[');
            g_string_append_unichar(pattern, lower);
            g_string_append_unichar(pattern, upper);
            g_string_append_c(pattern, ']');
        } else {
            g_string_append_unichar(pattern, c);
        }
    }
    return g_string_free(pattern, FALSE);
}

static GVariant *portal_options(LinuxRequest *request, const filedialogbridge_options *options)
{
    const char *folder = options->initial_directory;
    const char *name = options->default_filename;
    if (!utf8(options->title) || !utf8(folder) || !utf8(name) ||
        (folder && *folder != '/') ||
        (name && (!*name || strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0))) {
        return NULL;
    }

    GVariantBuilder values;
    g_variant_builder_init(&values, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&values, "{sv}", "handle_token", g_variant_new_string(request->token));
    g_variant_builder_add(&values, "{sv}", "modal", g_variant_new_boolean(TRUE));
    if (!request->save) {
        g_variant_builder_add(&values, "{sv}", "multiple", g_variant_new_boolean(request->multiple));
    }
    if (folder) {
        g_variant_builder_add(&values, "{sv}", "current_folder", g_variant_new_bytestring(folder));
    }
    if (name) {
        g_variant_builder_add(&values, "{sv}", "current_name", g_variant_new_string(name));
    }
    if (options->extension_count) {
        GVariantBuilder patterns;
        g_variant_builder_init(&patterns, G_VARIANT_TYPE("a(us)"));
        for (size_t i = 0; i < options->extension_count; ++i) {
            const char *suffix = extension_suffix(options->extensions[i]);
            if (!suffix) {
                g_variant_builder_clear(&patterns);
                g_variant_builder_clear(&values);
                return NULL;
            }
            char *pattern = extension_pattern(suffix);
            g_variant_builder_add(&patterns, "(us)", 0u, pattern);
            g_free(pattern);
        }
        GVariant *filter = g_variant_new("(s@a(us))", "Supported files", g_variant_builder_end(&patterns));
        g_variant_builder_add(&values, "{sv}", "current_filter", filter);
        GVariant *filters[] = {filter};
        g_variant_builder_add(&values, "{sv}", "filters",
                              g_variant_new_array(G_VARIANT_TYPE("(sa(us))"), filters, 1));
    }
    return g_variant_ref_sink(g_variant_builder_end(&values));
}

static gboolean deliver(gpointer data)
{
    LinuxRequest *request = data;
    fdb_request_notify(&request->handle, &request->result);
    g_clear_pointer(&request->paths, g_strfreev);
    request->result.paths = NULL;
    return G_SOURCE_REMOVE;
}

static void unsubscribe_response(LinuxRequest *request)
{
    if (request->response_id) {
        g_dbus_connection_signal_unsubscribe(g_dbus_proxy_get_connection(request->proxy),
                                             request->response_id);
        request->response_id = 0;
    }
}

static void complete(LinuxRequest *request)
{
    detach_parent(request);
    if (request->handle.callback) {
        GSource *source = g_idle_source_new();
        g_source_set_callback(source, deliver, retain(request), release);
        g_source_attach(source, request->context);
        g_source_unref(source);
    }
    unsubscribe_response(request);
    if (request->owner_id) {
        g_signal_handler_disconnect(request->proxy, request->owner_id);
        request->owner_id = 0;
    }
    if (!request->calling) {
        g_clear_object(&request->proxy);
    }
}

static void finish(LinuxRequest *request, filedialogbridge_status status, filedialogbridge_error error)
{
    if (fdb_request_commit(&request->handle)) {
        request->result.status = status;
        request->result.error = error;
        complete(request);
    }
}

static void close_ready(GObject *object, GAsyncResult *result, gpointer data)
{
    LinuxRequest *request = data;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, NULL);
    g_clear_pointer(&reply, g_variant_unref);
    complete(request);
    release(request);
}

static void close_path(LinuxRequest *request, const char *path)
{
    g_main_context_push_thread_default(request->context);
    g_dbus_connection_call(g_dbus_proxy_get_connection(request->proxy), request->owner, path,
                           REQUEST, "Close", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
                           NULL, close_ready, retain(request));
    g_main_context_pop_thread_default(request->context);
}

static void cancel(LinuxRequest *request)
{
    if (!fdb_request_commit(&request->handle)) {
        return;
    }
    request->result.status = FILEDIALOGBRIDGE_CANCELLED;
    // Hold the parent's slot until the portal has processed Close.
    if (request->calling) {
        request->closing = true;
    } else if (request->path) {
        close_path(request, request->path);
    } else {
        complete(request);
    }
}

static char *local_path(const char *uri)
{
    if (g_ascii_strncasecmp(uri, "file://", 7) != 0 || strpbrk(uri, "?#")) {
        return NULL;
    }
    const char *authority = uri + (sizeof("file://") - 1);
    const char *path = strchr(authority, '/');
    if (!path || (path != authority &&
                  (path - authority != 9 || g_ascii_strncasecmp(authority, "localhost", 9) != 0))) {
        return NULL;
    }
    char *decoded = g_uri_unescape_string(path, NULL);
    if (!decoded || *decoded != '/' || !utf8(decoded)) {
        g_free(decoded);
        return NULL;
    }
    return decoded;
}

static void handle_response(LinuxRequest *request, GVariant *response)
{
    if (!g_variant_is_of_type(response, G_VARIANT_TYPE("(ua{sv})"))) {
        finish(request, FILEDIALOGBRIDGE_FAILED, FILEDIALOGBRIDGE_INVALID_RESULT);
        return;
    }
    guint32 code;
    GVariant *results;
    g_variant_get(response, "(u@a{sv})", &code, &results);
    if (code == 0) {
        GVariant *uris = g_variant_lookup_value(results, "uris", G_VARIANT_TYPE_STRING_ARRAY);
        size_t count = uris ? g_variant_n_children(uris) : 0;
        filedialogbridge_error error = FILEDIALOGBRIDGE_INVALID_RESULT;
        if (count && (request->multiple || count == 1)) {
            request->paths = g_try_new0(char *, count + 1);
            error = request->paths ? FILEDIALOGBRIDGE_OK : FILEDIALOGBRIDGE_OUT_OF_MEMORY;
            for (size_t i = 0; i < count && error == FILEDIALOGBRIDGE_OK; ++i) {
                const char *uri;
                g_variant_get_child(uris, i, "&s", &uri);
                request->paths[i] = local_path(uri);
                if (!request->paths[i]) {
                    error = FILEDIALOGBRIDGE_INVALID_RESULT;
                }
            }
        }
        if (error == FILEDIALOGBRIDGE_OK) {
            request->result.paths = (const char *const *)request->paths;
            request->result.path_count = count;
            finish(request, FILEDIALOGBRIDGE_SELECTED, error);
        } else {
            g_clear_pointer(&request->paths, g_strfreev);
            finish(request, FILEDIALOGBRIDGE_FAILED, error);
        }
        g_clear_pointer(&uris, g_variant_unref);
    } else if (code == 1) {
        finish(request, FILEDIALOGBRIDGE_CANCELLED, FILEDIALOGBRIDGE_OK);
    } else {
        finish(request, FILEDIALOGBRIDGE_FAILED, FILEDIALOGBRIDGE_PLATFORM_ERROR);
    }
    g_variant_unref(results);
}

static void response_signal(GDBusConnection *connection, const char *sender, const char *path,
                            const char *interface, const char *signal, GVariant *params,
                            gpointer data)
{
    (void)connection;
    (void)sender;
    (void)interface;
    (void)signal;
    LinuxRequest *request = data;
    if (!request->handle.pending || strcmp(path, request->path) != 0) {
        return;
    }
    if (request->calling) {
        if (!request->early_response) {
            request->early_response = g_variant_ref(params);
        }
    } else {
        handle_response(request, params);
    }
}

static void subscribe_response(LinuxRequest *request)
{
    request->response_id = g_dbus_connection_signal_subscribe(
        g_dbus_proxy_get_connection(request->proxy), request->owner, REQUEST, "Response",
        request->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, response_signal, retain(request), release);
}

static void owner_changed(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec;
    LinuxRequest *request = data;
    char *owner = g_dbus_proxy_get_name_owner(G_DBUS_PROXY(object));
    if (g_strcmp0(owner, request->owner) != 0) {
        finish(request, FILEDIALOGBRIDGE_FAILED, FILEDIALOGBRIDGE_PLATFORM_ERROR);
    }
    g_free(owner);
}

static void method_ready(GObject *object, GAsyncResult *result, gpointer data)
{
    LinuxRequest *request = data;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(object), result, NULL);
    const char *path = NULL;
    if (reply) {
        g_variant_get(reply, "(&o)", &path);
    }
    request->calling = false;
    if (!request->handle.pending) {
        if (request->closing) {
            close_path(request, path ? path : request->path);
        } else {
            g_clear_object(&request->proxy);
        }
    } else if (!reply) {
        fdb_request_commit(&request->handle);
        request->result.status = FILEDIALOGBRIDGE_FAILED;
        request->result.error = FILEDIALOGBRIDGE_PLATFORM_ERROR;
        close_path(request, request->path);
    } else if (strcmp(path, request->path) != 0) {
        // Older portals may supply a path that does not include handle_token.
        g_clear_pointer(&request->early_response, g_variant_unref);
        unsubscribe_response(request);
        g_free(request->path);
        request->path = g_strdup(path);
        g_main_context_push_thread_default(request->context);
        subscribe_response(request);
        g_main_context_pop_thread_default(request->context);
    } else if (request->early_response) {
        handle_response(request, request->early_response);
    }
    g_clear_pointer(&request->early_response, g_variant_unref);
    g_clear_pointer(&reply, g_variant_unref);
    release(request);
}

static void proxy_ready(GObject *object, GAsyncResult *result, gpointer data)
{
    (void)object;
    LinuxRequest *request = data;
    request->proxy = g_dbus_proxy_new_for_bus_finish(result, NULL);
    if (!request->handle.pending) {
        g_clear_object(&request->proxy);
        release(request);
        return;
    }
    if (request->proxy) {
        request->owner = g_dbus_proxy_get_name_owner(request->proxy);
    }
    if (!request->owner) {
        finish(request, FILEDIALOGBRIDGE_FAILED, FILEDIALOGBRIDGE_PLATFORM_ERROR);
        release(request);
        return;
    }
    GDBusConnection *connection = g_dbus_proxy_get_connection(request->proxy);
    char *sender = g_strdup(g_dbus_connection_get_unique_name(connection) + 1);
    request->path = g_strdup_printf(DESKTOP "/request/%s/%s", g_strdelimit(sender, ".", '_'),
                                    request->token);
    g_free(sender);

    g_main_context_push_thread_default(request->context);
    request->owner_id = g_signal_connect(request->proxy, "notify::g-name-owner",
                                          G_CALLBACK(owner_changed), request);
    subscribe_response(request);
    request->calling = true;
    GVariant *arguments = g_variant_new("(ss@a{sv})", request->parent, request->title, request->options);
    g_clear_pointer(&request->options, g_variant_unref);
    g_dbus_connection_call(connection, request->owner, DESKTOP, CHOOSER,
                           request->save ? "SaveFile" : "OpenFile",
                           arguments, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, -1,
                           NULL, method_ready, retain(request));
    g_main_context_pop_thread_default(request->context);
    release(request);
}

filedialogbridge_error filedialogbridge_linux_start(const char *parent_window,
                                                    const filedialogbridge_options *options,
                                                    filedialogbridge_callback callback,
                                                    void *userdata,
                                                    filedialogbridge_request **out_request)
{
    if (out_request) {
        *out_request = NULL;
    }
    if (!fdb_options_valid_shape(options) || !callback || !out_request) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    char *parent = copy_parent(parent_window);
    if (!parent) {
        return FILEDIALOGBRIDGE_INVALID_PARENT;
    }
    LinuxRequest *request = g_try_new0(LinuxRequest, 1);
    if (!request) {
        g_free(parent);
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    g_atomic_ref_count_init(&request->references);
    request->parent = parent;
    request->thread = g_thread_ref(g_thread_self());
    request->context = g_main_context_ref_thread_default();
    request->save = options->kind == FILEDIALOGBRIDGE_SAVE;
    request->multiple = options->allow_multiple != 0;
    char *uuid = g_uuid_string_random();
    request->token = g_strconcat("fdb_", g_strdelimit(uuid, "-", '_'), NULL);
    g_free(uuid);
    request->options = portal_options(request, options);
    if (!request->options) {
        release(request);
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    request->title = g_strdup(options->title ? options->title : (request->save ? "Save File" : "Open File"));
    if (!attach_parent(request)) {
        release(request);
        return FILEDIALOGBRIDGE_PARENT_BUSY;
    }
    request->handle = (filedialogbridge_request){
        .platform = request, .pending = true, .callback = callback, .userdata = userdata,
    };
    *out_request = &request->handle;
    g_dbus_proxy_new_for_bus(G_BUS_TYPE_SESSION,
                             G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES | G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
                             NULL, PORTAL, DESKTOP, CHOOSER, NULL, proxy_ready, retain(request));
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_cancel(filedialogbridge_request *handle)
{
    if (handle) {
        LinuxRequest *request = handle->platform;
        if (request->thread != g_thread_self()) {
            return FILEDIALOGBRIDGE_WRONG_THREAD;
        }
        cancel(request);
    }
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_destroy(filedialogbridge_request *handle)
{
    if (handle) {
        LinuxRequest *request = handle->platform;
        if (request->thread != g_thread_self()) {
            return FILEDIALOGBRIDGE_WRONG_THREAD;
        }
        fdb_request_suppress(handle);
        cancel(request);
        release(request);
    }
    return FILEDIALOGBRIDGE_OK;
}
