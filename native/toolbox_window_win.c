// Small windows of their own: the outline of a recording, pinned pictures, and questions.
#include "toolbox_internal.h"
#include <windowsx.h>

#define HIDE_FROM_PICTURES 0x11 // WDA_EXCLUDEFROMCAPTURE

static HWND outline;

int32_t blood_toolbox_outline(int32_t x, int32_t y, int32_t width, int32_t height) {
    if (outline != NULL) {
        DestroyWindow(outline);
        outline = NULL;
    }
    if (width <= 0 || height <= 0) return TOOLBOX_OK;
    static bool known;
    WNDCLASSW type = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .hbrBackground = CreateSolidBrush(ACCENT_REF), .lpszClassName = L"BloodToolboxOutline"};
    if (!known) known = RegisterClassW(&type) != 0;
    outline = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"BloodToolboxOutline", L"", WS_POPUP, x - 3, y - 3, width + 6, height + 6, NULL, NULL, type.hInstance, NULL);
    if (outline == NULL) return TOOLBOX_FAILED;
    HRGN all = CreateRectRgn(0, 0, width + 6, height + 6), inside = CreateRectRgn(3, 3, width + 3, height + 3);
    CombineRgn(all, all, inside, RGN_DIFF);
    DeleteObject(inside);
    SetWindowRgn(outline, all, FALSE);
    SetLayeredWindowAttributes(outline, 0, 235, LWA_ALPHA);
    SetWindowDisplayAffinity(outline, HIDE_FROM_PICTURES);
    ShowWindow(outline, SW_SHOWNA);
    return TOOLBOX_OK;
}

// ---- Pins

typedef struct Pin { Dib picture; double zoom; } Pin;

static LRESULT CALLBACK pin_proc(HWND window, UINT message, WPARAM wide, LPARAM value) {
    Pin *pin = (Pin *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (pin == NULL) return DefWindowProcW(window, message, wide, value);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: return HTCAPTION; // drag it anywhere
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT all;
        HDC dc = BeginPaint(window, &ps);
        GetClientRect(window, &all);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, 1, 1, all.right - 2, all.bottom - 2, pin->picture.dc, 0, 0, pin->picture.width, pin->picture.height, SRCCOPY);
        SetDCBrushColor(dc, ACCENT_REF);
        FrameRect(dc, &all, GetStockObject(DC_BRUSH));
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        RECT at;
        POINT pointer = {GET_X_LPARAM(value), GET_Y_LPARAM(value)};
        GetWindowRect(window, &at);
        double before = pin->zoom, smallest = 48.0 / max(pin->picture.width, pin->picture.height);
        pin->zoom *= GET_WHEEL_DELTA_WPARAM(wide) > 0 ? 1.1 : 1 / 1.1;
        pin->zoom = max(min(smallest, 1), min(4, pin->zoom));
        if (pin->zoom > 0.97 && pin->zoom < 1.03) pin->zoom = 1;
        double k = pin->zoom / before; // the place under the pointer stays there
        SetWindowPos(window, NULL, (int)(pointer.x - (pointer.x - at.left) * k), (int)(pointer.y - (pointer.y - at.top) * k), (int)(pin->picture.width * pin->zoom) + 2, (int)(pin->picture.height * pin->zoom) + 2, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_KEYDOWN: if (wide == VK_ESCAPE) DestroyWindow(window); return 0;
    case WM_NCLBUTTONDBLCLK:
    case WM_NCRBUTTONUP: DestroyWindow(window); return 0;
    case WM_NCDESTROY:
        dib_close(&pin->picture);
        free(pin);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        return 0;
    default: return DefWindowProcW(window, message, wide, value);
    }
}

int32_t blood_toolbox_pin(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, int32_t x, int32_t y) {
    if (width == 0 || height == 0 || width > 32000 || height > 32000 || len != (size_t)width * height * 4) return TOOLBOX_INVALID;
    static bool known;
    WNDCLASSW type = {.lpfnWndProc = pin_proc, .hInstance = GetModuleHandleW(NULL), .hCursor = LoadCursorW(NULL, IDC_SIZEALL), .lpszClassName = L"BloodToolboxPin"};
    if (!known) known = RegisterClassW(&type) != 0;
    Pin *pin = calloc(1, sizeof *pin);
    if (pin == NULL || !dib_open(&pin->picture, (int)width, (int)height)) {
        free(pin);
        return TOOLBOX_NO_MEMORY;
    }
    for (size_t i = 0; i < len / 4; i++) pin->picture.bits[i] = 0xFF000000u | (uint32_t)pixels[i * 4] << 16 | (uint32_t)pixels[i * 4 + 1] << 8 | pixels[i * 4 + 2];
    pin->zoom = 1;
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"BloodToolboxPin", L"Pinned picture", WS_POPUP, x - 1, y - 1, (int)width + 2, (int)height + 2, NULL, NULL, type.hInstance, NULL);
    if (window == NULL) {
        dib_close(&pin->picture);
        free(pin);
        return TOOLBOX_FAILED;
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)pin);
    ShowWindow(window, SW_SHOWNA);
    return TOOLBOX_OK;
}

// ---- Questions

#define FIELDS 6
#define PART 0x1F
typedef struct Field { wchar_t label[128]; wchar_t *text; wchar_t kind; HWND box; RECT frame; } Field;
typedef struct Ask {
    wchar_t title[256], yes[64];
    Field fields[FIELDS];
    int count, scale, width, height;
    HWND ok, cancel;
    HBRUSH back;
    bool done, agreed;
} Ask;

static LRESULT CALLBACK ask_proc(HWND window, UINT message, WPARAM wide, LPARAM value) {
    Ask *a = (Ask *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (a == NULL) return DefWindowProcW(window, message, wide, value);
#define S(v) ((v) * a->scale / 100)
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: {
        POINT at = {GET_X_LPARAM(value), GET_Y_LPARAM(value)};
        ScreenToClient(window, &at);
        return at.y < S(48) ? HTCAPTION : HTCLIENT;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wide, RGB(244, 244, 246));
        SetBkColor((HDC)wide, RGB(17, 18, 22));
        return (LRESULT)a->back;
    case WM_COMMAND:
        if (LOWORD(wide) == IDOK) a->agreed = a->done = true;
        if (LOWORD(wide) == IDCANCEL) a->done = true;
        if (HIWORD(wide) == EN_SETFOCUS || HIWORD(wide) == EN_KILLFOCUS) InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_CLOSE: a->done = true; return 0;
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *item = (DRAWITEMSTRUCT *)value;
        bool main = item->CtlID == IDOK, down = item->itemState & ODS_SELECTED;
        void *g = NULL, *path = NULL, *brush = NULL, *pen = NULL;
        float w = (float)item->rcItem.right, h = (float)item->rcItem.bottom;
        wchar_t words[64];
        SetDCBrushColor(item->hDC, RGB(24, 25, 30));
        FillRect(item->hDC, &item->rcItem, GetStockObject(DC_BRUSH));
        GdipCreateFromHDC(item->hDC, &g);
        GdipSetSmoothingMode(g, 4);
        GdipSetPixelOffsetMode(g, 4);
        GdipCreatePath(0, &path);
        round_box(path, .5f, .5f, w - 1, h - 1, (float)S(8));
        GdipCreateSolidFill(main ? (down ? 0xFFB80D22 : 0xFFE02A3C) : (down ? 0xFF1C1E23 : 0xFF26282F), &brush);
        GdipFillPath(g, brush, path);
        GdipCreatePen1(item->itemState & ODS_FOCUS ? 0xFFFFFFFF : main ? 0xFFFF6673 : 0xFF3A3C44, 1, 2, &pen);
        GdipDrawPath(g, pen, path);
        GdipDeletePen(pen);
        GdipDeleteBrush(brush);
        GdipDeletePath(path);
        GdipDeleteGraphics(g);
        int units = GetWindowTextW(item->hwndItem, words, 64);
        draw_words(item->hDC, words, units, item->rcItem, S(13), main, 1, RGB(255, 255, 255));
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC out = BeginPaint(window, &ps), dc = CreateCompatibleDC(out);
        HBITMAP bitmap = CreateCompatibleBitmap(out, a->width, a->height);
        HGDIOBJ old = SelectObject(dc, bitmap);
        RECT all = {0, 0, a->width, a->height};
        void *g = NULL, *path = NULL, *pen = NULL, *brush = NULL;
        SetDCBrushColor(dc, RGB(24, 25, 30));
        FillRect(dc, &all, GetStockObject(DC_BRUSH));
        GdipCreateFromHDC(dc, &g);
        GdipSetSmoothingMode(g, 4);
        GdipSetPixelOffsetMode(g, 4);
        GdipCreateSolidFill(0xFF111216, &brush);
        for (int i = 0; i < a->count; i++) {
            RECT f = a->fields[i].frame;
            GdipCreatePath(0, &path);
            round_box(path, (float)f.left + .5f, (float)f.top + .5f, (float)(f.right - f.left) - 1, (float)(f.bottom - f.top) - 1, (float)S(8));
            GdipFillPath(g, brush, path);
            GdipCreatePen1(GetFocus() == a->fields[i].box ? ACCENT : 0xFF34363E, 1, 2, &pen);
            GdipDrawPath(g, pen, path);
            GdipDeletePen(pen);
            GdipDeletePath(path);
        }
        GdipDeleteBrush(brush);
        draw_logo(g, (float)S(16), (float)S(15), (float)S(20));
        GdipDeleteGraphics(g);
        draw_words(dc, a->title, (int)wcslen(a->title), (RECT){S(44), S(12), a->width - S(16), S(38)}, S(15), true, 0, RGB(244, 244, 246));
        for (int i = 0; i < a->count; i++) {
            RECT f = a->fields[i].frame;
            draw_words(dc, a->fields[i].label, (int)wcslen(a->fields[i].label), (RECT){f.left + S(2), f.top - S(22), f.right, f.top - S(3)}, S(12), false, 0, RGB(154, 156, 166));
        }
        SetDCBrushColor(dc, RGB(58, 60, 68));
        FrameRect(dc, &all, GetStockObject(DC_BRUSH));
        BitBlt(out, 0, 0, a->width, a->height, dc, 0, 0, SRCCOPY);
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        EndPaint(window, &ps);
        return 0;
    }
    default: return DefWindowProcW(window, message, wide, value);
    }
}

// Cuts the next part off, which ends at PART.
static wchar_t *part_of(wchar_t **rest) {
    wchar_t *from = *rest, *end = from;
    while (*end != 0 && *end != PART) end++;
    *rest = *end != 0 ? end + 1 : end;
    *end = 0;
    return from;
}

// `question`: the title, the button, then a label, a kind (t text, m several lines, p hidden) and the
// first text for each field, each ended by PART. `out` gets the texts, each ended by PART.
int32_t blood_toolbox_ask(uint32_t surface, const uint8_t *question, size_t len, uint8_t *out, size_t room, uint64_t *used) {
    Ask *a = calloc(1, sizeof *a);
    wchar_t *all = calloc(len + 1, sizeof(wchar_t));
    int32_t status = TOOLBOX_NO_MEMORY;
    *used = 0;
    if (a == NULL || all == NULL || len > 100000) goto end;
    if (len > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)question, (int)len, all, (int)len);
    wchar_t *rest = all;
    lstrcpynW(a->title, part_of(&rest), 256);
    lstrcpynW(a->yes, part_of(&rest), 64);
    while (*rest != 0 && a->count < FIELDS) {
        Field *f = &a->fields[a->count++];
        lstrcpynW(f->label, part_of(&rest), 128);
        f->kind = *part_of(&rest);
        f->text = part_of(&rest);
    }
    HWND owner = surface_window(surface);
    MONITORINFO info = {.cbSize = sizeof info};
    ToolboxArea unused;
    if (blood_toolbox_work_area(&unused, &a->scale) != TOOLBOX_OK) a->scale = 100;
    a->width = S(400);
    int y = S(76);
    for (int i = 0; i < a->count; i++) {
        int h = a->fields[i].kind == 'm' ? S(110) : S(34);
        a->fields[i].frame = (RECT){S(20), y, a->width - S(20), y + h};
        y += h + S(32);
    }
    a->height = (a->count > 0 ? y - S(12) : S(60)) + S(52);
    a->back = CreateSolidBrush(RGB(17, 18, 22));
    static bool known;
    HINSTANCE self = GetModuleHandleW(NULL);
    WNDCLASSW type = {.style = CS_DROPSHADOW, .lpfnWndProc = ask_proc, .hInstance = self, .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BloodToolboxAsk"};
    if (!known) known = RegisterClassW(&type) != 0;
    POINT at;
    GetCursorPos(&at);
    GetMonitorInfoW(owner != NULL ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info);
    RECT around = info.rcWork;
    if (owner != NULL) GetWindowRect(owner, &around);
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_CONTROLPARENT, L"BloodToolboxAsk", a->title, WS_POPUP | WS_CLIPCHILDREN, (around.left + around.right - a->width) / 2, (around.top + around.bottom - a->height) / 2, a->width, a->height, owner, NULL, self, NULL);
    if (window == NULL) {
        status = TOOLBOX_FAILED;
        goto end;
    }
    SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)a);
    for (int i = 0; i < a->count; i++) {
        Field *f = &a->fields[i];
        bool several = f->kind == 'm';
        RECT r = f->frame;
        InflateRect(&r, -S(10), several ? -S(8) : -S(8));
        f->box = CreateWindowExW(0, L"EDIT", f->text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | (several ? ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL : ES_AUTOHSCROLL) | (f->kind == 'p' ? ES_PASSWORD : 0), r.left, r.top, r.right - r.left, r.bottom - r.top, window, (HMENU)(INT_PTR)(100 + i), self, NULL);
        SendMessageW(f->box, WM_SETFONT, (WPARAM)font_of(S(14), false), FALSE);
        SendMessageW(f->box, EM_SETSEL, 0, -1);
    }
    a->cancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, a->width - S(20) - S(196), a->height - S(48), S(92), S(32), window, (HMENU)IDCANCEL, self, NULL);
    a->ok = CreateWindowExW(0, L"BUTTON", a->yes, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, a->width - S(20) - S(96), a->height - S(48), S(96), S(32), window, (HMENU)IDOK, self, NULL);
    if (owner != NULL) EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(a->count > 0 ? a->fields[0].box : a->ok);
    MSG message;
    while (!a->done && GetMessageW(&message, NULL, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN && GetFocus() != a->cancel) {
            bool several = false;
            for (int i = 0; i < a->count; i++) several = several || (a->fields[i].box == message.hwnd && a->fields[i].kind == 'm');
            if (!several || GetKeyState(VK_CONTROL) < 0) { a->agreed = a->done = true; continue; }
        }
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    status = a->agreed ? TOOLBOX_OK : TOOLBOX_CANCELLED;
    for (int i = 0; a->agreed && i < a->count; i++) {
        int units = GetWindowTextLengthW(a->fields[i].box);
        wchar_t *text = calloc((size_t)units + 1, sizeof(wchar_t));
        if (text == NULL) { status = TOOLBOX_NO_MEMORY; break; }
        units = GetWindowTextW(a->fields[i].box, text, units + 1);
        int bytes = units > 0 ? WideCharToMultiByte(CP_UTF8, 0, text, units, (char *)out + *used, (int)(room - *used), NULL, NULL) : 0;
        if ((units > 0 && bytes <= 0) || *used + (size_t)bytes >= room) status = TOOLBOX_INVALID;
        SecureZeroMemory(text, (size_t)units * sizeof(wchar_t));
        free(text);
        if (status != TOOLBOX_OK) break;
        *used += (uint64_t)bytes;
        out[(*used)++] = PART;
    }
    if (owner != NULL) EnableWindow(owner, TRUE);
    DestroyWindow(window);
    if (owner != NULL) SetForegroundWindow(owner);
    forget_events();
end:
    if (a != NULL && a->back != NULL) DeleteObject(a->back);
    free(all);
    free(a);
    return status;
#undef S
}
