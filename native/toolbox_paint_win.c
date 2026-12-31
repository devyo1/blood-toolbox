// Smooth shapes, text and pictures on see-through windows.
#include "toolbox_internal.h"
#include <dwmapi.h>
#include <windowsx.h>

typedef struct Surface { HWND window; Dib dib; bool shown, tracking; int scale; } Surface;
static Surface surfaces[SURFACES];
static Dib off_screen; // for `begin_picture`
static RECT clip; // in pixels; empty if there is none
static void *canvas, *canvas_image;
static Dib *canvas_dib;
static int canvas_scale;
static float ink = 1; // how solid everything drawn now is

bool dib_open(Dib *dib, int width, int height) {
    BITMAPINFO info = {.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0}};
    memset(dib, 0, sizeof *dib);
    dib->dc = CreateCompatibleDC(NULL);
    if (dib->dc != NULL) dib->bitmap = CreateDIBSection(dib->dc, &info, DIB_RGB_COLORS, (void **)&dib->bits, NULL, 0);
    if (dib->bitmap == NULL) {
        dib_close(dib);
        return false;
    }
    dib->old = SelectObject(dib->dc, dib->bitmap);
    dib->width = width;
    dib->height = height;
    return true;
}

void dib_close(Dib *dib) {
    if (dib->bitmap != NULL) {
        SelectObject(dib->dc, dib->old);
        DeleteObject(dib->bitmap);
    }
    if (dib->dc != NULL) DeleteDC(dib->dc);
    memset(dib, 0, sizeof *dib);
}

void round_box(void *path, float x, float y, float w, float h, float r) {
    float most = (w < h ? w : h) / 2;
    if (r > most) r = most;
    if (r < 0.01f) r = 0.01f;
    float d = r * 2;
    GdipStartPathFigure(path);
    GdipAddPathArc(path, x, y, d, d, 180, 90);
    GdipAddPathArc(path, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(path, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(path);
}

// The logo, in a square of this size: a drop with a wrench cut out of it. `logo` in look.blood draws the same.
void draw_logo(void *g, float x, float y, float size) {
    void *path = NULL, *brush = NULL;
    PointF top = {0, y - 1}, low = {0, y + size + 1};
    if (GdipCreatePath(0, &path) != 0) return;
#define X(v) (x + (v) * size / 200)
#define Y(v) (y + (v) * size / 200)
    GdipStartPathFigure(path);
    GdipAddPathBezier(path, X(100.0f), Y(6.0f), X(122.3f), Y(45.0f), X(164.1f), Y(85.4f), X(164.1f), Y(129.9f));
    GdipAddPathBezier(path, X(164.1f), Y(129.9f), X(164.1f), Y(165.3f), X(135.4f), Y(194.0f), X(100.0f), Y(194.0f));
    GdipAddPathBezier(path, X(100.0f), Y(194.0f), X(64.6f), Y(194.0f), X(35.9f), Y(165.3f), X(35.9f), Y(129.9f));
    GdipAddPathBezier(path, X(35.9f), Y(129.9f), X(35.9f), Y(85.4f), X(77.7f), Y(45.0f), X(100.0f), Y(6.0f));
    GdipClosePathFigure(path);
    GdipStartPathFigure(path);
    GdipAddPathBezier(path, X(113.7f), Y(90.9f), X(104.8f), Y(89.0f), X(96.0f), Y(92.5f), X(90.6f), Y(99.5f));
    GdipAddPathBezier(path, X(90.6f), Y(99.5f), X(84.3f), Y(107.6f), X(84.1f), Y(117.7f), X(89.0f), Y(125.9f));
    GdipAddPathLine(path, X(89.0f), Y(125.9f), X(70.1f), Y(150.0f));
    GdipAddPathBezier(path, X(70.1f), Y(150.0f), X(67.4f), Y(153.5f), X(68.0f), Y(158.7f), X(71.5f), Y(161.4f));
    GdipAddPathBezier(path, X(71.5f), Y(161.4f), X(75.1f), Y(164.2f), X(80.2f), Y(163.6f), X(83.0f), Y(160.0f));
    GdipAddPathLine(path, X(83.0f), Y(160.0f), X(101.8f), Y(135.9f));
    GdipAddPathBezier(path, X(101.8f), Y(135.9f), X(110.9f), Y(138.7f), X(120.7f), Y(136.0f), X(127.0f), Y(128.0f));
    GdipAddPathBezier(path, X(127.0f), Y(128.0f), X(132.5f), Y(121.0f), X(133.7f), Y(111.7f), X(129.8f), Y(103.4f));
    GdipAddPathLine(path, X(129.8f), Y(103.4f), X(118.1f), Y(118.4f));
    GdipAddPathLine(path, X(118.1f), Y(118.4f), X(106.3f), Y(117.0f));
    GdipAddPathLine(path, X(106.3f), Y(117.0f), X(102.0f), Y(105.9f));
    GdipClosePathFigure(path);
#undef X
#undef Y
    if (GdipCreateLineBrush(&top, &low, 0xFFFF5966, 0xFFB80D22, 3, &brush) == 0) {
        GdipFillPath(g, brush, path);
        GdipDeleteBrush(brush);
    }
    GdipDeletePath(path);
}

HFONT font_of(int height, bool bold) {
    static struct { HFONT font; int height; bool bold; } fonts[16];
    static int next;
    for (int i = 0; i < 16; i++) if (fonts[i].font != NULL && fonts[i].height == height && fonts[i].bold == bold) return fonts[i].font;
    int at = next;
    next = (next + 1) % 16;
    if (fonts[at].font != NULL) DeleteObject(fonts[at].font);
    fonts[at].font = CreateFontW(-height, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, VARIABLE_PITCH | FF_SWISS, bold ? L"Segoe UI Semibold" : L"Segoe UI");
    fonts[at].height = height;
    fonts[at].bold = bold;
    return fonts[at].font;
}

void draw_words(HDC dc, const wchar_t *text, int units, RECT box, int height, bool bold, uint32_t align, COLORREF color) {
    static const UINT sides[] = {DT_LEFT, DT_CENTER, DT_RIGHT};
    HGDIOBJ old = SelectObject(dc, font_of(height, bold));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, units, &box, sides[align] | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

HWND surface_window(uint32_t surface) { return surface < SURFACES && surfaces[surface].shown ? surfaces[surface].window : NULL; }

static LRESULT CALLBACK surface_proc(HWND window, UINT message, WPARAM wide, LPARAM value) {
    uint32_t id = 0;
    while (id < SURFACES && surfaces[id].window != window) id++;
    if (id == SURFACES) return DefWindowProcW(window, message, wide, value);
    Surface *s = &surfaces[id];
    int scale = s->scale > 0 ? s->scale : 100;
    int x = GET_X_LPARAM(value) * 100 / scale, y = GET_Y_LPARAM(value) * 100 / scale;
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (id == 2 && s->dib.dc != NULL) BitBlt(dc, 0, 0, s->dib.width, s->dib.height, s->dib.dc, 0, 0, SRCCOPY);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE: return id == 1 || id == 2 ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_MOUSEMOVE:
        if (!s->tracking) {
            TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, window, 0};
            s->tracking = TrackMouseEvent(&track);
        }
        push_event(TOOLBOX_MOVE, id, x, y);
        return 0;
    case WM_MOUSELEAVE: s->tracking = false; push_event(TOOLBOX_LEAVE, id, 0, 0); return 0;
    case WM_LBUTTONDOWN: SetCapture(window); push_event(TOOLBOX_DOWN, id, x, y); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); push_event(TOOLBOX_UP, id, x, y); return 0;
    case WM_MOUSEWHEEL: push_event(TOOLBOX_WHEEL, id, 0, GET_WHEEL_DELTA_WPARAM(wide)); return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wide != VK_SNAPSHOT) return 0; // the only key that is told about just when it comes up
        // fall through
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        push_event(TOOLBOX_KEY, id, (int32_t)wide, (GetKeyState(VK_MENU) < 0) | (GetKeyState(VK_CONTROL) < 0) << 1 | (GetKeyState(VK_SHIFT) < 0) << 2);
        return 0;
    case WM_ACTIVATE: if (id == 0 && LOWORD(wide) == WA_INACTIVE && s->shown) push_event(TOOLBOX_BLUR, id, 0, 0); return 0;
    case WM_CLOSE: push_event(TOOLBOX_BLUR, id, 0, 0); return 0;
    default: return DefWindowProcW(window, message, wide, value);
    }
}

static void end_canvas(void) {
    if (canvas != NULL) GdipDeleteGraphics(canvas);
    if (canvas_image != NULL) GdipDisposeImage(canvas_image);
    canvas = canvas_image = NULL;
}

static int32_t open_canvas(Dib *dib, int scale) {
    canvas_dib = dib;
    canvas_scale = scale;
    clip = (RECT){0, 0, 0, 0};
    ink = 1;
    if (GdipCreateBitmapFromScan0(dib->width, dib->height, dib->width * 4, PIXELS_PARGB, (BYTE *)dib->bits, &canvas_image) != 0 || GdipGetImageGraphicsContext(canvas_image, &canvas) != 0) return TOOLBOX_FAILED;
    GdipGraphicsClear(canvas, 0);
    GdipSetSmoothingMode(canvas, 4);
    GdipSetPixelOffsetMode(canvas, 4);
    GdipSetInterpolationMode(canvas, 7);
    GdipScaleWorldTransform(canvas, (float)scale / 100, (float)scale / 100, 0);
    return TOOLBOX_OK;
}

static void clip_to(float x, float y, float w, float h, float radius) {
    void *path = NULL;
    if (GdipCreatePath(0, &path) != 0) return;
    round_box(path, x, y, w, h, radius);
    GdipSetClipPath(canvas, path, 1); // together with any clip already there
    GdipDeletePath(path);
}

int32_t blood_toolbox_begin(uint32_t surface, int32_t width, int32_t height, int32_t scale) {
    if (surface >= SURFACES || width < 1 || height < 1 || width > 4000 || height > 4000 || scale < 50 || scale > 500) return TOOLBOX_INVALID;
    end_canvas();
    Surface *s = &surfaces[surface];
    if (s->window == NULL) {
        WNDCLASSW type = {.lpfnWndProc = surface_proc, .hInstance = GetModuleHandleW(NULL), .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BloodToolboxSurface"};
        RegisterClassW(&type);
        bool window = surface >= 3;
        DWORD style = (surface == 2 ? 0 : WS_EX_LAYERED) | (window ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW | WS_EX_TOPMOST) | (surface == 1 || surface == 2 ? WS_EX_NOACTIVATE : 0);
        static const wchar_t *const names[] = {L"Blood Toolbox", L"Blood Toolbox notice", L"Blood Toolbox recording", L"Blood Toolbox library", L"Blood Toolbox viewer"};
        s->window = CreateWindowExW(style, type.lpszClassName, names[surface], WS_POPUP | (window ? WS_MINIMIZEBOX | WS_SYSMENU : 0), 0, 0, 1, 1, NULL, NULL, type.hInstance, NULL);
        if (surface == 2 && s->window != NULL) {
            // Never in a picture or recording. Windows can't do that for layered windows, so this one
            // gets its soft edges from the desktop's own blending.
            HRGN none = CreateRectRgn(0, 0, -1, -1);
            DWM_BLURBEHIND blend = {DWM_BB_ENABLE | DWM_BB_BLURREGION, TRUE, none, FALSE};
            DwmEnableBlurBehindWindow(s->window, &blend);
            DeleteObject(none);
            SetWindowDisplayAffinity(s->window, 0x11);
        }
        if (window && s->window != NULL) {
            static HICON tray_size, full_size;
            if (tray_size == NULL) tray_size = make_icon(GetSystemMetrics(SM_CXSMICON));
            if (full_size == NULL) full_size = make_icon(GetSystemMetrics(SM_CXICON));
            SendMessageW(s->window, WM_SETICON, ICON_SMALL, (LPARAM)tray_size);
            SendMessageW(s->window, WM_SETICON, ICON_BIG, (LPARAM)full_size);
        }
        if (s->window == NULL) return TOOLBOX_FAILED;
    }
    int w = width * scale / 100, h = height * scale / 100;
    if (s->dib.width != w || s->dib.height != h) {
        dib_close(&s->dib);
        if (!dib_open(&s->dib, w, h)) return TOOLBOX_NO_MEMORY;
    }
    s->scale = scale;
    return open_canvas(&s->dib, scale);
}

int32_t blood_toolbox_begin_picture(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0 || width > 32000 || height > 32000) return TOOLBOX_INVALID;
    end_canvas();
    dib_close(&off_screen);
    return dib_open(&off_screen, (int)width, (int)height) ? open_canvas(&off_screen, 100) : TOOLBOX_NO_MEMORY;
}

int32_t blood_toolbox_end_picture(uint8_t *out, size_t len) {
    end_canvas();
    size_t all = (size_t)off_screen.width * (size_t)off_screen.height;
    if (off_screen.bits == NULL || len != all * 4) return TOOLBOX_INVALID;
    for (size_t i = 0; i < all; i++) {
        uint32_t c = off_screen.bits[i];
        out[i * 4] = (uint8_t)(c >> 16);
        out[i * 4 + 1] = (uint8_t)(c >> 8);
        out[i * 4 + 2] = (uint8_t)c;
        out[i * 4 + 3] = 255;
    }
    dib_close(&off_screen);
    return TOOLBOX_OK;
}

int32_t blood_toolbox_clip(float x, float y, float width, float height) {
    if (canvas == NULL) return TOOLBOX_INVALID;
    float k = (float)canvas_scale / 100;
    clip = width > 0 ? (RECT){(int)(x * k), (int)(y * k), (int)((x + width) * k), (int)((y + height) * k)} : (RECT){0, 0, 0, 0};
    if (width > 0) clip_to(x, y, width, height, 0);
    else GdipResetClip(canvas);
    return TOOLBOX_OK;
}
int32_t blood_toolbox_ink(float amount) {
    ink = amount < 0 ? 0 : amount > 1 ? 1 : amount;
    return TOOLBOX_OK;
}

static uint32_t inked(uint32_t color) { return ((uint32_t)((float)(color >> 24) * ink + 0.5f) << 24) | (color & 0xFFFFFF); }

int32_t blood_toolbox_path(const float *steps, size_t count, uint32_t top, uint32_t bottom, uint32_t stroke, float thickness) {
    static const size_t sizes[] = {2, 2, 6, 0, 5};
    if (canvas == NULL) return TOOLBOX_INVALID;
    top = inked(top);
    bottom = inked(bottom);
    stroke = inked(stroke);
    void *path = NULL;
    if (GdipCreatePath(0, &path) != 0) return TOOLBOX_NO_MEMORY;
    float x = 0, y = 0;
    for (size_t i = 0; i < count;) {
        int step = (int)steps[i++];
        if (step < 0 || step > 4 || count - i < sizes[step]) {
            GdipDeletePath(path);
            return TOOLBOX_INVALID;
        }
        const float *p = steps + i;
        if (step == 0) { GdipStartPathFigure(path); x = p[0]; y = p[1]; }
        if (step == 1) { GdipAddPathLine(path, x, y, p[0], p[1]); x = p[0]; y = p[1]; }
        if (step == 2) { GdipAddPathBezier(path, x, y, p[0], p[1], p[2], p[3], p[4], p[5]); x = p[4]; y = p[5]; }
        if (step == 3) GdipClosePathFigure(path);
        if (step == 4) round_box(path, p[0], p[1], p[2], p[3], p[4]);
        i += sizes[step];
    }
    if ((top | bottom) >> 24) {
        RectF box = {0, 0, 0, 0};
        void *brush = NULL;
        GdipGetPathWorldBounds(path, &box, NULL, NULL);
        PointF a = {box.x, box.y - 1}, b = {box.x, box.y + box.height + 1};
        if (top == bottom) GdipCreateSolidFill(top, &brush);
        else GdipCreateLineBrush(&a, &b, top, bottom, 3, &brush);
        if (brush != NULL) {
            GdipFillPath(canvas, brush, path);
            GdipDeleteBrush(brush);
        }
    }
    if (stroke >> 24 && thickness > 0) {
        void *pen = NULL;
        if (GdipCreatePen1(stroke, thickness, 2, &pen) == 0) {
            GdipSetPenLineCap197819(pen, 2, 2, 2);
            GdipSetPenLineJoin(pen, 2);
            GdipDrawPath(canvas, pen, path);
            GdipDeletePen(pen);
        }
    }
    GdipDeletePath(path);
    return TOOLBOX_OK;
}

int32_t blood_toolbox_text(const uint8_t *text, size_t len, float x, float y, float width, float height, float size, uint32_t bold, uint32_t align, uint32_t color) {
    wchar_t wide[512];
    if (canvas == NULL || len > 500 || align > 2) return TOOLBOX_INVALID;
    int units = len > 0 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, wide, 512) : 0;
    float k = (float)canvas_scale / 100;
    int left = (int)(x * k + 0.5f), top = (int)(y * k + 0.5f), w = (int)(width * k + 0.5f), h = (int)(height * k + 0.5f);
    uint32_t solid = inked(color) >> 24;
    if (units <= 0 || w <= 0 || h <= 0 || solid == 0) return TOOLBOX_OK;
    // Windows' text drawing ignores transparency. So draw white on black, which says how much of
    // each red, green and blue part a letter covers, and mix the color in by that much.
    Dib mask;
    if (!dib_open(&mask, w, h)) return TOOLBOX_NO_MEMORY;
    draw_words(mask.dc, wide, units, (RECT){0, 0, w, h}, (int)(size * k + 0.5f), bold != 0, align, RGB(255, 255, 255));
    GdiFlush();
    GdipFlush(canvas, 1);
    for (int row = max(0, -top); row < h && top + row < canvas_dib->height; row++) {
        for (int column = max(0, -left); column < w && left + column < canvas_dib->width; column++) {
            if (!IsRectEmpty(&clip) && !PtInRect(&clip, (POINT){left + column, top + row})) continue;
            uint32_t cover = mask.bits[row * w + column] & 0xFFFFFF;
            if (cover == 0) continue;
            uint32_t *to = &canvas_dib->bits[(top + row) * canvas_dib->width + left + column], out = 0, most = 0;
            for (int shift = 0; shift < 24; shift += 8) {
                uint32_t amount = (cover >> shift & 255) * solid / 255;
                if (amount > most) most = amount;
                out |= (((*to >> shift & 255) * (255 - amount) + (color >> shift & 255) * amount + 127) / 255) << shift;
            }
            uint32_t alpha = *to >> 24;
            *to = out | (alpha + (255 - alpha) * most / 255) << 24;
        }
    }
    dib_close(&mask);
    return TOOLBOX_OK;
}

int32_t blood_toolbox_image(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, float x, float y, float w, float h, float radius) {
    if (canvas == NULL || width == 0 || height == 0 || width > 32000 || height > 32000 || len != (size_t)width * height * 4) return TOOLBOX_INVALID;
    float k = (float)canvas_scale / 100;
    int left = (int)(x * k + 0.5f), top = (int)(y * k + 0.5f);
    bool same = (int)(w * k + 0.5f) == (int)width && (int)(h * k + 0.5f) == (int)height && ink == 1;
    if (same && radius == 0 && IsRectEmpty(&clip) && left >= 0 && top >= 0 && left + (int)width <= canvas_dib->width && top + (int)height <= canvas_dib->height) {
        GdipFlush(canvas, 1);
        for (uint32_t row = 0; row < height; row++) {
            uint32_t *to = canvas_dib->bits + (size_t)(top + (int)row) * (size_t)canvas_dib->width + left;
            const uint8_t *from = pixels + (size_t)row * width * 4;
            for (uint32_t i = 0; i < width; i++, from += 4) to[i] = 0xFF000000u | (uint32_t)from[0] << 16 | (uint32_t)from[1] << 8 | from[2];
        }
        return TOOLBOX_OK;
    }
    uint8_t *copy = malloc(len);
    if (copy == NULL) return TOOLBOX_NO_MEMORY;
    uint8_t solid = (uint8_t)(255 * ink + 0.5f);
    for (size_t i = 0; i < len; i += 4) {
        copy[i] = pixels[i + 2];
        copy[i + 1] = pixels[i + 1];
        copy[i + 2] = pixels[i];
        copy[i + 3] = solid;
    }
    void *image = NULL;
    UINT state = 0;
    if (GdipCreateBitmapFromScan0((INT)width, (INT)height, (INT)width * 4, PIXELS_ARGB, copy, &image) == 0) {
        GdipSaveGraphics(canvas, &state);
        clip_to(x, y, w, h, radius);
        GdipDrawImageRect(canvas, image, x, y, w, h);
        GdipRestoreGraphics(canvas, state);
        GdipDisposeImage(image);
    }
    free(copy);
    return TOOLBOX_OK;
}

int32_t blood_toolbox_show(uint32_t surface, int32_t x, int32_t y, uint32_t opacity, uint32_t activate) {
    if (surface >= SURFACES || surfaces[surface].dib.dc == NULL || opacity > 255) return TOOLBOX_INVALID;
    end_canvas(); // finishes the drawing
    Surface *s = &surfaces[surface];
    if (surface == 2) {
        SetWindowPos(s->window, HWND_TOPMOST, x, y, s->dib.width, s->dib.height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(s->window, NULL, FALSE);
        s->shown = true;
        return TOOLBOX_OK;
    }
    POINT at = {x, y}, from = {0, 0};
    SIZE size = {s->dib.width, s->dib.height};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, (BYTE)opacity, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(s->window, NULL, IsIconic(s->window) ? NULL : &at, &size, s->dib.dc, &from, 0, &blend, ULW_ALPHA)) return TOOLBOX_FAILED;
    if (!s->shown) {
        ShowWindow(s->window, activate ? SW_SHOW : SW_SHOWNA);
        if (activate) SetForegroundWindow(s->window);
        s->shown = true;
    }
    return TOOLBOX_OK;
}

int32_t blood_toolbox_hide(uint32_t surface) {
    if (surface >= SURFACES) return TOOLBOX_INVALID;
    Surface *s = &surfaces[surface];
    if (s->shown) {
        s->shown = false;
        ShowWindow(s->window, SW_HIDE);
        // Wait until it is really off the screen, so it never ends up in a picture.
        DwmFlush();
        DwmFlush();
    }
    dib_close(&s->dib); // nothing to keep while hidden
    return TOOLBOX_OK;
}

int32_t blood_toolbox_drag(uint32_t surface, ToolboxArea *out) {
    RECT at;
    if (surface >= SURFACES || surfaces[surface].window == NULL) return TOOLBOX_INVALID;
    ReleaseCapture();
    SendMessageW(surfaces[surface].window, WM_NCLBUTTONDOWN, HTCAPTION, 0); // comes back once it's let go
    GetWindowRect(surfaces[surface].window, &at);
    *out = (ToolboxArea){at.left, at.top, at.right - at.left, at.bottom - at.top};
    return TOOLBOX_OK;
}

void blood_toolbox_minimize(uint32_t surface) { if (surface < SURFACES && surfaces[surface].window != NULL) ShowWindow(surfaces[surface].window, SW_MINIMIZE); }

void blood_toolbox_front(uint32_t surface) {
    HWND window = surface_window(surface);
    if (window == NULL) return;
    if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
    SetForegroundWindow(window);
}
