#import <AppKit/AppKit.h>

#include <stdio.h>
#include <stdlib.h>

#include <filedialogbridge/macos.h>

@interface SampleWindow : NSObject {
@public
    filedialogbridge_request *request;
}
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, weak) SampleWindow *other;
@property(nonatomic, strong) NSTextView *log;
@property(nonatomic) NSUInteger count;
- (instancetype)initWithName:(NSString *)name x:(CGFloat)x;
- (void)record:(NSString *)message;
@end

static void dialog_finished(filedialogbridge_request *request,
                            const filedialogbridge_result *result,
                            void *userdata)
{
    SampleWindow *sample = (__bridge SampleWindow *)userdata;
    sample->request = NULL;
    switch (result->status) {
    case FILEDIALOGBRIDGE_SELECTED:
        [sample record:[NSString stringWithFormat:@"Selected %zu path(s)", result->path_count]];
        for (size_t i = 0; i < result->path_count; ++i) {
            [sample record:[NSString stringWithUTF8String:result->paths[i]]];
        }
        break;
    case FILEDIALOGBRIDGE_CANCELLED:
        [sample record:@"Cancelled"];
        break;
    case FILEDIALOGBRIDGE_FAILED:
        [sample record:[NSString stringWithFormat:@"Failed: %s",
                         filedialogbridge_error_message(result->error)]];
        break;
    }
    filedialogbridge_destroy(request);
}

@implementation SampleWindow

- (instancetype)initWithName:(NSString *)name x:(CGFloat)x
{
    self = [super init];
    if (!self) {
        return nil;
    }

    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(x, 160, 430, 360)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = name;
    self.window.releasedWhenClosed = NO;

    NSButton *openOne = [NSButton buttonWithTitle:@"Open WAV" target:self action:@selector(openOne:)];
    NSButton *openMany = [NSButton buttonWithTitle:@"Open Multiple (WAV / PRO / SGP)"
                                          target:self action:@selector(openMany:)];
    NSButton *saveWave = [NSButton buttonWithTitle:@"Save WAV" target:self action:@selector(saveWave:)];
    NSButton *saveProject = [NSButton buttonWithTitle:@"Save PRO" target:self action:@selector(saveProject:)];
    NSButton *count = [NSButton buttonWithTitle:@"Count Click" target:self action:@selector(countClick:)];
    NSButton *cancelOther = [NSButton buttonWithTitle:@"Cancel Other Dialog"
                                             target:self action:@selector(cancelOther:)];
    NSButton *closeOther = [NSButton buttonWithTitle:@"Close Other Window"
                                            target:self action:@selector(closeOther:)];
    NSButton *showOther = [NSButton buttonWithTitle:@"Show Other Window"
                                           target:self action:@selector(showOther:)];

    NSStackView *buttons = [NSStackView stackViewWithViews:@[
        [NSStackView stackViewWithViews:@[openOne, openMany]],
        [NSStackView stackViewWithViews:@[saveWave, saveProject, count]],
        [NSStackView stackViewWithViews:@[cancelOther, closeOther, showOther]],
    ]];
    buttons.orientation = NSUserInterfaceLayoutOrientationVertical;
    buttons.alignment = NSLayoutAttributeLeading;
    for (NSStackView *row in buttons.arrangedSubviews) {
        row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    }

    NSScrollView *scroll = [NSTextView scrollableTextView];
    self.log = scroll.documentView;
    self.log.editable = NO;
    self.log.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    [self.log setAccessibilityLabel:@"Dialog results"];

    NSView *content = self.window.contentView;
    buttons.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:buttons];
    [content addSubview:scroll];
    [NSLayoutConstraint activateConstraints:@[
        [buttons.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:12],
        [buttons.topAnchor constraintEqualToAnchor:content.topAnchor constant:12],
        [scroll.leadingAnchor constraintEqualToAnchor:buttons.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-12],
        [scroll.topAnchor constraintEqualToAnchor:buttons.bottomAnchor constant:10],
        [scroll.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-12],
    ]];
    self.window.contentMinSize = NSMakeSize(420, 220);
    return self;
}

- (void)record:(NSString *)message
{
    NSString *line = [message stringByAppendingString:@"\n"];
    [self.log.textStorage appendAttributedString:[[NSAttributedString alloc]
        initWithString:line attributes:@{ NSFontAttributeName: self.log.font }]];
    [self.log scrollRangeToVisible:NSMakeRange(self.log.string.length, 0)];
    fprintf(stderr, "%s: %s\n", self.window.title.UTF8String, message.UTF8String);
}

- (void)start:(filedialogbridge_options)options
{
    options.initial_directory = getenv("FILEDIALOGBRIDGE_SAMPLE_DIR");
    filedialogbridge_request *started = NULL;
    filedialogbridge_error error = filedialogbridge_macos_start(
        self.window, &options, dialog_finished, (__bridge void *)self, &started);
    if (error == FILEDIALOGBRIDGE_OK) {
        request = started;
    } else {
        [self record:[NSString stringWithFormat:@"Start rejected: %s",
                      filedialogbridge_error_message(error)]];
    }
}

- (void)openOne:(id)sender
{
    (void)sender;
    const char *extensions[] = {"wav"};
    [self start:(filedialogbridge_options){
        .kind = FILEDIALOGBRIDGE_OPEN, .title = "Open a WAV file",
        .extensions = extensions, .extension_count = 1,
    }];
}

- (void)openMany:(id)sender
{
    (void)sender;
    const char *extensions[] = {"wav", ".pro", "sgp"};
    [self start:(filedialogbridge_options){
        .kind = FILEDIALOGBRIDGE_OPEN, .title = "Open WAV, PRO, and SGP files",
        .extensions = extensions, .extension_count = 3, .allow_multiple = 1,
    }];
}

- (void)saveWave:(id)sender
{
    (void)sender;
    const char *extensions[] = {"wav"};
    [self start:(filedialogbridge_options){
        .kind = FILEDIALOGBRIDGE_SAVE, .title = "Choose where to save a WAV file",
        .extensions = extensions, .extension_count = 1, .default_filename = "既存 file.wav",
    }];
}

- (void)saveProject:(id)sender
{
    (void)sender;
    const char *extensions[] = {"pro"};
    [self start:(filedialogbridge_options){
        .kind = FILEDIALOGBRIDGE_SAVE, .title = "Choose where to save a PRO file",
        .extensions = extensions, .extension_count = 1, .default_filename = "新規 project",
    }];
}

- (void)countClick:(id)sender
{
    (void)sender;
    self.count++;
    [self record:[NSString stringWithFormat:@"Clicks: %lu", (unsigned long)self.count]];
}

- (void)cancelOther:(id)sender
{
    (void)sender;
    SampleWindow *other = self.other;
    if (other) {
        filedialogbridge_cancel(other->request);
    }
}

- (void)closeOther:(id)sender
{
    (void)sender;
    [self.other.window close];
}

- (void)showOther:(id)sender
{
    (void)sender;
    [self.other.window makeKeyAndOrderFront:nil];
}

@end

int main(void)
{
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu *menu = [NSMenu new];
        NSMenuItem *appItem = [NSMenuItem new];
        appItem.submenu = [NSMenu new];
        [appItem.submenu addItemWithTitle:@"Quit libfiledialogbridge Example"
                                   action:@selector(terminate:) keyEquivalent:@"q"];
        [menu addItem:appItem];
        NSMenuItem *windowItem = [[NSMenuItem alloc] initWithTitle:@"Window" action:NULL keyEquivalent:@""];
        windowItem.submenu = [[NSMenu alloc] initWithTitle:@"Window"];
        [menu addItem:windowItem];
        app.mainMenu = menu;
        app.windowsMenu = windowItem.submenu;
        [app finishLaunching];

        __attribute__((objc_precise_lifetime))
        SampleWindow *first = [[SampleWindow alloc] initWithName:@"Window A" x:30];
        __attribute__((objc_precise_lifetime))
        SampleWindow *second = [[SampleWindow alloc] initWithName:@"Window B" x:490];
        first.other = second;
        second.other = first;
        [second.window orderFront:nil];
        [first.window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        [app run];
        filedialogbridge_destroy(first->request);
        filedialogbridge_destroy(second->request);
    }
    return 0;
}
