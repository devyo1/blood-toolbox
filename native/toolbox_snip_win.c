// Freezes the screen and lets the user drag an area, click a window, or pick a pixel.
#include "toolbox_internal.h"
#include <dwmapi.h>
#include <stdio.h>
#include <windowsx.h>

typedef struct Snip {
    HWND window;
    Dib bright, dim;
    RECT desk, hot; // hot is the window or monitor under the pointer
    POINT from, at;
    bool pixel, whole, pressed, done, chosen; // whole: only windows, no dragging
    RECT places[256];
    int count;
    // While choosing what to record there is a bar with buttons at the top of the pointer's monitor.
    bool film;
    uint32_t parts; // 1 what the speakers play, 4 the microphone, 128 the webcam
    bool webcam; // whether that has a button
    RECT bar;
    int scale, over, held; // the button under the pointer, and the one that is down; ELSEWHERE is the rest of the bar
} Snip;
enum { NO_BUTTON, WHOLE, SPEAKERS, MICROPHONE, WEBCAM, CLOSE, ELSEWHERE };
static Snip snip;
static uint8_t *chosen_pixels;
static size_t chosen_len;

static BOOL CALLBACK add_place(HWND window, LPARAM unused) {
    (void)unused;
    DWORD cloaked = 0, pid = 0;
    RECT area;
    wchar_t name[64] = L"";
    LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    GetWindowThreadProcessId(window, &pid);
    if (snip.count == 256) return FALSE;
    if (!IsWindowVisible(window) || IsIconic(window) || pid == GetCurrentProcessId() || ((style & WS_EX_TRANSPARENT) && (style & WS_EX_LAYERED))) return TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
    GetClassNameW(window, name, 64);
    if (wcscmp(name, L"Progman") == 0 || wcscmp(name, L"WorkerW") == 0) return TRUE; // the desktop itself
    // Without the invisible border that windows have for resizing.
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &area, sizeof area)) && !GetWindowRect(window, &area)) return TRUE;
    if (IntersectRect(&area, &area, &snip.desk) && area.right - area.left > 8 && area.bottom - area.top > 8) snip.places[snip.count++] = area;
    return TRUE;
}

static RECT monitor_at(POINT at) {
    MONITORINFO info = {.cbSize = sizeof info};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info);
    return info.rcMonitor;
}

static RECT place_at(POINT at) {
    for (int i = 0; i < snip.count; i++) if (PtInRect(&snip.places[i], at)) return snip.places[i];
    return monitor_at(at);
}

static int scaled(int size) { return size * snip.scale / 100; }

static RECT bar_area(void) {
    RECT m = monitor_at(snip.at);
    int w = scaled(snip.webcam ? 694 : 590), left = (m.left + m.right - w) / 2, top = m.top + scaled(28);
    return (RECT){left, top, left + w, top + scaled(48)};
}

static RECT button_area(int button) {
    static const int from[] = {0, 214, 340, 426, 546, 548}, wide[] = {0, 112, 80, 114, 98, 30};
    int left = snip.bar.left + scaled(from[button] + (button == CLOSE && snip.webcam ? 104 : 0)), top = snip.bar.top + scaled(9);
    return (RECT){left, top, left + scaled(wide[button]), top + scaled(30)};
}

static int button_at(POINT at) {
    if (!snip.film || !PtInRect(&snip.bar, at)) return NO_BUTTON;
    for (int i = WHOLE; i <= CLOSE; i++) {
        RECT r = button_area(i);
        if (PtInRect(&r, at) && (i != WEBCAM || snip.webcam)) return i;
    }
    return ELSEWHERE;
}

static bool dragging(void) { return !snip.whole && snip.pressed && (abs(snip.at.x - snip.from.x) > 3 || abs(snip.at.y - snip.from.y) > 3); }

static RECT current(void) {
    if (snip.pixel) return (RECT){snip.at.x, snip.at.y, snip.at.x + 1, snip.at.y + 1};
    if (!dragging()) return snip.hot;
    // Both end pixels belong to it.
    RECT r = {min(snip.from.x, snip.at.x), min(snip.from.y, snip.at.y), max(snip.from.x, snip.at.x) + 1, max(snip.from.y, snip.at.y) + 1};
    return r;
}

static uint32_t pixel_at(POINT at) { return snip.bright.bits[(at.y - snip.desk.top) * snip.bright.width + (at.x - snip.desk.left)] & 0xFFFFFF; }

// In window coordinates.
static RECT chip_area(RECT sel) {
    RECT monitor = {0, 0, 0, 0};
    MONITORINFO info = {.cbSize = sizeof info};
    if (GetMonitorInfoW(MonitorFromPoint(snip.at, MONITOR_DEFAULTTONEAREST), &info)) monitor = info.rcMonitor;
    int w = 118, h = 28, x = sel.left, y = sel.top - h - 8;
    if (snip.pixel) {
        w = 150; h = 190; x = snip.at.x + 22; y = snip.at.y + 22;
        if (x + w > monitor.right) x = snip.at.x - 22 - w;
        if (y + h > monitor.bottom) y = snip.at.y - 22 - h;
    } else {
        if (y < monitor.top) y = sel.top + 8;
        if (x < monitor.left) x = monitor.left + 8;
        if (x + w > monitor.right) x = monitor.right - w - 8;
    }
    return (RECT){x - snip.desk.left, y - snip.desk.top, x - snip.desk.left + w, y - snip.desk.top + h};
}

static void fill(HDC dc, int x, int y, int w, int h, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &(RECT){x, y, x + w, y + h}, GetStockObject(DC_BRUSH));
}

static void draw_chip(HDC dc, RECT box, RECT sel) {
    void *g = NULL, *path = NULL, *brush = NULL, *pen = NULL;
    wchar_t words[64];
    float x = (float)box.left, y = (float)box.top, w = (float)(box.right - box.left), h = (float)(box.bottom - box.top);
    if (GdipCreateFromHDC(dc, &g) != 0) return;
    GdipSetSmoothingMode(g, 4);
    if (GdipCreatePath(0, &path) == 0 && GdipCreateSolidFill(0xF2141519, &brush) == 0 && GdipCreatePen1(0xFF3A2529, 1, 2, &pen) == 0) {
        round_box(path, x + .5f, y + .5f, w - 1, h - 1, snip.pixel ? 12.f : 9.f);
        GdipFillPath(g, brush, path);
        GdipDrawPath(g, pen, path);
    }
    if (pen != NULL) GdipDeletePen(pen);
    if (brush != NULL) GdipDeleteBrush(brush);
    if (path != NULL) GdipDeletePath(path);
    GdipDeleteGraphics(g);
    if (!snip.pixel) {
        swprintf(words, 64, L"%ld \u00D7 %ld", sel.right - sel.left, sel.bottom - sel.top);
        draw_words(dc, words, (int)wcslen(words), box, 13, true, 1, RGB(255, 255, 255));
    } else {
        // 15 by 15 pixels, nine times as large, with the chosen one framed.
        int left = box.left + 7, top = box.top + 7;
        SetStretchBltMode(dc, COLORONCOLOR);
        fill(dc, left, top, 135, 135, RGB(20, 21, 25));
        StretchBlt(dc, left, top, 135, 135, snip.bright.dc, snip.at.x - snip.desk.left - 7, snip.at.y - snip.desk.top - 7, 15, 15, SRCCOPY);
        SetDCBrushColor(dc, RGB(255, 59, 74));
        for (int i = 0; i < 2; i++) FrameRect(dc, &(RECT){left + 63 - i - 1, top + 63 - i - 1, left + 73 + i, top + 73 + i}, GetStockObject(DC_BRUSH));
        uint32_t c = pixel_at(snip.at);
        fill(dc, box.left + 10, box.top + 152, 18, 18, RGB(c >> 16, c >> 8 & 255, c & 255));
        swprintf(words, 64, L"#%06X", c);
        draw_words(dc, words, 7, (RECT){box.left + 36, box.top + 145, box.right - 6, box.top + 167}, 15, true, 0, RGB(255, 255, 255));
        swprintf(words, 64, L"%u, %u, %u", c >> 16, c >> 8 & 255, c & 255);
        draw_words(dc, words, (int)wcslen(words), (RECT){box.left + 36, box.top + 165, box.right - 6, box.top + 183}, 12, false, 0, RGB(154, 156, 166));
    }
}

static void shape(void *g, RECT r, float radius, uint32_t color, uint32_t line) {
    void *path = NULL, *brush = NULL, *pen = NULL;
    if (GdipCreatePath(0, &path) != 0) return;
    round_box(path, (float)r.left + .5f, (float)r.top + .5f, (float)(r.right - r.left) - 1, (float)(r.bottom - r.top) - 1, radius);
    if (GdipCreateSolidFill(color, &brush) == 0) { GdipFillPath(g, brush, path); GdipDeleteBrush(brush); }
    if (GdipCreatePen1(line, 1, 2, &pen) == 0) { GdipDrawPath(g, pen, path); GdipDeletePen(pen); }
    GdipDeletePath(path);
}

static void draw_bar(HDC dc) {
    static const wchar_t *const words[] = {L"", L"Full screen", L"Sound", L"Microphone", L"Webcam", L""};
    void *g = NULL, *pen = NULL, *path = NULL;
    RECT bar = snip.bar;
    OffsetRect(&bar, -snip.desk.left, -snip.desk.top);
    if (GdipCreateFromHDC(dc, &g) != 0) return;
    GdipSetSmoothingMode(g, 4);
    GdipSetPixelOffsetMode(g, 4);
    shape(g, bar, (float)scaled(14), 0xFF17181C, 0xFF3A3C44);
    for (int i = WHOLE; i <= CLOSE; i++) {
        if (i == WEBCAM && !snip.webcam) continue;
        RECT r = button_area(i);
        bool lit = snip.over == i && (snip.held == NO_BUTTON || snip.held == i), down = lit && snip.held == i;
        bool on = (i == SPEAKERS && snip.parts & 1) || (i == MICROPHONE && snip.parts & 4) || (i == WEBCAM && snip.parts & 128);
        OffsetRect(&r, -snip.desk.left, -snip.desk.top);
        if (i == WHOLE) shape(g, r, (float)scaled(8), down ? 0xFFB80D22 : lit ? 0xFFFF4B59 : 0xFFE02A3C, 0xFFFF6673);
        else if (i != CLOSE || lit) shape(g, r, (float)scaled(8), on ? (lit ? 0xFF4A252C : 0xFF3A2026) : lit ? 0xFF34303A : 0xFF24262C, on ? 0xFFB03040 : 0xFF3A3C44);
        if (i == SPEAKERS || i == MICROPHONE || i == WEBCAM) { // a light that is on or off
            int size = scaled(8), left = r.left + scaled(12), top = (r.top + r.bottom - size) / 2;
            shape(g, (RECT){left, top, left + size, top + size}, (float)size / 2 - .5f, on ? ACCENT : 0xFF17181C, on ? 0xFFFF8A94 : 0xFF7C7E88);
        }
        if (i == CLOSE && GdipCreatePath(0, &path) == 0) {
            float x = (float)(r.left + r.right) / 2, y = (float)(r.top + r.bottom) / 2, a = (float)scaled(5);
            GdipAddPathLine(path, x - a, y - a, x + a, y + a);
            GdipStartPathFigure(path);
            GdipAddPathLine(path, x + a, y - a, x - a, y + a);
            if (GdipCreatePen1(lit ? 0xFFFFFFFF : 0xFFB4B6BE, 1.5f * (float)snip.scale / 100, 2, &pen) == 0) { GdipDrawPath(g, pen, path); GdipDeletePen(pen); }
            GdipDeletePath(path);
        }
    }
    GdipDeleteGraphics(g);
    draw_words(dc, L"Drag an area, click a window, or", 32, (RECT){bar.left + scaled(18), bar.top, bar.left + scaled(212), bar.bottom}, scaled(13), false, 0, RGB(200, 202, 210));
    for (int i = WHOLE; i <= (snip.webcam ? WEBCAM : MICROPHONE); i++) {
        RECT r = button_area(i);
        OffsetRect(&r, -snip.desk.left, -snip.desk.top);
        if (i != WHOLE) r.left += scaled(27);
        draw_words(dc, words[i], (int)wcslen(words[i]), r, scaled(13), i == WHOLE, i == WHOLE ? 1 : 0, RGB(255, 255, 255));
    }
}

static void paint(HDC out, RECT dirty) {
    int w = dirty.right - dirty.left, h = dirty.bottom - dirty.top;
    HDC dc = CreateCompatibleDC(out);
    HBITMAP bitmap = CreateCompatibleBitmap(out, w, h);
    if (dc != NULL && bitmap != NULL) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        SetViewportOrgEx(dc, -dirty.left, -dirty.top, NULL);
        RECT sel = current(), local = sel, lit;
        OffsetRect(&local, -snip.desk.left, -snip.desk.top);
        BitBlt(dc, dirty.left, dirty.top, w, h, snip.pixel ? snip.bright.dc : snip.dim.dc, dirty.left, dirty.top, SRCCOPY);
        if (!snip.pixel) {
            if (IntersectRect(&lit, &local, &dirty)) BitBlt(dc, lit.left, lit.top, lit.right - lit.left, lit.bottom - lit.top, snip.bright.dc, lit.left, lit.top, SRCCOPY);
            int sw = local.right - local.left, sh = local.bottom - local.top, arm = min(18, min(sw, sh) / 2);
            const COLORREF red = RGB(255, 59, 74);
            fill(dc, local.left - 1, local.top - 1, sw + 2, 1, red);
            fill(dc, local.left - 1, local.bottom, sw + 2, 1, red);
            fill(dc, local.left - 1, local.top, 1, sh, red);
            fill(dc, local.right, local.top, 1, sh, red);
            // Viewfinder corners, as in the logo.
            for (int i = 0; i < 4; i++) {
                int right = i & 1, low = i >> 1;
                fill(dc, right ? local.right + 4 - arm - 3 : local.left - 4, low ? local.bottom + 1 : local.top - 4, arm + 3, 3, red);
                fill(dc, right ? local.right + 1 : local.left - 4, low ? local.bottom + 4 - arm - 3 : local.top - 4, 3, arm + 3, red);
            }
        }
        draw_chip(dc, chip_area(sel), sel);
        if (snip.film && !dragging()) draw_bar(dc);
        BitBlt(out, dirty.left, dirty.top, w, h, dc, dirty.left, dirty.top, SRCCOPY);
        SelectObject(dc, old);
    }
    if (bitmap != NULL) DeleteObject(bitmap);
    if (dc != NULL) DeleteDC(dc);
}

static void refresh(RECT sel) {
    RECT chip = chip_area(sel);
    if (!snip.pixel) {
        OffsetRect(&sel, -snip.desk.left, -snip.desk.top);
        InflateRect(&sel, 6, 6);
        InvalidateRect(snip.window, &sel, FALSE);
    }
    InflateRect(&chip, 2, 2);
    InvalidateRect(snip.window, &chip, FALSE);
}

static void refresh_bar(void) {
    RECT bar = snip.bar;
    OffsetRect(&bar, -snip.desk.left, -snip.desk.top);
    if (snip.film) InvalidateRect(snip.window, &bar, FALSE);
}

static void moved(LPARAM value) {
    RECT before = current(), chip = chip_area(before);
    bool was_dragging = dragging();
    snip.at.x = max(snip.desk.left, min(snip.desk.right - 1, GET_X_LPARAM(value) + snip.desk.left));
    snip.at.y = max(snip.desk.top, min(snip.desk.bottom - 1, GET_Y_LPARAM(value) + snip.desk.top));
    if (snip.film && !snip.pressed && snip.held == NO_BUTTON) {
        RECT bar = bar_area();
        if (!EqualRect(&bar, &snip.bar)) { // it follows to another monitor
            refresh_bar();
            snip.bar = bar;
            refresh_bar();
        }
    }
    int over = snip.pressed ? NO_BUTTON : button_at(snip.at);
    if (over != snip.over || was_dragging != dragging()) refresh_bar();
    snip.over = over;
    // The button for the whole monitor shows what it would take.
    if (over == WHOLE) snip.hot = monitor_at(snip.at);
    else if (over == NO_BUTTON && snip.held == NO_BUTTON && (!snip.pressed || snip.whole)) snip.hot = place_at(snip.at);
    RECT now = current(), chip_now = chip_area(now);
    if (EqualRect(&before, &now) && EqualRect(&chip, &chip_now)) return;
    InflateRect(&chip, 2, 2);
    InvalidateRect(snip.window, &chip, FALSE);
    refresh(before);
    refresh(now);
}

static LRESULT CALLBACK snip_proc(HWND window, UINT message, WPARAM wide, LPARAM value) {
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (!IsRectEmpty(&ps.rcPaint)) paint(dc, ps.rcPaint);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: moved(value); return 0;
    case WM_LBUTTONDOWN:
        moved(value);
        if (snip.over != NO_BUTTON) {
            snip.held = snip.over;
            SetCapture(window);
            refresh_bar();
            return 0;
        }
        snip.pressed = true;
        snip.from = snip.at;
        SetCapture(window);
        return 0;
    case WM_SETCURSOR:
        if (snip.over == NO_BUTTON || LOWORD(value) != HTCLIENT) return DefWindowProcW(window, message, wide, value);
        SetCursor(LoadCursorW(NULL, snip.over == ELSEWHERE ? IDC_ARROW : IDC_HAND));
        return TRUE;
    case WM_LBUTTONUP:
        if (snip.held != NO_BUTTON) {
            moved(value);
            if (snip.held == snip.over) {
                if (snip.over == WHOLE) snip.chosen = snip.done = true;
                if (snip.over == SPEAKERS) snip.parts ^= 1;
                if (snip.over == MICROPHONE) snip.parts ^= 4;
                if (snip.over == WEBCAM) snip.parts ^= 128;
                if (snip.over == CLOSE) snip.done = true;
            }
            snip.held = NO_BUTTON;
            ReleaseCapture();
            refresh_bar();
            return 0;
        }
        if (!snip.pressed) return 0;
        moved(value);
        snip.chosen = snip.done = true;
        return 0;
    case WM_RBUTTONUP: snip.done = true; return 0;
    case WM_KEYDOWN: {
        POINT at;
        if (wide == VK_ESCAPE) snip.done = true;
        if (wide == VK_RETURN && !snip.pixel) { // the whole monitor
            snip.hot = monitor_at(snip.at);
            snip.pressed = false;
            snip.chosen = snip.done = true;
            return 0;
        }
        GetCursorPos(&at);
        if (wide == VK_LEFT) SetCursorPos(at.x - 1, at.y);
        if (wide == VK_RIGHT) SetCursorPos(at.x + 1, at.y);
        if (wide == VK_UP) SetCursorPos(at.x, at.y - 1);
        if (wide == VK_DOWN) SetCursorPos(at.x, at.y + 1);
        return 0;
    }
    case WM_ACTIVATE: if (LOWORD(wide) == WA_INACTIVE) snip.done = true; return 0;
    case WM_CLOSE: snip.done = true; return 0;
    default: return DefWindowProcW(window, message, wide, value);
    }
}

static int32_t keep_pixels(RECT sel) {
    size_t w = (size_t)(sel.right - sel.left), h = (size_t)(sel.bottom - sel.top);
    free(chosen_pixels);
    chosen_len = w * h * 4;
    chosen_pixels = malloc(chosen_len);
    if (chosen_pixels == NULL) return TOOLBOX_NO_MEMORY;
    uint8_t *to = chosen_pixels;
    for (size_t y = 0; y < h; y++) {
        const uint32_t *from = snip.bright.bits + ((size_t)(sel.top - snip.desk.top) + y) * (size_t)snip.bright.width + (size_t)(sel.left - snip.desk.left);
        for (size_t x = 0; x < w; x++, to += 4) {
            to[0] = (uint8_t)(from[x] >> 16);
            to[1] = (uint8_t)(from[x] >> 8);
            to[2] = (uint8_t)from[x];
            to[3] = 255;
        }
    }
    return TOOLBOX_OK;
}

static int32_t choose(uint32_t mode, uint32_t *parts, ToolboxArea *out) {
    static bool busy;
    if (mode > 2) return TOOLBOX_INVALID;
    if (busy) return TOOLBOX_CANCELLED;
    memset(&snip, 0, sizeof snip);
    snip.pixel = mode == 1;
    snip.whole = mode == 2;
    snip.film = parts != NULL;
    if (snip.film) snip.parts = *parts;
    snip.webcam = snip.parts & 128;
    ToolboxArea unused;
    if (blood_toolbox_work_area(&unused, &snip.scale) != TOOLBOX_OK) snip.scale = 100;
    snip.desk.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    snip.desk.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    snip.desk.right = snip.desk.left + w;
    snip.desk.bottom = snip.desk.top + h;
    HDC screen = GetDC(NULL);
    int32_t status = TOOLBOX_NO_MEMORY;
    if (screen != NULL && dib_open(&snip.bright, w, h) && (snip.pixel || dib_open(&snip.dim, w, h))) {
        status = BitBlt(snip.bright.dc, 0, 0, w, h, screen, snip.desk.left, snip.desk.top, SRCCOPY) ? TOOLBOX_OK : TOOLBOX_FAILED;
    }
    if (screen != NULL) ReleaseDC(NULL, screen);
    GdiFlush();
    if (status == TOOLBOX_OK && !snip.pixel) {
        size_t all = (size_t)w * (size_t)h;
        for (size_t i = 0; i < all; i++) {
            uint32_t c = snip.bright.bits[i];
            snip.dim.bits[i] = (c >> 1 & 0x7F7F7F) - (c >> 3 & 0x1F1F1F); // three eighths as bright
        }
    }
    if (status == TOOLBOX_OK) {
        EnumWindows(add_place, 0);
        GetCursorPos(&snip.at);
        snip.bar = bar_area();
        snip.over = button_at(snip.at);
        snip.hot = snip.over == WHOLE ? monitor_at(snip.at) : place_at(snip.at);
        WNDCLASSW type = {.lpfnWndProc = snip_proc, .hInstance = GetModuleHandleW(NULL), .hCursor = LoadCursorW(NULL, IDC_CROSS), .lpszClassName = L"BloodToolboxSnip"};
        RegisterClassW(&type);
        snip.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, type.lpszClassName, L"Blood Toolbox snip", WS_POPUP, snip.desk.left, snip.desk.top, w, h, NULL, NULL, type.hInstance, NULL);
        if (snip.window == NULL) status = TOOLBOX_FAILED;
    }
    if (status == TOOLBOX_OK) {
        busy = true;
        ShowWindow(snip.window, SW_SHOW);
        SetForegroundWindow(snip.window);
        UpdateWindow(snip.window);
        MSG message;
        while (!snip.done && GetMessageW(&message, NULL, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        RECT sel = current();
        ReleaseCapture();
        HWND window = snip.window;
        ShowWindow(window, SW_HIDE);
        DestroyWindow(window);
        status = snip.chosen ? keep_pixels(sel) : TOOLBOX_CANCELLED;
        *out = (ToolboxArea){sel.left, sel.top, sel.right - sel.left, sel.bottom - sel.top};
        if (parts != NULL && snip.chosen) *parts = snip.parts;
        busy = false;
        forget_events();
    }
    dib_close(&snip.bright);
    dib_close(&snip.dim);
    return status;
}

int32_t blood_toolbox_snip(uint32_t mode, ToolboxArea *out) { return choose(mode, NULL, out); }

int32_t blood_toolbox_choose(uint32_t *parts, ToolboxArea *out) { return choose(0, parts, out); }

int32_t blood_toolbox_snip_pixels(uint8_t *out, size_t len) {
    if (chosen_pixels == NULL || len != chosen_len) return TOOLBOX_INVALID;
    memcpy(out, chosen_pixels, len);
    free(chosen_pixels);
    chosen_pixels = NULL;
    chosen_len = 0;
    return TOOLBOX_OK;
}
