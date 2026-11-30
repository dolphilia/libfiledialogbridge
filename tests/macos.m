#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <filedialogbridge/macos.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

// Simulate AppKit responses without timing or mouse input. Parents, close
// notifications, main queue delivery and the bridge itself are all real.
@interface TestPanel : NSObject
@property(nonatomic, copy) NSString *title;
@property(nonatomic, copy) NSString *message;
@property(nonatomic, strong) NSURL *directoryURL;
@property(nonatomic, copy) NSString *nameFieldStringValue;
@property(nonatomic, copy) NSArray<UTType *> *allowedContentTypes;
@property(nonatomic) BOOL allowsOtherFileTypes;
@property(nonatomic) BOOL canChooseFiles;
@property(nonatomic) BOOL canChooseDirectories;
@property(nonatomic) BOOL allowsMultipleSelection;
@property(nonatomic, strong) NSURL *URL;
@property(nonatomic, copy) NSArray<NSURL *> *URLs;
@property(nonatomic, weak) NSWindow *parent;
@property(nonatomic, copy) void (^reply)(NSModalResponse);
@property(nonatomic) NSUInteger cancels;
@property(nonatomic) BOOL synchronousCancel;
@end

@implementation TestPanel
- (void)beginSheetModalForWindow:(NSWindow *)parent completionHandler:(void (^)(NSModalResponse))reply
{
    self.parent = parent;
    self.reply = reply;
}

- (void)cancel:(id)sender
{
    (void)sender;
    self.cancels++;
    if (self.synchronousCancel) {
        self.reply(NSModalResponseCancel);
    }
}
@end

static TestPanel *last_panel;
static NSUInteger panel_count;

static id new_test_panel(id cls, SEL selector)
{
    (void)cls;
    (void)selector;
    last_panel = [TestPanel new];
    panel_count++;
    return last_panel;
}

typedef struct {
    unsigned int calls;
    filedialogbridge_request *expected_request;
    filedialogbridge_status status;
    filedialogbridge_error error;
    size_t path_count;
    const char *paths[2];
    BOOL destroy_in_callback;
} Callback;

static NSWindow *make_window(void)
{
    NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 240, 140)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.alphaValue = 0;
    [window orderFront:nil];
    CHECK(window.visible);
    return window;
}

static void received(filedialogbridge_request *request, const filedialogbridge_result *result,
                     void *userdata)
{
    Callback *check = userdata;
    CHECK(NSThread.isMainThread);
    CHECK(request == check->expected_request);
    CHECK(++check->calls == 1);
    CHECK(result->status == check->status);
    CHECK(result->error == check->error);
    CHECK(result->path_count == check->path_count);
    CHECK((result->paths == NULL) == (result->path_count == 0));
    if (check->destroy_in_callback) {
        CHECK(filedialogbridge_destroy(request) == FILEDIALOGBRIDGE_OK);
    }
    for (size_t i = 0; i < result->path_count; ++i) {
        CHECK(strcmp(result->paths[i], check->paths[i]) == 0);
    }
}

static void drain_main_queue(void)
{
    // A second turn also drains callbacks queued during panel presentation.
    __block BOOL done = NO;
    dispatch_async(dispatch_get_main_queue(), ^{
        dispatch_async(dispatch_get_main_queue(), ^{
            done = YES;
        });
    });
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:4];
    while (!done && deadline.timeIntervalSinceNow > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    CHECK(done);
}

static filedialogbridge_request *start(NSWindow *parent, const filedialogbridge_options *options,
                                        Callback *check)
{
    unsigned int calls = check->calls;
    CHECK(filedialogbridge_macos_start(parent, options, received, check, &check->expected_request)
          == FILEDIALOGBRIDGE_OK);
    CHECK(check->expected_request != NULL && check->calls == calls);
    return check->expected_request;
}

static void reject(NSWindow *window, const filedialogbridge_options *options,
                   filedialogbridge_error error)
{
    filedialogbridge_request *out = (filedialogbridge_request *)&out;
    CHECK(filedialogbridge_macos_start(window, options, received, NULL, &out) == error);
    CHECK(out == NULL);
}

static void check_rejection(void)
{
    NSWindow *parent = make_window();
    const filedialogbridge_options valid = {0};
    reject(nil, &valid, FILEDIALOGBRIDGE_INVALID_PARENT);
    reject(parent, NULL, FILEDIALOGBRIDGE_INVALID_ARGUMENT);
    const char *invalid_filters[] = {"*.wav"};
    const filedialogbridge_options invalid[] = {
        {.kind = (filedialogbridge_kind)90},
        {.default_filename = "open.wav"},
        {.kind = FILEDIALOGBRIDGE_SAVE, .allow_multiple = 1},
        {.kind = FILEDIALOGBRIDGE_SAVE, .default_filename = "path/name.wav"},
        {.title = "\xff"},
        {.initial_directory = "relative"},
        {.extensions = invalid_filters},
        {.extension_count = 1},
        {.extensions = invalid_filters, .extension_count = 1},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        reject(parent, &invalid[i], FILEDIALOGBRIDGE_INVALID_ARGUMENT);
    }

    filedialogbridge_request *out = (filedialogbridge_request *)&out;
    CHECK(filedialogbridge_macos_start(parent, &valid, NULL, NULL, &out) == FILEDIALOGBRIDGE_INVALID_ARGUMENT);
    CHECK(out == NULL);
    CHECK(filedialogbridge_macos_start(parent, &valid, received, NULL, NULL) == FILEDIALOGBRIDGE_INVALID_ARGUMENT);

    NSWindow *sheet = make_window();
    [parent beginSheet:sheet completionHandler:nil];
    CHECK(parent.attachedSheet == sheet);
    reject(parent, &valid, FILEDIALOGBRIDGE_PARENT_BUSY);
    [parent endSheet:sheet];
    drain_main_queue();

    Callback check = {.status = FILEDIALOGBRIDGE_CANCELLED};
    filedialogbridge_request *request = start(parent, &valid, &check);
    reject(parent, &valid, FILEDIALOGBRIDGE_PARENT_BUSY);
    dispatch_group_t worker = dispatch_group_create();
    dispatch_group_async(worker, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        reject(parent, &valid, FILEDIALOGBRIDGE_WRONG_THREAD);
        CHECK(filedialogbridge_cancel(request) == FILEDIALOGBRIDGE_WRONG_THREAD);
        CHECK(filedialogbridge_destroy(request) == FILEDIALOGBRIDGE_WRONG_THREAD);
    });
    CHECK(dispatch_group_wait(worker, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0);
    CHECK(panel_count == 0 && check.calls == 0);
    drain_main_queue();
    CHECK(panel_count == 1 && last_panel.parent == parent);
    reject(parent, &valid, FILEDIALOGBRIDGE_PARENT_BUSY);
    last_panel.reply(NSModalResponseCancel);
    drain_main_queue();
    CHECK(check.calls == 1);
    CHECK(filedialogbridge_destroy(request) == FILEDIALOGBRIDGE_OK);
    [parent close];
    reject(parent, &valid, FILEDIALOGBRIDGE_INVALID_PARENT);
}

static void check_results(void)
{
    NSWindow *parent = make_window();
    NSArray<NSURL *> *urls = @[
        [NSURL fileURLWithPath:@"/tmp/波形 サンプル.wav"],
        [NSURL fileURLWithPath:@"/tmp/プロジェクト 1.pro"],
    ];
    Callback open = {.status = FILEDIALOGBRIDGE_SELECTED, .path_count = 2,
                     .paths = {[@"/tmp/波形 サンプル.wav" fileSystemRepresentation],
                               [@"/tmp/プロジェクト 1.pro" fileSystemRepresentation]},
                     .destroy_in_callback = YES};
    {
        char title[] = "Open audio and projects";
        char directory[] = "/tmp/example";
        char extension[] = ".WAV";
        const char *extensions[] = {extension, "pro", "sgp"};
        const filedialogbridge_options options = {
            .title = title, .initial_directory = directory, .extensions = extensions,
            .extension_count = 3, .allow_multiple = 1,
        };
        start(parent, &options, &open);
        title[0] = directory[0] = extension[0] = '\0';
        extensions[1] = NULL;
    }
    drain_main_queue();
    CHECK(last_panel.canChooseFiles && !last_panel.canChooseDirectories);
    CHECK(last_panel.allowsMultipleSelection && !last_panel.allowsOtherFileTypes);
    CHECK([last_panel.title isEqualToString:@"Open audio and projects"]);
    CHECK([last_panel.directoryURL.path isEqualToString:@"/tmp/example"]);
    CHECK([last_panel.allowedContentTypes[0] isEqual:UTTypeWAV]);
    CHECK([last_panel.allowedContentTypes[1].preferredFilenameExtension isEqualToString:@"pro"]);
    CHECK([last_panel.allowedContentTypes[2].preferredFilenameExtension isEqualToString:@"sgp"]);
    last_panel.URLs = urls;
    last_panel.reply(NSModalResponseOK);
    CHECK(open.calls == 0);
    drain_main_queue();
    CHECK(open.calls == 1);

    NSURL *path = [NSURL fileURLWithPath:@"/tmp/別名 target.pro"];
    Callback save = {.status = FILEDIALOGBRIDGE_SELECTED, .path_count = 1,
                     .paths = {path.fileSystemRepresentation}, .destroy_in_callback = YES};
    char filename[] = "既定 file";
    const filedialogbridge_options save_options = {.kind = FILEDIALOGBRIDGE_SAVE, .default_filename = filename};
    start(parent, &save_options, &save);
    filename[0] = '\0';
    drain_main_queue();
    CHECK([last_panel.nameFieldStringValue isEqualToString:@"既定 file"]);
    last_panel.URL = path;
    last_panel.reply(NSModalResponseOK);
    drain_main_queue();
    CHECK(save.calls == 1);

    const filedialogbridge_options options = {0};
    Callback cancel = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES};
    start(parent, &options, &cancel);
    drain_main_queue();
    last_panel.reply(NSModalResponseCancel);
    drain_main_queue();
    CHECK(cancel.calls == 1 && last_panel.cancels == 0);

    Callback error = {.status = FILEDIALOGBRIDGE_FAILED, .error = FILEDIALOGBRIDGE_INVALID_RESULT,
                      .destroy_in_callback = YES};
    start(parent, &options, &error);
    drain_main_queue();
    last_panel.URLs = @[[NSURL URLWithString:@"https://example.invalid/nope.wav"]];
    last_panel.reply(NSModalResponseOK);
    drain_main_queue();
    CHECK(error.calls == 1);

    Callback platform = {.status = FILEDIALOGBRIDGE_FAILED, .error = FILEDIALOGBRIDGE_PLATFORM_ERROR,
                         .destroy_in_callback = YES};
    start(parent, &options, &platform);
    drain_main_queue();
    last_panel.reply(NSModalResponseStop);
    drain_main_queue();
    CHECK(platform.calls == 1);
    [parent close];
}

static void check_cancel_race(void)
{
    NSWindow *parent = make_window();
    const filedialogbridge_options options = {0};
    Callback cancel = {.status = FILEDIALOGBRIDGE_CANCELLED};
    filedialogbridge_request *first = start(parent, &options, &cancel);
    drain_main_queue();
    TestPanel *old = last_panel;
    old.synchronousCancel = YES;
    CHECK(filedialogbridge_cancel(first) == FILEDIALOGBRIDGE_OK);
    CHECK(filedialogbridge_cancel(first) == FILEDIALOGBRIDGE_OK);
    CHECK(old.cancels == 1 && cancel.calls == 0);
    old.reply(NSModalResponseOK);
    drain_main_queue();
    CHECK(cancel.calls == 1);

    NSURL *path = [NSURL fileURLWithPath:@"/tmp/first.wav"];
    Callback selection = {.status = FILEDIALOGBRIDGE_SELECTED, .path_count = 1,
                          .paths = {path.fileSystemRepresentation}};
    filedialogbridge_request *second = start(parent, &options, &selection);
    drain_main_queue();
    last_panel.URLs = @[path];
    last_panel.reply(NSModalResponseOK);
    CHECK(filedialogbridge_cancel(second) == FILEDIALOGBRIDGE_OK);
    CHECK(last_panel.cancels == 0 && selection.calls == 0);
    drain_main_queue();
    CHECK(selection.calls == 1);
    CHECK(filedialogbridge_destroy(first) == FILEDIALOGBRIDGE_OK);
    CHECK(filedialogbridge_destroy(second) == FILEDIALOGBRIDGE_OK);
    [parent close];
}

static void check_late_response(void)
{
    NSWindow *parent = make_window();
    const filedialogbridge_options options = {0};
    Callback dead = {0};
    CHECK(filedialogbridge_destroy(start(parent, &options, &dead)) == FILEDIALOGBRIDGE_OK);
    drain_main_queue();
    CHECK(dead.calls == 0 && panel_count == 0);

    CHECK(start(parent, &options, &dead) != NULL);
    drain_main_queue();
    TestPanel *old = last_panel;
    CHECK(filedialogbridge_destroy(dead.expected_request) == FILEDIALOGBRIDGE_OK);
    CHECK(old.cancels == 1);

    Callback live = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES};
    start(parent, &options, &live);
    drain_main_queue();
    CHECK(last_panel != old && last_panel.parent == parent);
    old.reply(NSModalResponseOK);
    drain_main_queue();
    CHECK(dead.calls == 0 && live.calls == 0);

    last_panel.reply(NSModalResponseCancel);
    drain_main_queue();
    CHECK(live.calls == 1);

    start(parent, &options, &dead);
    drain_main_queue();
    last_panel.reply(NSModalResponseCancel);
    CHECK(filedialogbridge_destroy(dead.expected_request) == FILEDIALOGBRIDGE_OK);
    drain_main_queue();
    CHECK(dead.calls == 0);
    [parent close];
}

typedef struct {
    void *parent;
    Callback first;
    Callback restarted;
} Restart;

static void restart_in_callback(filedialogbridge_request *request,
                                const filedialogbridge_result *result, void *userdata)
{
    Restart *state = userdata;
    received(request, result, &state->first);
    const filedialogbridge_options options = {0};
    start((__bridge NSWindow *)state->parent, &options, &state->restarted);
}

static void check_restart(void)
{
    NSWindow *parent = make_window();
    NSWindow *other = make_window();
    const filedialogbridge_options options = {0};
    Restart state = {
        .parent = (__bridge void *)parent,
        .first = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES},
        .restarted = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES},
    };
    CHECK(filedialogbridge_macos_start(parent, &options, restart_in_callback, &state,
          &state.first.expected_request) == FILEDIALOGBRIDGE_OK);
    drain_main_queue();
    TestPanel *old = last_panel;
    CHECK(old.parent == parent);

    Callback simultaneous = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES};
    start(other, &options, &simultaneous);
    drain_main_queue();
    TestPanel *other_panel = last_panel;
    CHECK(other_panel.parent == other && other_panel != old);

    old.reply(NSModalResponseCancel);
    drain_main_queue();
    CHECK(state.first.calls == 1 && state.restarted.calls == 0 && simultaneous.calls == 0);
    CHECK(last_panel.parent == parent && last_panel != old && last_panel != other_panel);
    old.reply(NSModalResponseOK);
    last_panel.reply(NSModalResponseCancel);
    other_panel.reply(NSModalResponseCancel);
    drain_main_queue();
    CHECK(state.restarted.calls == 1 && simultaneous.calls == 1);
    [parent close];
    [other close];
}

static void check_parent_close(void)
{
    NSWindow *parent = make_window();
    const filedialogbridge_options options = {0};
    Callback closing = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES};
    start(parent, &options, &closing);
    drain_main_queue();
    TestPanel *old = last_panel;
    [parent close];
    CHECK(old.cancels == 1 && closing.calls == 0);
    old.reply(NSModalResponseOK);
    drain_main_queue();
    CHECK(closing.calls == 1);

    [parent orderFront:nil];
    Callback queued = {.status = FILEDIALOGBRIDGE_CANCELLED, .destroy_in_callback = YES};
    start(parent, &options, &queued);
    [parent close];
    drain_main_queue();
    CHECK(queued.calls == 1 && panel_count == 1);
}

int main(int argc, const char *argv[])
{
    CHECK(argc == 2);
    @autoreleasepool {
        [NSApplication sharedApplication];
        method_setImplementation(class_getClassMethod(NSOpenPanel.class, @selector(openPanel)),
                                 (IMP)new_test_panel);
        method_setImplementation(class_getClassMethod(NSSavePanel.class, @selector(savePanel)),
                                 (IMP)new_test_panel);
        if (strcmp(argv[1], "rejection") == 0) {
            check_rejection();
        } else if (strcmp(argv[1], "results") == 0) {
            check_results();
        } else if (strcmp(argv[1], "cancel-race") == 0) {
            check_cancel_race();
        } else if (strcmp(argv[1], "late-response") == 0) {
            check_late_response();
        } else if (strcmp(argv[1], "restart") == 0) {
            check_restart();
        } else if (strcmp(argv[1], "parent-close") == 0) {
            check_parent_close();
        } else {
            CHECK(!"Unknown test");
        }
    }
    return EXIT_SUCCESS;
}
