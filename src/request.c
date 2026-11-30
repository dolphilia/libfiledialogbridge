#include "request.h"

bool fdb_options_valid_shape(const filedialogbridge_options *options)
{
    return options &&
           (options->kind == FILEDIALOGBRIDGE_OPEN || options->kind == FILEDIALOGBRIDGE_SAVE) &&
           (options->kind == FILEDIALOGBRIDGE_SAVE || !options->default_filename) &&
           (options->kind == FILEDIALOGBRIDGE_OPEN || !options->allow_multiple) &&
           ((options->extensions == NULL) == (options->extension_count == 0));
}

bool fdb_request_commit(filedialogbridge_request *request)
{
    if (!request->pending) {
        return false;
    }
    request->pending = false;
    return true;
}

void fdb_request_suppress(filedialogbridge_request *request)
{
    request->callback = NULL;
    request->userdata = NULL;
}

void fdb_request_notify(filedialogbridge_request *request,
                        const filedialogbridge_result *result)
{
    filedialogbridge_callback callback = request->callback;
    void *userdata = request->userdata;
    fdb_request_suppress(request);
    if (callback) {
        callback(request, result, userdata);
    }
}

const char *filedialogbridge_error_message(filedialogbridge_error error)
{
    switch (error) {
    case FILEDIALOGBRIDGE_OK:
        return "No error";
    case FILEDIALOGBRIDGE_INVALID_ARGUMENT:
        return "Invalid dialog arguments";
    case FILEDIALOGBRIDGE_WRONG_THREAD:
        return "The dialog API requires the host UI thread";
    case FILEDIALOGBRIDGE_INVALID_PARENT:
        return "Invalid parent window";
    case FILEDIALOGBRIDGE_PARENT_BUSY:
        return "The parent window already has a dialog or sheet";
    case FILEDIALOGBRIDGE_PLATFORM_ERROR:
        return "The platform could not complete the dialog";
    case FILEDIALOGBRIDGE_INVALID_RESULT:
        return "The platform returned an invalid file selection";
    case FILEDIALOGBRIDGE_OUT_OF_MEMORY:
        return "Could not allocate the file selection";
    }
    return "Unknown file dialog error";
}
