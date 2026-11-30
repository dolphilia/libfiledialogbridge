#ifndef FILEDIALOGBRIDGE_MACOS_H
#define FILEDIALOGBRIDGE_MACOS_H

#include <filedialogbridge/filedialogbridge.h>

#ifndef __OBJC__
#error "Include filedialogbridge/macos.h from Objective-C or Objective-C++."
#endif

@class NSWindow;

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Start on the AppKit main thread with an initialized NSApplication and a
 * visible, non-miniaturized NSWindow. The host runs the AppKit event loop.
 * A parent with a pending request or attached sheet is busy.
 * A successful start writes the owned handle to out_request and schedules
 * presentation. Closing the parent while pending yields CANCELLED.
 * A failed start clears *out_request (when provided) and never calls callback.
 * options, callback, and out_request are required. userdata may be NULL.
 */
FILEDIALOGBRIDGE_API filedialogbridge_error
filedialogbridge_macos_start(NSWindow *parent,
                            const filedialogbridge_options *options,
                            filedialogbridge_callback callback,
                            void *userdata,
                            filedialogbridge_request **out_request);

#ifdef __cplusplus
}
#endif

#endif
