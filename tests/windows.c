#include <filedialogbridge/windows.h>
#include <objbase.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static HWND parent;
static DWORD ui_thread;
static filedialogbridge_request *pending;
static unsigned int callbacks;

static const filedialogbridge_options options = {
    .kind = FILEDIALOGBRIDGE_OPEN, .title = "libfiledialogbridge CTest",
};

static void cancelled(filedialogbridge_request *request, const filedialogbridge_result *result,
                      void *userdata)
{
    CHECK(GetCurrentThreadId() == ui_thread);
    CHECK(request == pending);
    CHECK(result->status == FILEDIALOGBRIDGE_CANCELLED);
    CHECK(result->error == FILEDIALOGBRIDGE_OK);
    CHECK(result->paths == NULL && result->path_count == 0);
    CHECK(filedialogbridge_destroy(request) == FILEDIALOGBRIDGE_OK);
    pending = NULL;
    ++callbacks;
    if (userdata && callbacks == 1) {
        CHECK(IsWindowEnabled(parent));
        CHECK(filedialogbridge_windows_start(parent, &options, cancelled, userdata, &pending)
              == FILEDIALOGBRIDGE_OK);
        CHECK(filedialogbridge_cancel(pending) == FILEDIALOGBRIDGE_OK);
        CHECK(callbacks == 1);
    } else {
        PostQuitMessage(0);
    }
}

static void unexpected(filedialogbridge_request *request, const filedialogbridge_result *result,
                       void *userdata)
{
    (void)request;
    (void)result;
    (void)userdata;
    CHECK(0 && "A rejected or destroyed request delivered a callback");
}

static DWORD WINAPI wrong_thread(void *data)
{
    filedialogbridge_request *out = NULL;
    CHECK(filedialogbridge_windows_start(parent, &options, unexpected, NULL, &out)
          == FILEDIALOGBRIDGE_WRONG_THREAD && out == NULL);
    CHECK(filedialogbridge_cancel(data) == FILEDIALOGBRIDGE_WRONG_THREAD);
    CHECK(filedialogbridge_destroy(data) == FILEDIALOGBRIDGE_WRONG_THREAD);
    return 0;
}

static void rejected(filedialogbridge_error expected, HWND window,
                     const filedialogbridge_options *config)
{
    filedialogbridge_request *out = pending;
    CHECK(filedialogbridge_windows_start(window, config, unexpected, NULL, &out) == expected);
    CHECK(out == NULL);
}

static BOOL close_parent;

static VOID CALLBACK when_modal(HWND window, UINT msg, UINT_PTR timer, DWORD time)
{
    (void)window;
    (void)msg;
    (void)time;
    if (IsWindowEnabled(parent)) {
        return;
    }
    CHECK(KillTimer(NULL, timer));
    if (close_parent) {
        CHECK(DestroyWindow(parent));
    } else {
        CHECK(filedialogbridge_cancel(pending) == FILEDIALOGBRIDGE_OK);
    }
    CHECK(callbacks == 0);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)));
    ui_thread = GetCurrentThreadId();
    parent = CreateWindowExW(0, L"Static", L"libfiledialogbridge Win32 test",
                            WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                            600, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    CHECK(parent != NULL);
    if (strcmp(argv[1], "queued-cancel") == 0) {
        const filedialogbridge_options invalid = {.kind = FILEDIALOGBRIDGE_SAVE, .allow_multiple = 1};
        rejected(FILEDIALOGBRIDGE_INVALID_PARENT, NULL, &options);
        rejected(FILEDIALOGBRIDGE_INVALID_ARGUMENT, parent, &invalid);
        CHECK(filedialogbridge_windows_start(parent, &options, unexpected, NULL, &pending)
              == FILEDIALOGBRIDGE_OK);
        rejected(FILEDIALOGBRIDGE_PARENT_BUSY, parent, &options);
        HANDLE worker = CreateThread(NULL, 0, wrong_thread, pending, 0, NULL);
        CHECK(worker != NULL && WaitForSingleObject(worker, 3000) == WAIT_OBJECT_0);
        CloseHandle(worker);
        CHECK(filedialogbridge_destroy(pending) == FILEDIALOGBRIDGE_OK);
        MSG queued;
        while (PeekMessageW(&queued, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&queued);
        }
        CHECK(filedialogbridge_windows_start(parent, &options, cancelled, NULL, &pending)
              == FILEDIALOGBRIDGE_OK);
        CHECK(filedialogbridge_cancel(pending) == FILEDIALOGBRIDGE_OK);
    } else {
        close_parent = strcmp(argv[1], "parent-close") == 0;
        CHECK(close_parent || strcmp(argv[1], "active-cancel") == 0);
        CHECK(filedialogbridge_windows_start(parent, &options, cancelled,
                                             close_parent ? NULL : &callbacks, &pending)
              == FILEDIALOGBRIDGE_OK);
        CHECK(SetTimer(NULL, 0, 30, when_modal) != 0);
    }
    CHECK(callbacks == 0);
    MSG message;
    BOOL next;
    while ((next = GetMessageW(&message, NULL, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    CHECK(next == 0);
    CHECK(callbacks == (strcmp(argv[1], "active-cancel") == 0 ? 2u : 1u));
    if (IsWindow(parent)) {
        DestroyWindow(parent);
    }
    CoUninitialize();
    return EXIT_SUCCESS;
}
