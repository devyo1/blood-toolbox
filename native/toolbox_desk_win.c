// The tray icon, shortcuts, and waiting for something to happen.
#include "toolbox_internal.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <string.h>

#pragma comment(linker, "/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup") // no console window
#define TRAY_MESSAGE (WM_APP + 1)
#define OPEN_MESSAGE (WM_APP + 2)
#define QUEUE 64
static HWND hidden;
static HICON icon;
static HANDLE only;
static UINT taskbar_created;
static ToolboxEvent queue[QUEUE];
static unsigned first, count;
static ULONG_PTR gdiplus;

HWND hidden_window(void) { return hidden; }

void push_event(int32_t kind, uint32_t surface, int32_t x, int32_t y) {
    // Only the newest pointer place matters.
    ToolboxEvent *last = count > 0 ? &queue[(first + count - 1) % QUEUE] : NULL;
    if (kind == TOOLBOX_MOVE && last != NULL && last->kind == TOOLBOX_MOVE && last->surface == (int32_t)surface) count--;
    if (count == QUEUE) return;
    queue[(first + count++) % QUEUE] = (ToolboxEvent){kind, (int32_t)surface, x, y};
}

void forget_events(void) {
    unsigned all = count, from = first;
    count = 0;
    for (unsigned i = 0; i < all; i++) {
        ToolboxEvent event = queue[(from + i) % QUEUE];
        if (event.kind >= TOOLBOX_QUIT) queue[(first + count++) % QUEUE] = event;
    }
}

HICON make_icon(int size) {
    void *image = NULL, *g = NULL;
    HICON made = NULL;
    if (GdipCreateBitmapFromScan0(size, size, 0, PIXELS_ARGB, NULL, &image) != 0) return NULL;
    if (GdipGetImageGraphicsContext(image, &g) == 0) {
        GdipSetSmoothingMode(g, 4);
        GdipSetPixelOffsetMode(g, 4);
        draw_logo(g, 0, 0, (float)size);
        GdipCreateHICONFromBitmap(image, &made);
    }
    if (g != NULL) GdipDeleteGraphics(g);
    GdipDisposeImage(image);
    return made;
}

static void tray(DWORD action) {
    NOTIFYICONDATAW data = {.cbSize = sizeof data, .hWnd = hidden, .uID = 1, .uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP, .uCallbackMessage = TRAY_MESSAGE, .hIcon = icon};
    lstrcpynW(data.szTip, L"Blood Toolbox", 128);
    Shell_NotifyIconW(action, &data);
}

// Questions, snips and Save As have loops of their own, which would hold up quitting.
static BOOL CALLBACK close_question(HWND window, LPARAM unused) {
    (void)unused;
    wchar_t name[32];
    if (IsWindowVisible(window) && GetClassNameW(window, name, 32) > 0 &&
        (lstrcmpW(name, L"BloodToolboxAsk") == 0 || lstrcmpW(name, L"BloodToolboxSnip") == 0 || lstrcmpW(name, L"#32770") == 0)) PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

static LRESULT CALLBACK hidden_proc(HWND window, UINT message, WPARAM wide, LPARAM value) {
    if (message == TRAY_MESSAGE) {
        if (value == WM_LBUTTONUP || value == WM_RBUTTONUP) push_event(TOOLBOX_OPEN, 0, 0, 0);
        return 0;
    }
    if (message == RECORDED_MESSAGE) { push_event(TOOLBOX_RECORDED, 0, (int32_t)wide, (int32_t)value); return 0; }
    if (message == SAVED_MESSAGE) { push_event(TOOLBOX_SAVED, 0, 0, (int32_t)value); return 0; }
    if (message == CHILD_MESSAGE) { push_event(TOOLBOX_CHILD, 0, (int32_t)wide, 0); return 0; }
    if (message == OPEN_MESSAGE) { push_event(TOOLBOX_OPEN, 0, 0, 0); return 0; }
    if (message == WM_HOTKEY) { push_event(TOOLBOX_HOTKEY, 0, (int32_t)wide, 0); return 0; }
    if (message == WM_CLOSE || (message == WM_ENDSESSION && wide)) {
        push_event(TOOLBOX_QUIT, 0, 0, 0);
        EnumThreadWindows(GetCurrentThreadId(), close_question, 0);
        return 0;
    }
    if (taskbar_created != 0 && message == taskbar_created) { tray(NIM_ADD); return 0; } // Explorer restarted
    return DefWindowProcW(window, message, wide, value);
}

int32_t blood_toolbox_start(void) {
    if (hidden != NULL) return TOOLBOX_INVALID;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    only = CreateMutexW(NULL, FALSE, L"Local\\BloodToolboxRunning");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"BloodToolboxHidden", NULL);
        if (other != NULL) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, OPEN_MESSAGE, 0, 0);
        }
        CloseHandle(only);
        only = NULL;
        return TOOLBOX_RUNNING;
    }
    GdiplusInput input = {1, NULL, FALSE, FALSE};
    if (GdiplusStartup(&gdiplus, &input, NULL) != 0) return TOOLBOX_FAILED;
    WNDCLASSW type = {.lpfnWndProc = hidden_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodToolboxHidden"};
    RegisterClassW(&type);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    // A real window, since message-only ones aren't told about Explorer or signing out.
    hidden = CreateWindowExW(WS_EX_TOOLWINDOW, type.lpszClassName, L"Blood Toolbox tray", WS_POPUP, 0, 0, 0, 0, NULL, NULL, type.hInstance, NULL);
    if (hidden == NULL) return TOOLBOX_FAILED;
    icon = make_icon(GetSystemMetrics(SM_CXSMICON));
    tray(NIM_ADD);
    return TOOLBOX_OK;
}

void blood_toolbox_stop(void) {
    if (hidden == NULL) return;
    blood_toolbox_outline(0, 0, 0, 0);
    for (uint32_t i = 0; i < SURFACES; i++) blood_toolbox_hide(i);
    blood_toolbox_record_wait();
    finish_saving();
    for (uint32_t i = 0; i < 3; i++) blood_toolbox_child_end(i);
    tray(NIM_DELETE);
    DestroyWindow(hidden);
    hidden = NULL;
    if (icon != NULL) DestroyIcon(icon);
    icon = NULL;
    if (only != NULL) CloseHandle(only);
    only = NULL;
}

int32_t blood_toolbox_hotkey(int32_t id, uint32_t modifiers, uint32_t key) {
    return RegisterHotKey(hidden, id, modifiers | MOD_NOREPEAT, key) ? TOOLBOX_OK : TOOLBOX_TAKEN;
}

void blood_toolbox_release(int32_t id) { UnregisterHotKey(hidden, id); }

int32_t blood_toolbox_next(int32_t timeout_ms, ToolboxEvent *out) {
    ULONGLONG end = GetTickCount64() + (timeout_ms > 0 ? (ULONGLONG)timeout_ms : 0);
    memset(out, 0, sizeof *out);
    // Timers are too coarse for smooth movement, so wait for the monitor instead.
    if (timeout_ms == 0 && FAILED(DwmFlush())) Sleep(10);
    while (true) {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (count > 0) {
            *out = queue[first];
            first = (first + 1) % QUEUE;
            count--;
            return TOOLBOX_OK;
        }
        DWORD wait = INFINITE;
        if (timeout_ms >= 0) {
            ULONGLONG now = GetTickCount64();
            if (now >= end) return TOOLBOX_OK;
            wait = (DWORD)(end - now);
        }
        MsgWaitForMultipleObjectsEx(0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

int32_t blood_toolbox_work_area(ToolboxArea *out, int32_t *scale) {
    POINT at = {0, 0};
    GetCursorPos(&at);
    MONITORINFO info = {.cbSize = sizeof info};
    HMONITOR monitor = MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(monitor, &info)) return TOOLBOX_FAILED;
    HDC screen = GetDC(NULL);
    *scale = GetDeviceCaps(screen, LOGPIXELSX) * 100 / 96;
    ReleaseDC(NULL, screen);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    typedef HRESULT(WINAPI * GetDpi)(HMONITOR, int, UINT *, UINT *);
    GetDpi get = shcore != NULL ? (GetDpi)(void *)GetProcAddress(shcore, "GetDpiForMonitor") : NULL;
    UINT x = 0, y = 0;
    if (get != NULL && SUCCEEDED(get(monitor, 0, &x, &y))) *scale = (int32_t)(x * 100 / 96);
    if (shcore != NULL) FreeLibrary(shcore);
    *out = (ToolboxArea){info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top};
    return TOOLBOX_OK;
}

static const wchar_t RUN[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", NAME[] = L"BloodToolbox";

int32_t blood_toolbox_autostart(uint32_t *on) {
    *on = RegGetValueW(HKEY_CURRENT_USER, RUN, NAME, RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
    return TOOLBOX_OK;
}

int32_t blood_toolbox_set_autostart(uint32_t on) {
    wchar_t path[1024], quoted[1030];
    if (!on) {
        LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, NAME);
        return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND ? TOOLBOX_OK : TOOLBOX_FAILED;
    }
    DWORD units = GetModuleFileNameW(NULL, path, 1024);
    if (units == 0 || units >= 1024) return TOOLBOX_FAILED;
    int len = wsprintfW(quoted, L"\"%s\"", path);
    return RegSetKeyValueW(HKEY_CURRENT_USER, RUN, NAME, REG_SZ, quoted, (DWORD)(len + 1) * sizeof(wchar_t)) == ERROR_SUCCESS ? TOOLBOX_OK : TOOLBOX_FAILED;
}
