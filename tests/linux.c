#include <filedialogbridge/linux.h>
#include <gio/gio.h>
#include <string.h>

#define DESKTOP "/org/freedesktop/portal/desktop"
#define CHOOSER "org.freedesktop.portal.FileChooser"
#define REQUEST "org.freedesktop.portal.Request"

static const char intro[] =
    "<node><interface name='" CHOOSER "'>"
    "<method name='OpenFile'><arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
    "<method name='SaveFile'><arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
    "</interface><interface name='" REQUEST "'><method name='Close'/></interface></node>";

typedef struct {
    char *path;
    char *sender;
    char *method;
    char *parent;
    char *title;
    GVariant *options;
    GDBusMethodInvocation *invocation;
    guint export_id;
    unsigned int closes;
} Call;

typedef struct {
    filedialogbridge_request *request;
    filedialogbridge_status status;
    filedialogbridge_error error;
    const char *paths[3];
    unsigned int calls;
} Expected;

static GDBusConnection *portal;
static GDBusNodeInfo *interfaces;
static GMainContext *context;
static GThread *ui_thread;
static GPtrArray *calls;
static const filedialogbridge_options open_options = {0};

static void handle_call(GDBusConnection *connection, const char *sender, const char *path,
                        const char *interface, const char *method, GVariant *args,
                        GDBusMethodInvocation *invocation, gpointer data);

static const GDBusInterfaceVTable methods = {.method_call = handle_call};

static void handle_call(GDBusConnection *connection, const char *sender, const char *path,
                        const char *interface, const char *method, GVariant *args,
                        GDBusMethodInvocation *invocation, gpointer data)
{
    (void)path;
    if (strcmp(interface, REQUEST) == 0) {
        Call *call = data;
        ++call->closes;
        g_assert_cmpstr(method, ==, "Close");
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }

    Call *call = g_new0(Call, 1);
    const char *token;
    g_variant_get(args, "(ss@a{sv})", &call->parent, &call->title, &call->options);
    g_assert_true(g_variant_lookup(call->options, "handle_token", "&s", &token));
    char *component = g_strdup(sender + 1);
    call->path = g_strdup_printf(DESKTOP "/request/%s/%s", g_strdelimit(component, ".", '_'), token);
    g_free(component);
    call->sender = g_strdup(sender);
    call->method = g_strdup(method);
    call->invocation = g_object_ref(invocation);
    call->export_id = g_dbus_connection_register_object(connection, call->path, interfaces->interfaces[1],
                                                         &methods, call, NULL, NULL);
    g_assert_cmpuint(call->export_id, >, 0);
    g_ptr_array_add(calls, call);
}

static void free_call(gpointer data)
{
    Call *call = data;
    g_assert_null(call->invocation);
    g_dbus_connection_unregister_object(portal, call->export_id);
    g_variant_unref(call->options);
    g_free(call->path);
    g_free(call->sender);
    g_free(call->method);
    g_free(call->parent);
    g_free(call->title);
    g_free(call);
}

static void acknowledge(Call *call)
{
    g_dbus_method_invocation_return_value(call->invocation, g_variant_new("(o)", call->path));
    g_clear_object(&call->invocation);
}

static void emit_response(Call *call, guint32 code, const char *const *uris)
{
    GVariantBuilder values;
    g_variant_builder_init(&values, G_VARIANT_TYPE_VARDICT);
    if (uris) {
        g_variant_builder_add(&values, "{sv}", "uris", g_variant_new_strv(uris, -1));
    }
    g_assert_true(g_dbus_connection_emit_signal(portal, call->sender, call->path, REQUEST, "Response",
                                                g_variant_new("(u@a{sv})", code,
                                                              g_variant_builder_end(&values)), NULL));
}

static void receive(filedialogbridge_request *request, const filedialogbridge_result *result,
                     void *userdata)
{
    Expected *expected = userdata;
    g_assert_true(g_thread_self() == ui_thread);
    g_assert_true(request == expected->request);
    g_assert_cmpuint(++expected->calls, ==, 1);
    g_assert_cmpint(result->status, ==, expected->status);
    g_assert_cmpint(result->error, ==, expected->error);
    g_assert_cmpint(filedialogbridge_destroy(request), ==, FILEDIALOGBRIDGE_OK);
    size_t count = 0;
    while (expected->paths[count]) {
        g_assert_cmpuint(count, <, result->path_count);
        g_assert_cmpstr(result->paths[count], ==, expected->paths[count]);
        ++count;
    }
    g_assert_cmpuint(result->path_count, ==, count);
    g_assert_true((count == 0) == (result->paths == NULL));
    expected->request = NULL;
}

static void wait_for(const unsigned int *count, unsigned int target)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (*count < target && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(context, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(*count, ==, target);
}

static Call *new_call(unsigned int index)
{
    wait_for(&calls->len, index + 1);
    return calls->pdata[index];
}

static void start(const char *parent, const filedialogbridge_options *options, Expected *expected)
{
    g_assert_cmpint(filedialogbridge_linux_start(parent, options, receive, expected,
                                               &expected->request), ==, FILEDIALOGBRIDGE_OK);
    g_assert_nonnull(expected->request);
    g_assert_cmpuint(expected->calls, ==, 0);
}

static void reject(const char *parent, const filedialogbridge_options *options,
                   filedialogbridge_error error)
{
    Expected unused = {0};
    unused.request = (filedialogbridge_request *)&unused;
    g_assert_cmpint(filedialogbridge_linux_start(parent, options, receive, &unused,
                                                &unused.request), ==, error);
    g_assert_null(unused.request);
}

static void check_responses(void)
{
    reject("x11:0", &open_options, FILEDIALOGBRIDGE_INVALID_PARENT);
    reject("x11:100000000", &open_options, FILEDIALOGBRIDGE_INVALID_PARENT);
    reject("wayland:", &open_options, FILEDIALOGBRIDGE_INVALID_PARENT);
    const char *invalid[] = {"*.wav"};
    const filedialogbridge_options bad = {.extensions = invalid, .extension_count = 1};
    reject("x11:2", &bad, FILEDIALOGBRIDGE_INVALID_ARGUMENT);
    Expected selected = {.paths = {"/tmp/音 波.wav", "/tmp/Project#.pro"}};
    {
        char parent[] = "x11:00AF";
        char title[] = "Open audio";
        char folder[] = "/tmp/日本語 dir";
        char extension[] = ".WAV";
        const char *filters[] = {extension, "pro", "sgp"};
        const filedialogbridge_options open = {
            .title = title, .initial_directory = folder, .extensions = filters,
            .extension_count = 3, .allow_multiple = 1,
        };
        start(parent, &open, &selected);
        parent[0] = title[0] = folder[0] = extension[0] = '\0';
    }
    reject("x11:af", &open_options, FILEDIALOGBRIDGE_PARENT_BUSY);
    Call *call = new_call(0);
    g_assert_cmpstr(call->parent, ==, "x11:af");
    g_assert_cmpstr(call->title, ==, "Open audio");
    g_assert_cmpstr(call->method, ==, "OpenFile");
    gboolean multiple, modal;
    const char *folder;
    g_assert_true(g_variant_lookup(call->options, "multiple", "b", &multiple) && multiple);
    g_assert_true(g_variant_lookup(call->options, "modal", "b", &modal) && modal);
    g_assert_true(g_variant_lookup(call->options, "current_folder", "^&ay", &folder));
    g_assert_cmpstr(folder, ==, "/tmp/日本語 dir");
    GVariant *filter = g_variant_lookup_value(call->options, "current_filter", G_VARIANT_TYPE("(sa(us))"));
    GVariant *filters = g_variant_lookup_value(call->options, "filters", G_VARIANT_TYPE("a(sa(us))"));
    g_assert_nonnull(filter);
    g_assert_nonnull(filters);
    GVariant *first = g_variant_get_child_value(filters, 0);
    g_assert_true(g_variant_equal(filter, first));
    GVariant *rules = g_variant_get_child_value(filter, 1);
    g_assert_cmpuint(g_variant_n_children(rules), ==, 3);
    guint32 kind;
    const char *pattern;
    g_variant_get_child(rules, 0, "(u&s)", &kind, &pattern);
    g_assert_cmpuint(kind, ==, 0);
    g_assert_cmpstr(pattern, ==, "*.[wW][aA][vV]");
    g_variant_unref(rules);
    g_variant_unref(first);
    g_variant_unref(filters);
    g_variant_unref(filter);

    const char *uris[] = {"file:///tmp/%E9%9F%B3%20%E6%B3%A2.wav", "file://localhost/tmp/Project%23.pro", NULL};
    emit_response(call, 0, uris);
    acknowledge(call);
    wait_for(&selected.calls, 1);

    Expected saved = {.paths = {"/tmp/changed.sgp"}};
    const filedialogbridge_options save = {
        .kind = FILEDIALOGBRIDGE_SAVE, .default_filename = "既定 ファイル.sgp",
    };
    start("wayland:exported-surface", &save, &saved);
    call = new_call(1);
    g_assert_cmpstr(call->parent, ==, "wayland:exported-surface");
    g_assert_cmpstr(call->method, ==, "SaveFile");
    const char *name;
    g_assert_true(g_variant_lookup(call->options, "current_name", "&s", &name));
    g_assert_cmpstr(name, ==, "既定 ファイル.sgp");
    acknowledge(call);
    const char *saved_uris[] = {"file:///tmp/changed.sgp", NULL};
    emit_response(call, 0, saved_uris);
    wait_for(&saved.calls, 1);

    Expected cancelled = {.status = FILEDIALOGBRIDGE_CANCELLED};
    start("x11:af", &open_options, &cancelled);
    call = new_call(2);
    acknowledge(call);
    emit_response(call, 1, NULL);
    wait_for(&cancelled.calls, 1);

    const char *invalid_uris[] = {"file://remote/tmp/path", "https://example.invalid/path",
                                  "file:///tmp/%ff", "file:///tmp/%00", NULL};
    unsigned int call_index = 3;
    for (unsigned int i = 0; invalid_uris[i]; ++i) {
        Expected invalid_result = {.status = FILEDIALOGBRIDGE_FAILED,
                                   .error = FILEDIALOGBRIDGE_INVALID_RESULT};
        start("x11:af", &open_options, &invalid_result);
        call = new_call(call_index++);
        acknowledge(call);
        const char *bad_uris[] = {invalid_uris[i], NULL};
        emit_response(call, 0, bad_uris);
        wait_for(&invalid_result.calls, 1);
    }

    Expected failed = {.status = FILEDIALOGBRIDGE_FAILED, .error = FILEDIALOGBRIDGE_PLATFORM_ERROR};
    start("x11:af", &open_options, &failed);
    call = new_call(call_index);
    acknowledge(call);
    emit_response(call, 2, NULL);
    wait_for(&failed.calls, 1);
}

static gpointer wrong_thread(gpointer request)
{
    g_assert_cmpint(filedialogbridge_cancel(request), ==, FILEDIALOGBRIDGE_WRONG_THREAD);
    g_assert_cmpint(filedialogbridge_destroy(request), ==, FILEDIALOGBRIDGE_WRONG_THREAD);
    return NULL;
}

static void check_cancellation(void)
{
    Expected destroyed = {0};
    start("x11:10", &open_options, &destroyed);
    Call *old = new_call(0);
    GThread *worker = g_thread_new("wrong-thread", wrong_thread, destroyed.request);
    g_thread_join(worker);
    g_assert_cmpint(filedialogbridge_destroy(destroyed.request), ==, FILEDIALOGBRIDGE_OK);
    reject("x11:10", &open_options, FILEDIALOGBRIDGE_PARENT_BUSY);

    Expected live = {.status = FILEDIALOGBRIDGE_CANCELLED};
    start("x11:11", &open_options, &live);
    Call *current = new_call(1);
    g_assert_cmpstr(old->path, !=, current->path);
    acknowledge(old);
    emit_response(old, 1, NULL);
    wait_for(&old->closes, 1);
    g_assert_cmpuint(destroyed.calls, ==, 0);
    g_assert_cmpuint(live.calls, ==, 0);
    acknowledge(current);
    g_assert_cmpint(filedialogbridge_cancel(live.request), ==, FILEDIALOGBRIDGE_OK);
    g_assert_cmpint(filedialogbridge_cancel(live.request), ==, FILEDIALOGBRIDGE_OK);
    g_assert_cmpuint(live.calls, ==, 0);
    emit_response(current, 0, NULL);
    wait_for(&current->closes, 1);
    wait_for(&live.calls, 1);

    Expected retired = {0};
    start("x11:11", &open_options, &retired);
    g_assert_cmpint(filedialogbridge_cancel(retired.request), ==, FILEDIALOGBRIDGE_OK);
    g_assert_cmpint(filedialogbridge_destroy(retired.request), ==, FILEDIALOGBRIDGE_OK);
    Expected next = {.status = FILEDIALOGBRIDGE_CANCELLED};
    start("x11:10", &open_options, &next);
    current = new_call(2);
    acknowledge(current);
    emit_response(current, 1, NULL);
    wait_for(&next.calls, 1);
    g_assert_cmpuint(retired.calls, ==, 0);
}

static void set_owner(const char *method)
{
    GVariant *args = strcmp(method, "RequestName") == 0
        ? g_variant_new("(su)", "org.freedesktop.portal.Desktop", 0u)
        : g_variant_new("(s)", "org.freedesktop.portal.Desktop");
    GVariant *reply = g_dbus_connection_call_sync(portal, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", method, args,
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
    g_assert_nonnull(reply);
    guint32 code;
    g_variant_get(reply, "(u)", &code);
    g_assert_cmpuint(code, ==, 1);
    g_variant_unref(reply);
}

static void check_service_loss(void)
{
    Expected lost = {.status = FILEDIALOGBRIDGE_FAILED, .error = FILEDIALOGBRIDGE_PLATFORM_ERROR};
    start("wayland:export", &open_options, &lost);
    Call *call = new_call(0);
    acknowledge(call);
    set_owner("ReleaseName");
    wait_for(&lost.calls, 1);
    Expected absent = {.status = FILEDIALOGBRIDGE_FAILED, .error = FILEDIALOGBRIDGE_PLATFORM_ERROR};
    start("wayland:export", &open_options, &absent);
    wait_for(&absent.calls, 1);
}

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 2);
    ui_thread = g_thread_self();
    context = g_main_context_new();
    g_main_context_push_thread_default(context);
    calls = g_ptr_array_new_with_free_func(free_call);
    interfaces = g_dbus_node_info_new_for_xml(intro, NULL);
    g_assert_nonnull(interfaces);
    GError *error = NULL;
    portal = g_dbus_connection_new_for_address_sync(g_getenv("DBUS_SESSION_BUS_ADDRESS"),
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);
    g_assert_no_error(error);
    guint registration = g_dbus_connection_register_object(portal, DESKTOP, interfaces->interfaces[0],
                                                            &methods, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(registration, >, 0);
    set_owner("RequestName");
    if (strcmp(argv[1], "responses") == 0) {
        check_responses();
    } else if (strcmp(argv[1], "cancellation") == 0) {
        check_cancellation();
    } else if (strcmp(argv[1], "service-loss") == 0) {
        check_service_loss();
    } else {
        g_assert_not_reached();
    }
    g_ptr_array_unref(calls);
    g_dbus_connection_unregister_object(portal, registration);
    g_dbus_node_info_unref(interfaces);
    g_object_unref(portal);
    g_main_context_pop_thread_default(context);
    g_main_context_unref(context);
    return 0;
}
