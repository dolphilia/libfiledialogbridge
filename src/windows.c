#define COBJMACROS
#include <filedialogbridge/windows.h>
#include <commctrl.h>
#include <shobjidl.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "request.h"

enum { SHOW_DIALOG = WM_APP + 1 };

typedef struct {
    filedialogbridge_request handle;
    unsigned int references;
    DWORD thread;
    HWND parent;
    HWND receiver;
    IFileDialog *dialog;
    bool showing;
    bool started;
    bool multiple;
    filedialogbridge_kind kind;
    wchar_t *title;
    wchar_t *directory;
    wchar_t *filename;
    wchar_t *patterns;
    wchar_t *extension;
    filedialogbridge_result result;
    const char **paths;
} WinRequest;

static LRESULT CALLBACK parent_subclass(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
static LRESULT CALLBACK receiver_subclass(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

static void release(WinRequest *request)
{
    if (--request->references != 0) {
        return;
    }
    free(request->title);
    free(request->directory);
    free(request->filename);
    free(request->patterns);
    free(request->extension);
    free(request);
}

static filedialogbridge_error copy_wide(const char *utf8, wchar_t **out)
{
    if (!utf8) {
        return FILEDIALOGBRIDGE_OK;
    }
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (count == 0) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    wchar_t *wide = malloc((size_t)count * sizeof(*wide));
    if (!wide) {
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, count);
    *out = wide;
    return FILEDIALOGBRIDGE_OK;
}

static bool absolute_path(const wchar_t *path)
{
    if (!path || !path[0] || !path[1]) {
        return false;
    }
    if ((path[0] == L'\\' || path[0] == L'/') &&
        (path[1] == L'\\' || path[1] == L'/')) {
        const wchar_t *separator = wcspbrk(path + 2, L"\\/");
        return separator && separator != path + 2 && separator[1] &&
               separator[1] != L'\\' && separator[1] != L'/';
    }
    wchar_t letter = path[0];
    return ((letter >= L'A' && letter <= L'Z') || (letter >= L'a' && letter <= L'z')) &&
           path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

static bool valid_suffix(const wchar_t *suffix)
{
    if (!*suffix || wcspbrk(suffix, L"./\\:<>|\"*?;[]")) {
        return false;
    }
    for (; *suffix; ++suffix) {
        if (iswspace(*suffix) || iswcntrl(*suffix)) {
            return false;
        }
    }
    return true;
}

static filedialogbridge_error append_filter(WinRequest *request, size_t *used, const char *value)
{
    wchar_t *suffix = NULL;
    if (!value) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    filedialogbridge_error error = copy_wide(value[0] == '.' ? value + 1 : value, &suffix);
    if (error != FILEDIALOGBRIDGE_OK) {
        return error;
    }
    if (!valid_suffix(suffix)) {
        free(suffix);
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    size_t length = wcslen(suffix);
    size_t capacity = SIZE_MAX / sizeof(wchar_t);
    if (length > capacity - 4 || *used > capacity - length - 4) {
        free(suffix);
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    wchar_t *patterns = realloc(request->patterns, (*used + length + 4) * sizeof(*patterns));
    if (!patterns) {
        free(suffix);
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    request->patterns = patterns;
    if (*used) {
        patterns[(*used)++] = L';';
    }
    patterns[(*used)++] = L'*';
    patterns[(*used)++] = L'.';
    memcpy(patterns + *used, suffix, (length + 1) * sizeof(*suffix));
    *used += length;
    if (!request->extension) {
        request->extension = suffix;
    } else {
        free(suffix);
    }
    return FILEDIALOGBRIDGE_OK;
}

static filedialogbridge_error prepare(WinRequest *request, const filedialogbridge_options *options)
{
    const char *values[] = {options->title, options->initial_directory, options->default_filename};
    wchar_t **copies[] = {&request->title, &request->directory, &request->filename};
    for (size_t i = 0; i < sizeof(values) / sizeof(*values); ++i) {
        filedialogbridge_error error = copy_wide(values[i], copies[i]);
        if (error != FILEDIALOGBRIDGE_OK) {
            return error;
        }
    }
    if (request->directory && !absolute_path(request->directory)) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    const wchar_t *name = request->filename;
    if (name && (!*name || wcspbrk(name, L"/\\:<>|\"*?") ||
                 wcscmp(name, L".") == 0 || wcscmp(name, L"..") == 0)) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    size_t used = 0;
    for (size_t i = 0; i < options->extension_count; ++i) {
        filedialogbridge_error error = append_filter(request, &used, options->extensions[i]);
        if (error != FILEDIALOGBRIDGE_OK) {
            return error;
        }
    }
    request->kind = options->kind;
    request->multiple = options->allow_multiple != 0;
    return FILEDIALOGBRIDGE_OK;
}

static HRESULT configure(WinRequest *request)
{
    bool open = request->kind == FILEDIALOGBRIDGE_OPEN;
    HRESULT hr = CoCreateInstance(open ? &CLSID_FileOpenDialog : &CLSID_FileSaveDialog,
                                  NULL, CLSCTX_INPROC_SERVER,
                                  open ? &IID_IFileOpenDialog : &IID_IFileSaveDialog,
                                  (void **)&request->dialog);
    if (FAILED(hr)) {
        return hr;
    }

    IFileDialog *dialog = request->dialog;
    FILEOPENDIALOGOPTIONS flags;
    hr = IFileDialog_GetOptions(dialog, &flags);
    if (FAILED(hr)) {
        return hr;
    }
    flags |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR |
             (open ? FOS_FILEMUSTEXIST : FOS_OVERWRITEPROMPT);
    if (request->multiple) {
        flags |= FOS_ALLOWMULTISELECT;
    }
    hr = IFileDialog_SetOptions(dialog, flags);
    if (SUCCEEDED(hr) && request->title) {
        hr = IFileDialog_SetTitle(dialog, request->title);
    }
    if (SUCCEEDED(hr) && request->patterns) {
        const COMDLG_FILTERSPEC filter = {L"Supported files", request->patterns};
        hr = IFileDialog_SetFileTypes(dialog, 1, &filter);
        if (SUCCEEDED(hr) && !open) {
            hr = IFileDialog_SetDefaultExtension(dialog, request->extension);
        }
    }
    if (SUCCEEDED(hr) && request->filename) {
        hr = IFileDialog_SetFileName(dialog, request->filename);
    }
    if (SUCCEEDED(hr) && request->directory) {
        IShellItem *folder = NULL;
        if (SUCCEEDED(SHCreateItemFromParsingName(request->directory, NULL,
                                                 &IID_IShellItem, (void **)&folder))) {
            IFileDialog_SetFolder(dialog, folder);
            IShellItem_Release(folder);
        }
    }
    return hr;
}

static void free_paths(WinRequest *request)
{
    for (size_t i = 0; i < request->result.path_count; ++i) {
        free((void *)request->paths[i]);
    }
    free(request->paths);
    request->paths = NULL;
    request->result.paths = NULL;
    request->result.path_count = 0;
}

static filedialogbridge_error append_path(WinRequest *request, IShellItem *item)
{
    PWSTR path = NULL;
    if (FAILED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)) ||
        !absolute_path(path)) {
        CoTaskMemFree(path);
        return FILEDIALOGBRIDGE_INVALID_RESULT;
    }
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    if (count == 0) {
        CoTaskMemFree(path);
        return FILEDIALOGBRIDGE_INVALID_RESULT;
    }
    char *utf8 = malloc((size_t)count);
    if (!utf8) {
        CoTaskMemFree(path);
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, utf8, count, NULL, NULL);
    CoTaskMemFree(path);
    request->paths[request->result.path_count++] = utf8;
    return FILEDIALOGBRIDGE_OK;
}

static filedialogbridge_error collect_paths(WinRequest *request)
{
    IShellItemArray *items = NULL;
    DWORD count = 1;
    if (request->multiple) {
        IFileOpenDialog *open = (IFileOpenDialog *)request->dialog;
        if (FAILED(IFileOpenDialog_GetResults(open, &items))) {
            return FILEDIALOGBRIDGE_INVALID_RESULT;
        }
        if (FAILED(IShellItemArray_GetCount(items, &count)) || count == 0) {
            IShellItemArray_Release(items);
            return FILEDIALOGBRIDGE_INVALID_RESULT;
        }
    }
    request->paths = calloc(count, sizeof(*request->paths));
    filedialogbridge_error error = request->paths ? FILEDIALOGBRIDGE_OK : FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    for (DWORD i = 0; i < count && error == FILEDIALOGBRIDGE_OK; ++i) {
        IShellItem *item = NULL;
        HRESULT hr = items ? IShellItemArray_GetItemAt(items, i, &item)
                           : IFileDialog_GetResult(request->dialog, &item);
        if (FAILED(hr)) {
            error = FILEDIALOGBRIDGE_INVALID_RESULT;
        } else {
            error = append_path(request, item);
            IShellItem_Release(item);
        }
    }
    if (items) {
        IShellItemArray_Release(items);
    }
    request->result.paths = request->paths;
    return error;
}

static void detach_parent(WinRequest *request)
{
    if (request->parent) {
        RemoveWindowSubclass(request->parent, parent_subclass, 0);
        request->parent = NULL;
    }
}

static void destroy_receiver(WinRequest *request)
{
    RemoveWindowSubclass(request->receiver, receiver_subclass, 0);
    DestroyWindow(request->receiver);
    request->receiver = NULL;
}

static void cancel(WinRequest *request)
{
    if (fdb_request_commit(&request->handle)) {
        request->result.status = FILEDIALOGBRIDGE_CANCELLED;
        if (request->showing) {
            IFileDialog_Close(request->dialog, HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }
    }
}

static LRESULT CALLBACK parent_subclass(HWND window, UINT message, WPARAM wp, LPARAM lp,
                                        UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    WinRequest *request = (WinRequest *)data;
    if (message == WM_DESTROY || message == WM_NCDESTROY) {
        detach_parent(request);
        cancel(request);
    }
    return DefSubclassProc(window, message, wp, lp);
}

static void show(WinRequest *request)
{
    HRESULT hr = configure(request);
    if (SUCCEEDED(hr) && request->handle.pending) {
        request->showing = true;
        hr = IFileDialog_Show(request->dialog, request->parent);
        request->showing = false;
    }
    if (!fdb_request_commit(&request->handle)) {
        return;
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        request->result.status = FILEDIALOGBRIDGE_CANCELLED;
    } else if (FAILED(hr)) {
        request->result.error = hr == E_OUTOFMEMORY ? FILEDIALOGBRIDGE_OUT_OF_MEMORY
                                                    : FILEDIALOGBRIDGE_PLATFORM_ERROR;
    } else {
        request->result.error = collect_paths(request);
    }
    if (request->result.error != FILEDIALOGBRIDGE_OK) {
        request->result.status = FILEDIALOGBRIDGE_FAILED;
        free_paths(request);
    }
}

static LRESULT CALLBACK receiver_subclass(HWND window, UINT message, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    WinRequest *request = (WinRequest *)data;
    if (message != SHOW_DIALOG) {
        return DefSubclassProc(window, message, wp, lp);
    }
    if (request->started) {
        return 0;
    }
    request->started = true;
    if (request->handle.pending) {
        if (IsWindowVisible(request->parent) && !IsIconic(request->parent)) {
            show(request);
        } else {
            cancel(request);
        }
    }
    if (request->dialog) {
        IFileDialog_Release(request->dialog);
        request->dialog = NULL;
    }
    detach_parent(request);
    destroy_receiver(request);

    fdb_request_notify(&request->handle, &request->result);
    free_paths(request);
    release(request);
    return 0;
}

filedialogbridge_error filedialogbridge_windows_start(HWND parent,
                                                      const filedialogbridge_options *options,
                                                      filedialogbridge_callback callback,
                                                      void *userdata,
                                                      filedialogbridge_request **out_request)
{
    if (out_request) {
        *out_request = NULL;
    }
    if (!fdb_options_valid_shape(options) || !callback || !out_request) {
        return FILEDIALOGBRIDGE_INVALID_ARGUMENT;
    }
    DWORD process = 0;
    DWORD thread = GetWindowThreadProcessId(parent, &process);
    if (thread == 0 || process != GetCurrentProcessId()) {
        return FILEDIALOGBRIDGE_INVALID_PARENT;
    }
    if (thread != GetCurrentThreadId()) {
        return FILEDIALOGBRIDGE_WRONG_THREAD;
    }
    if (!IsWindowVisible(parent) || IsIconic(parent) || GetAncestor(parent, GA_ROOT) != parent) {
        return FILEDIALOGBRIDGE_INVALID_PARENT;
    }
    DWORD_PTR data;
    if (GetWindowSubclass(parent, parent_subclass, 0, &data) || !IsWindowEnabled(parent)) {
        return FILEDIALOGBRIDGE_PARENT_BUSY;
    }
    APTTYPE apartment;
    APTTYPEQUALIFIER qualifier;
    if (FAILED(CoGetApartmentType(&apartment, &qualifier)) ||
        (apartment != APTTYPE_STA && apartment != APTTYPE_MAINSTA)) {
        return FILEDIALOGBRIDGE_PLATFORM_ERROR;
    }

    WinRequest *request = calloc(1, sizeof(*request));
    if (!request) {
        return FILEDIALOGBRIDGE_OUT_OF_MEMORY;
    }
    request->references = 1;
    filedialogbridge_error error = prepare(request, options);
    if (error != FILEDIALOGBRIDGE_OK) {
        release(request);
        return error;
    }
    request->thread = thread;
    request->handle = (filedialogbridge_request){
        .platform = request, .pending = true, .callback = callback, .userdata = userdata,
    };
    HWND receiver = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0,
                                    HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    if (!receiver || !SetWindowSubclass(receiver, receiver_subclass, 0, (DWORD_PTR)request) ||
        !SetWindowSubclass(parent, parent_subclass, 0, (DWORD_PTR)request)) {
        if (receiver) {
            DestroyWindow(receiver);
        }
        release(request);
        return FILEDIALOGBRIDGE_PLATFORM_ERROR;
    }
    request->parent = parent;
    request->receiver = receiver;
    if (!PostMessageW(receiver, SHOW_DIALOG, 0, 0)) {
        detach_parent(request);
        destroy_receiver(request);
        release(request);
        return FILEDIALOGBRIDGE_PLATFORM_ERROR;
    }
    ++request->references;
    *out_request = &request->handle;
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_cancel(filedialogbridge_request *handle)
{
    if (handle) {
        WinRequest *request = handle->platform;
        if (request->thread != GetCurrentThreadId()) {
            return FILEDIALOGBRIDGE_WRONG_THREAD;
        }
        cancel(request);
    }
    return FILEDIALOGBRIDGE_OK;
}

filedialogbridge_error filedialogbridge_destroy(filedialogbridge_request *handle)
{
    if (handle) {
        WinRequest *request = handle->platform;
        if (request->thread != GetCurrentThreadId()) {
            return FILEDIALOGBRIDGE_WRONG_THREAD;
        }
        fdb_request_suppress(handle);
        cancel(request);
        if (!request->started) {
            detach_parent(request);
            destroy_receiver(request);
            release(request);
        }
        release(request);
    }
    return FILEDIALOGBRIDGE_OK;
}
