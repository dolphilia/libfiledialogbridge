#ifndef FILEDIALOGBRIDGE_WINDOWS_H
#define FILEDIALOGBRIDGE_WINDOWS_H

#include <windows.h>
#include <filedialogbridge/filedialogbridge.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Use a visible, non-minimized top-level window owned by the current thread.
 * Initialize that thread as a COM STA and keep its thread-wide Win32
 * message pump and COM apartment alive through dialog teardown.
 * The native dialog uses a nested Win32 modal message loop.
 * The parent must be enabled and can have one bridge request at a time.
 * Destroying it cancels pending work. A rejected start clears *out_request
 * when provided and never calls back.
 */
FILEDIALOGBRIDGE_API filedialogbridge_error
filedialogbridge_windows_start(HWND parent,
                              const filedialogbridge_options *options,
                              filedialogbridge_callback callback,
                              void *userdata,
                              filedialogbridge_request **out_request);

#ifdef __cplusplus
}
#endif

#endif
