// What a recording can listen to: microphones, and the programs that play sound. Also lists webcams.
// Listing one never turns it on.
#define COBJMACROS
#include "toolbox_internal.h"
#include <audiopolicy.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mmdeviceapi.h>
#include <stdlib.h>
#include <tlhelp32.h>

// The Windows libraries don't hold these.
static const GUID DEVICES = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID DEVICES_IID = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID CLIENT_IID = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID MANAGER_IID = {0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
static const GUID CONTROL_IID = {0xBFB7FF88, 0x7239, 0x4FC9, {0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D}};
static const GUID HANDLER_IID = {0x41D949AB, 0x9862, 0x444A, {0x80, 0xF6, 0xC2, 0x61, 0x33, 0x4D, 0xA5, 0xEB}};
static const GUID AGILE_IID = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};
static const GUID UNKNOWN_IID = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const PROPERTYKEY NAME_KEY = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

#define MOST 14
typedef struct List { uint8_t *out; size_t room; uint64_t used; int count; wchar_t ids[MOST][260]; } List;

// Each is its id and its name, and both end in the character 31.
static void add(List *list, const wchar_t *id, const wchar_t *name) {
    char text[1600];
    if (list->count == MOST || *id == 0 || wcslen(id) > 259) return;
    for (int i = 0; i < list->count; i++) if (_wcsicmp(list->ids[i], id) == 0) return;
    int a = WideCharToMultiByte(CP_UTF8, 0, id, -1, text, 800, NULL, NULL);
    int b = a > 0 ? WideCharToMultiByte(CP_UTF8, 0, *name ? name : id, -1, text + a, (int)sizeof text - a, NULL, NULL) : 0;
    if (b <= 0 || list->used + (uint64_t)(a + b) > list->room) return;
    for (int i = 0; i < a + b; i++) if ((unsigned char)text[i] < 32) text[i] = i == a - 1 || i == a + b - 1 ? 31 : ' ';
    memcpy(list->out + list->used, text, (size_t)(a + b));
    list->used += (uint64_t)(a + b);
    wcscpy(list->ids[list->count++], id);
}

static void add_microphones(List *list) {
    IMMDeviceEnumerator *all = NULL;
    IMMDeviceCollection *found = NULL;
    UINT count = 0;
    if (FAILED(CoCreateInstance(&DEVICES, NULL, CLSCTX_ALL, &DEVICES_IID, (void **)&all))) return;
    if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(all, eCapture, DEVICE_STATE_ACTIVE, &found))) {
        IMMDeviceCollection_GetCount(found, &count);
        for (UINT i = 0; i < count; i++) {
            IMMDevice *device = NULL;
            IPropertyStore *store = NULL;
            LPWSTR id = NULL;
            PROPVARIANT name = {0};
            if (FAILED(IMMDeviceCollection_Item(found, i, &device))) continue;
            if (SUCCEEDED(IMMDevice_GetId(device, &id)) && SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &store))
                && SUCCEEDED(IPropertyStore_GetValue(store, &NAME_KEY, &name)) && name.vt == VT_LPWSTR) add(list, id, name.pwszVal);
            PropVariantClear(&name);
            if (store != NULL) IPropertyStore_Release(store);
            CoTaskMemFree(id);
            IMMDevice_Release(device);
        }
        IMMDeviceCollection_Release(found);
    }
    IMMDeviceEnumerator_Release(all);
}

// A program by its file name, with the name its maker gave it.
static void add_program(List *list, DWORD pid) {
    wchar_t path[1024], name[256] = L"";
    DWORD size = 1024;
    if (pid == 0 || pid == GetCurrentProcessId()) return;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == NULL) return;
    bool ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    const wchar_t *file = ok ? wcsrchr(path, L'\\') : NULL;
    if (file == NULL) return;
    file++;
    static const wchar_t *const system[] = {L"explorer.exe", L"ApplicationFrameHost.exe", L"svchost.exe", L"ShellExperienceHost.exe", L"SearchApp.exe", L"TextInputHost.exe", L"SystemSettings.exe", L"rundll32.exe"};
    for (size_t i = 0; i < sizeof system / sizeof *system; i++) if (_wcsicmp(file, system[i]) == 0) return;
    size = GetFileVersionInfoSizeW(path, NULL);
    void *info = size > 0 ? malloc(size) : NULL;
    if (info != NULL && GetFileVersionInfoW(path, 0, size, info)) {
        struct { WORD language, page; } *languages;
        wchar_t *text, key[64];
        UINT length;
        if (VerQueryValueW(info, L"\\VarFileInfo\\Translation", (void **)&languages, &length) && length >= 4) {
            wsprintfW(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", languages->language, languages->page);
            if (VerQueryValueW(info, key, (void **)&text, &length) && length > 1) wcsncpy(name, text, 255);
        }
    }
    free(info);
    const wchar_t *from = name;
    while (*from == L' ') from++;
    if (*from == 0) { // its file name without the ending
        wcsncpy(name, file, 255);
        wchar_t *end = wcsrchr(name, L'.');
        if (end != NULL) *end = 0;
        from = name;
    }
    add(list, file, from);
}

static BOOL CALLBACK add_window(HWND window, LPARAM given) {
    DWORD pid = 0, cloaked = 0;
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) != NULL || GetWindowTextLengthW(window) == 0 || GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
    GetWindowThreadProcessId(window, &pid);
    add_program((List *)given, pid);
    return TRUE;
}

// Those that play sound come first, then the other open ones.
static void add_programs(List *list) {
    IMMDeviceEnumerator *all = NULL;
    IMMDeviceCollection *found = NULL;
    UINT count = 0;
    if (SUCCEEDED(CoCreateInstance(&DEVICES, NULL, CLSCTX_ALL, &DEVICES_IID, (void **)&all)) && SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(all, eRender, DEVICE_STATE_ACTIVE, &found))) {
        IMMDeviceCollection_GetCount(found, &count);
        for (UINT i = 0; i < count; i++) {
            IMMDevice *device = NULL;
            IAudioSessionManager2 *manager = NULL;
            IAudioSessionEnumerator *sessions = NULL;
            int many = 0;
            if (FAILED(IMMDeviceCollection_Item(found, i, &device))) continue;
            if (SUCCEEDED(IMMDevice_Activate(device, &MANAGER_IID, CLSCTX_ALL, NULL, (void **)&manager)) && SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(manager, &sessions))) IAudioSessionEnumerator_GetCount(sessions, &many);
            for (int j = 0; j < many; j++) {
                IAudioSessionControl *session = NULL;
                IAudioSessionControl2 *more = NULL;
                DWORD pid = 0;
                if (FAILED(IAudioSessionEnumerator_GetSession(sessions, j, &session))) continue;
                if (SUCCEEDED(IAudioSessionControl_QueryInterface(session, &CONTROL_IID, (void **)&more))) {
                    if (IAudioSessionControl2_IsSystemSoundsSession(more) != S_OK && SUCCEEDED(IAudioSessionControl2_GetProcessId(more, &pid))) add_program(list, pid);
                    IAudioSessionControl2_Release(more);
                }
                IAudioSessionControl_Release(session);
            }
            if (sessions != NULL) IAudioSessionEnumerator_Release(sessions);
            if (manager != NULL) IAudioSessionManager2_Release(manager);
            IMMDevice_Release(device);
        }
    }
    if (found != NULL) IMMDeviceCollection_Release(found);
    if (all != NULL) IMMDeviceEnumerator_Release(all);
    EnumWindows(add_window, (LPARAM)list);
}

static void add_webcams(List *list) {
    IMFAttributes *how = NULL;
    IMFActivate **found = NULL;
    UINT32 count = 0;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return;
    if (SUCCEEDED(MFCreateAttributes(&how, 1))) {
        IMFAttributes_SetGUID(how, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (SUCCEEDED(MFEnumDeviceSources(how, &found, &count))) {
            for (UINT32 i = 0; i < count; i++) {
                LPWSTR id = NULL, name = NULL;
                UINT32 length;
                if (SUCCEEDED(IMFActivate_GetAllocatedString(found[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &id, &length))
                    && SUCCEEDED(IMFActivate_GetAllocatedString(found[i], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length))) add(list, id, name);
                CoTaskMemFree(id);
                CoTaskMemFree(name);
                IMFActivate_Release(found[i]);
            }
            CoTaskMemFree(found);
        }
        IMFAttributes_Release(how);
    }
    MFShutdown();
}

int32_t blood_toolbox_sources(uint32_t kind, uint8_t *out, size_t room, uint64_t *used) {
    List *list = calloc(1, sizeof *list);
    *used = 0;
    if (list == NULL) return TOOLBOX_NO_MEMORY;
    list->out = out;
    list->room = room;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (kind == 0) add_microphones(list); else if (kind == 1) add_programs(list); else if (kind == 2) add_webcams(list);
    if (SUCCEEDED(com)) CoUninitialize();
    *used = list->used;
    free(list);
    return kind > 2 ? TOOLBOX_INVALID : TOOLBOX_OK;
}

// The processes of a program that weren't started by itself. The sound of the ones below comes along.
int program_processes(const wchar_t *file, DWORD *pids, int room) {
    PROCESSENTRY32W entry = {.dwSize = sizeof entry};
    struct { DWORD pid, parent; } own[256];
    int count = 0, out = 0;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return 0;
    for (BOOL more = Process32FirstW(all, &entry); more && count < 256; more = Process32NextW(all, &entry)) {
        if (_wcsicmp(entry.szExeFile, file) != 0) continue;
        own[count].pid = entry.th32ProcessID;
        own[count++].parent = entry.th32ParentProcessID;
    }
    CloseHandle(all);
    for (int i = 0; i < count && out < room; i++) {
        bool below = false;
        for (int j = 0; j < count; j++) below |= j != i && own[j].pid == own[i].parent;
        if (!below) pids[out++] = own[i].pid;
    }
    return out;
}

static HANDLE activated;
static HRESULT STDMETHODCALLTYPE handler_query(IActivateAudioInterfaceCompletionHandler *self, REFIID id, void **out) {
    bool known = IsEqualGUID(id, &HANDLER_IID) || IsEqualGUID(id, &AGILE_IID) || IsEqualGUID(id, &UNKNOWN_IID);
    *out = known ? self : NULL;
    return known ? S_OK : E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE handler_count(IActivateAudioInterfaceCompletionHandler *self) { (void)self; return 1; } // it's never freed
static HRESULT STDMETHODCALLTYPE handler_done(IActivateAudioInterfaceCompletionHandler *self, IActivateAudioInterfaceAsyncOperation *operation) {
    (void)self;
    (void)operation;
    SetEvent(activated);
    return S_OK;
}

// What a process and the ones it started play, and nothing else. Works from Windows 10 2004 on.
HRESULT open_process_sound(DWORD pid, IAudioClient **out) {
    static IActivateAudioInterfaceCompletionHandlerVtbl calls = {handler_query, handler_count, handler_count, handler_done};
    static IActivateAudioInterfaceCompletionHandler handler = {&calls};
    struct { DWORD type, pid, mode; } wanted = {1, pid, 0}; // process loopback, with the ones below
    PROPVARIANT given = {0};
    IActivateAudioInterfaceAsyncOperation *operation = NULL;
    IUnknown *found = NULL;
    *out = NULL;
    if (activated == NULL) activated = CreateEventW(NULL, FALSE, FALSE, NULL);
    ResetEvent(activated);
    given.vt = VT_BLOB;
    given.blob.cbSize = sizeof wanted;
    given.blob.pBlobData = (BYTE *)&wanted;
    HRESULT result = E_FAIL, hr = ActivateAudioInterfaceAsync(L"VAD\\Process_Loopback", &CLIENT_IID, &given, &handler, &operation);
    if (FAILED(hr)) return hr;
    if (WaitForSingleObject(activated, 3000) == WAIT_OBJECT_0) hr = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &result, &found); else hr = E_FAIL;
    IActivateAudioInterfaceAsyncOperation_Release(operation);
    if (SUCCEEDED(hr)) hr = result;
    if (SUCCEEDED(hr) && found != NULL) *out = (IAudioClient *)found;
    return *out != NULL ? S_OK : FAILED(hr) ? hr : E_FAIL;
}
