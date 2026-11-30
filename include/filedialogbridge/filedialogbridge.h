#ifndef FILEDIALOGBRIDGE_FILEDIALOGBRIDGE_H
#define FILEDIALOGBRIDGE_FILEDIALOGBRIDGE_H

#include <stddef.h>

#if defined(_WIN32)
#if defined(FILEDIALOGBRIDGE_EXPORTS)
#define FILEDIALOGBRIDGE_API __declspec(dllexport)
#elif defined(FILEDIALOGBRIDGE_IMPORTS)
#define FILEDIALOGBRIDGE_API __declspec(dllimport)
#else
#define FILEDIALOGBRIDGE_API
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define FILEDIALOGBRIDGE_API __attribute__((visibility("default")))
#else
#define FILEDIALOGBRIDGE_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct filedialogbridge_request filedialogbridge_request;

typedef enum filedialogbridge_kind {
    FILEDIALOGBRIDGE_OPEN = 0,
    FILEDIALOGBRIDGE_SAVE
} filedialogbridge_kind;

typedef enum filedialogbridge_status {
    FILEDIALOGBRIDGE_SELECTED = 0,
    FILEDIALOGBRIDGE_CANCELLED,
    FILEDIALOGBRIDGE_FAILED
} filedialogbridge_status;

typedef enum filedialogbridge_error {
    FILEDIALOGBRIDGE_OK = 0,
    FILEDIALOGBRIDGE_INVALID_ARGUMENT,
    FILEDIALOGBRIDGE_WRONG_THREAD,
    FILEDIALOGBRIDGE_INVALID_PARENT,
    FILEDIALOGBRIDGE_PARENT_BUSY,
    FILEDIALOGBRIDGE_PLATFORM_ERROR,
    FILEDIALOGBRIDGE_INVALID_RESULT,
    FILEDIALOGBRIDGE_OUT_OF_MEMORY
} filedialogbridge_error;

/*
 * Zero-initialize before setting fields. All strings are NUL-terminated UTF-8
 * and copied during start. NULL title/directory/name uses the platform default.
 * initial_directory is an absolute native path. default_filename is a single
 * filename and is valid only for SAVE. A nonzero allow_multiple is valid only
 * for OPEN. Each filter is a single extension, e.g. "wav" or ".wav". A zero
 * extension_count means unrestricted file types, with extensions set to NULL.
 */
typedef struct filedialogbridge_options {
    filedialogbridge_kind kind;
    const char *title;
    const char *initial_directory;
    const char *default_filename;
    const char *const *extensions;
    size_t extension_count;
    int allow_multiple;
} filedialogbridge_options;

/*
 * SELECTED has one or more UTF-8 native absolute paths (exactly one for SAVE).
 * CANCELLED and FAILED have no paths. error is OK except for FAILED.
 * The result, array, and strings are valid until the callback returns.
 */
typedef struct filedialogbridge_result {
    filedialogbridge_status status;
    filedialogbridge_error error;
    const char *const *paths;
    size_t path_count;
} filedialogbridge_result;

/*
 * An accepted request invokes callback once on the host UI thread after start
 * returns, unless destroyed before delivery. userdata is borrowed. Keep it
 * alive through the callback, or through destroy if delivery is suppressed.
 * The callback may destroy its own request. Its result stays valid until it
 * returns, and the caller must stop using the destroyed handle.
 */
typedef void (*filedialogbridge_callback)(filedialogbridge_request *request,
                                          const filedialogbridge_result *result,
                                          void *userdata);

/*
 * Use a live handle only on the thread that started it. NULL is a no-op on
 * the host UI thread. Calls with a handle from other threads return WRONG_THREAD.
 * Cancel commits CANCELLED if the request is pending, with asynchronous
 * delivery. A committed result survives subsequent cancel calls.
 * The caller owns the handle from successful start and must destroy it
 * exactly once, even after completion. Destroy closes any active dialog and
 * suppresses any callback that has yet to start.
 */
FILEDIALOGBRIDGE_API filedialogbridge_error
filedialogbridge_cancel(filedialogbridge_request *request);

FILEDIALOGBRIDGE_API filedialogbridge_error
filedialogbridge_destroy(filedialogbridge_request *request);

/* A static, English description for logging. Safe on any thread. */
FILEDIALOGBRIDGE_API const char *
filedialogbridge_error_message(filedialogbridge_error error);

#ifdef __cplusplus
}
#endif

#endif
