#ifndef FILEDIALOGBRIDGE_LINUX_H
#define FILEDIALOGBRIDGE_LINUX_H

#include <filedialogbridge/filedialogbridge.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Use a nonzero "x11:<hex XID>" or "wayland:<xdg_foreign handle>".
 * The host owns and keeps the window and its Wayland export alive while
 * pending. Call cancel (or destroy to suppress delivery) when it closes.
 * Call on the UI thread and keep iterating its current GLib thread-default
 * main context (the default GLib context if none was pushed). Only that
 * thread may dispatch this context while requests are outstanding.
 * A rejected start clears *out_request and never calls back. Availability
 * of the portal and the live native parent is determined by the desktop.
 */
FILEDIALOGBRIDGE_API filedialogbridge_error
filedialogbridge_linux_start(const char *parent_window,
                            const filedialogbridge_options *options,
                            filedialogbridge_callback callback,
                            void *userdata,
                            filedialogbridge_request **out_request);

#ifdef __cplusplus
}
#endif

#endif
