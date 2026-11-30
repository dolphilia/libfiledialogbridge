#ifndef FILEDIALOGBRIDGE_REQUEST_H
#define FILEDIALOGBRIDGE_REQUEST_H

#include <stdbool.h>
#include <filedialogbridge/filedialogbridge.h>

struct filedialogbridge_request {
    void *platform;
    filedialogbridge_callback callback;
    void *userdata;
    bool pending;
};

bool fdb_options_valid_shape(const filedialogbridge_options *options);
bool fdb_request_commit(filedialogbridge_request *request);
void fdb_request_suppress(filedialogbridge_request *request);
void fdb_request_notify(filedialogbridge_request *request,
                        const filedialogbridge_result *result);

#endif
