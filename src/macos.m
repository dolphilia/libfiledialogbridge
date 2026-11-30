#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>

#include <stdlib.h>
#include <string.h>

#include <filedialogbridge/macos.h>
#include "request.h"

static char parent_request_key;

@interface FDBMacRequest : NSObject {
@public
    filedialogbridge_request handle;
}
@property(nonatomic, weak) NSWindow *parent;
@property(nonatomic, strong) NSSavePanel *panel;
@property(nonatomic, strong) id closeObserver;
@property(nonatomic) filedialogbridge_kind kind;
@property(nonatomic) BOOL multiple;
@property(nonatomic, copy) NSString *title;
@property(nonatomic, strong) NSURL *directory;
@property(nonatomic, copy) NSString *filename;
@property(nonatomic, copy) NSArray<UTType *> *types;
- (void)showPanel;
- (void)cancel;
@end

static BOOL valid_parent(NSWindow *parent)
{
    return NSApp != nil && [parent isKindOfClass:[NSWindow class]] &&
           parent.visible && !parent.miniaturized;
}

static BOOL prepare_options(FDBMacRequest *request, const filedialogbridge_options *options)
{
    request.kind = options->kind;
    request.multiple = options->allow_multiple != 0;
    if (options->title) {
        request.title = [NSString stringWithUTF8String:options->title];
        if (!request.title) {
            return NO;
        }
    }
    if (options->initial_directory) {
        NSString *path = [NSString stringWithUTF8String:options->initial_directory];
        if (![path hasPrefix:@"/"]) {
            return NO;
        }
        request.directory = [NSURL fileURLWithPath:path isDirectory:YES];
    }
    if (options->default_filename) {
        NSString *name = [NSString stringWithUTF8String:options->default_filename];
        if (name.length == 0 || [name containsString:@"/"] ||
            [name isEqualToString:@"."] || [name isEqualToString:@".."]) {
            return NO;
        }
        request.filename = name;
    }

    NSMutableCharacterSet *invalidExtension = [[NSCharacterSet whitespaceAndNewlineCharacterSet] mutableCopy];
    [invalidExtension formUnionWithCharacterSet:[NSCharacterSet controlCharacterSet]];
    [invalidExtension addCharactersInString:@"./\\:*?[]"];
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (size_t i = 0; i < options->extension_count; ++i) {
        const char *entry = options->extensions[i];
        if (!entry) {
            return NO;
        }
        NSString *suffix = [NSString stringWithUTF8String:entry];
        if ([suffix hasPrefix:@"."]) {
            suffix = [suffix substringFromIndex:1];
        }
        if (suffix.length == 0 || [suffix rangeOfCharacterFromSet:invalidExtension].location != NSNotFound) {
            return NO;
        }
        UTType *type = [UTType typeWithFilenameExtension:suffix.lowercaseString];
        if (!type) {
            return NO;
        }
        if (![types containsObject:type]) {
            [types addObject:type];
        }
    }
    request.types = types;
    return YES;
}

static void notify_result(filedialogbridge_request *handle, filedialogbridge_status status,
                          filedialogbridge_error error, NSArray<NSURL *> *urls)
{
    if (!handle->callback) {
        return;
    }

    filedialogbridge_result result = { .status = status, .error = error };
    const char **paths = NULL;
    size_t copied = 0;
    if (status == FILEDIALOGBRIDGE_SELECTED) {
        size_t count = urls.count;
        paths = calloc(count, sizeof(*paths));
        if (!paths) {
            result.error = FILEDIALOGBRIDGE_OUT_OF_MEMORY;
        } else {
            for (NSURL *url in urls) {
                const char *nativePath = url.isFileURL ? url.fileSystemRepresentation : NULL;
                if (!nativePath || nativePath[0] != '/' || ![NSString stringWithUTF8String:nativePath]) {
                    result.error = FILEDIALOGBRIDGE_INVALID_RESULT;
                    break;
                }
                size_t size = strlen(nativePath) + 1;
                char *copy = malloc(size);
                if (!copy) {
                    result.error = FILEDIALOGBRIDGE_OUT_OF_MEMORY;
                    break;
                }
                memcpy(copy, nativePath, size);
                paths[copied++] = copy;
            }
        }
        if (result.error == FILEDIALOGBRIDGE_OK) {
            result.paths = paths;
            result.path_count = copied;
        } else {
            result.status = FILEDIALOGBRIDGE_FAILED;
        }
    }

    fdb_request_notify(handle, &result);
    for (size_t i = 0; i < copied; ++i) {
        free((void *)paths[i]);
    }
    free(paths);
}

@implementation FDBMacRequest

- (void)finish:(filedialogbridge_status)status
         error:(filedialogbridge_error)error
          urls:(NSArray<NSURL *> *)urls
    closePanel:(BOOL)closePanel
{
    if (!fdb_request_commit(&handle)) {
        return;
    }

    NSWindow *parent = self.parent;
    if (self.closeObserver) {
        [[NSNotificationCenter defaultCenter] removeObserver:self.closeObserver];
        self.closeObserver = nil;
    }
    NSSavePanel *panel = self.panel;
    self.panel = nil;
    if (closePanel) {
        [panel cancel:nil];
    }
    if (parent && objc_getAssociatedObject(parent, &parent_request_key) == self) {
        objc_setAssociatedObject(parent, &parent_request_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    self.parent = nil;

    if (handle.callback) {
        dispatch_async(dispatch_get_main_queue(), ^{
            notify_result(&self->handle, status, error, urls);
        });
    }
}

- (void)cancel
{
    [self finish:FILEDIALOGBRIDGE_CANCELLED error:FILEDIALOGBRIDGE_OK urls:nil closePanel:YES];
}

- (void)panelDidRespond:(NSModalResponse)response
{
    if (!handle.pending) {
        return;
    }
    if (response == NSModalResponseCancel) {
        [self finish:FILEDIALOGBRIDGE_CANCELLED error:FILEDIALOGBRIDGE_OK urls:nil closePanel:NO];
        return;
    }
    if (response != NSModalResponseOK) {
        [self finish:FILEDIALOGBRIDGE_FAILED error:FILEDIALOGBRIDGE_PLATFORM_ERROR urls:nil closePanel:NO];
        return;
    }

    NSArray<NSURL *> *urls;
    if (self.kind == FILEDIALOGBRIDGE_OPEN) {
        urls = [((NSOpenPanel *)self.panel).URLs copy];
    } else {
        NSURL *url = self.panel.URL;
        urls = url ? @[url] : @[];
    }
    if (urls.count == 0 || (!self.multiple && urls.count != 1)) {
        [self finish:FILEDIALOGBRIDGE_FAILED error:FILEDIALOGBRIDGE_INVALID_RESULT urls:nil closePanel:NO];
        return;
    }
    [self finish:FILEDIALOGBRIDGE_SELECTED error:FILEDIALOGBRIDGE_OK urls:urls closePanel:NO];
}

- (void)showPanel
{
    if (!handle.pending) {
        return;
    }
    NSWindow *parent = self.parent;
    if (!valid_parent(parent)) {
        [self cancel];
        return;
    }
    if (parent.attachedSheet) {
        [self finish:FILEDIALOGBRIDGE_FAILED error:FILEDIALOGBRIDGE_PARENT_BUSY urls:nil closePanel:NO];
        return;
    }

    NSSavePanel *panel;
    if (self.kind == FILEDIALOGBRIDGE_OPEN) {
        NSOpenPanel *openPanel = [NSOpenPanel openPanel];
        openPanel.canChooseFiles = YES;
        openPanel.canChooseDirectories = NO;
        openPanel.allowsMultipleSelection = self.multiple;
        panel = openPanel;
    } else {
        panel = [NSSavePanel savePanel];
    }
    if (!panel) {
        [self finish:FILEDIALOGBRIDGE_FAILED error:FILEDIALOGBRIDGE_PLATFORM_ERROR urls:nil closePanel:NO];
        return;
    }

    if (self.title) {
        panel.title = self.title;
        // The message exposes the requested title inside a titleless sheet.
        panel.message = self.title;
    }
    if (self.directory) {
        panel.directoryURL = self.directory;
    }
    if (self.filename) {
        panel.nameFieldStringValue = self.filename;
    }
    panel.allowedContentTypes = self.types;
    panel.allowsOtherFileTypes = NO;
    self.panel = panel;
    __weak FDBMacRequest *weakRequest = self;
    [panel beginSheetModalForWindow:parent completionHandler:^(NSModalResponse response) {
        [weakRequest panelDidRespond:response];
    }];
}

@end

filedialogbridge_error filedialogbridge_macos_start(NSWindow *parent,
                                                    const filedialogbridge_options *options,
                                                    filedialogbridge_callback callback,
                                                    void *userdata,
                                                    filedialogbridge_request **out_request)
{
    if (out_request) {
        *out_request = NULL;
    }
    if (![NSThread isMainThread]) {
        return FILEDIALOGBRIDGE_WRONG_THREAD;
    }
    if (!options || !callback || !out_request) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    if (!valid_parent(parent)) {
        return FILEDIALOGBRIDGE_INVALID_PARENT;
    }
    if (objc_getAssociatedObject(parent, &parent_request_key) || parent.attachedSheet) {
        return FILEDIALOGBRIDGE_PARENT_BUSY;
    }
    if (!fdb_options_valid_shape(options)) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }

    FDBMacRequest *request = [FDBMacRequest new];
    if (!request) {
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    if (!prepare_options(request, options)) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }

    request.parent = parent;
    request->handle = (filedialogbridge_request){
        .platform = (__bridge_retained void *)request,
        .callback = callback,
        .userdata = userdata,
        .pending = true,
    };
    objc_setAssociatedObject(parent, &parent_request_key, request, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    __weak FDBMacRequest *weakRequest = request;
    request.closeObserver = [[NSNotificationCenter defaultCenter]
        addObserverForName:NSWindowWillCloseNotification object:parent queue:nil
        usingBlock:^(NSNotification *notification) {
            (void)notification;
            [weakRequest cancel];
        }];

    *out_request = &request->handle;
    dispatch_async(dispatch_get_main_queue(), ^{
        [request showPanel];
    });
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_cancel(filedialogbridge_request *request)
{
    if (![NSThread isMainThread]) {
        return FILEDIALOGBRIDGE_WRONG_THREAD;
    }
    if (request) {
        FDBMacRequest *platform = (__bridge FDBMacRequest *)request->platform;
        [platform cancel];
    }
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_destroy(filedialogbridge_request *request)
{
    if (![NSThread isMainThread]) {
        return FILEDIALOGBRIDGE_WRONG_THREAD;
    }
    if (request) {
        FDBMacRequest *platform = (__bridge_transfer FDBMacRequest *)request->platform;
        request->platform = NULL;
        fdb_request_suppress(request);
        [platform cancel];
    }
    return FILEDIALOGBRIDGE_OK;
}
