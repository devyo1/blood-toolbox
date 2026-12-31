// Shared between the files in this folder.
#ifndef TOOLBOX_INTERNAL_H
#define TOOLBOX_INTERNAL_H
#include "blood_toolbox.h"
#include "toolbox_gdiplus.h"
#include <stdbool.h>
#define ACCENT 0xFFFF3B4Au
#define ACCENT_REF RGB(255, 59, 74)
typedef struct Dib { HDC dc; HBITMAP bitmap; HGDIOBJ old; uint32_t *bits; int width, height; } Dib;
bool dib_open(Dib *dib, int width, int height);
void dib_close(Dib *dib);
void round_box(void *path, float x, float y, float w, float h, float r);
// Draws one line the way Windows itself does, with ClearType. `height` is in pixels.
void draw_words(HDC dc, const wchar_t *text, int units, RECT box, int height, bool bold, uint32_t align, COLORREF color);
void draw_logo(void *g, float x, float y, float size);
#define RECORDED_MESSAGE (WM_APP + 3) // the result is an HRESULT in the LPARAM
#define SAVED_MESSAGE (WM_APP + 4) // 0 in the LPARAM if the picture was written
#define CHILD_MESSAGE (WM_APP + 5) // its slot in the WPARAM
HWND hidden_window(void);
HWND surface_window(uint32_t surface); // none if it isn't shown
HFONT font_of(int height, bool bold);
void finish_saving(void);
HICON make_icon(int size);
// The webcam while something is recorded. `corner`: 1 left, 2 top.
typedef struct Camera Camera;
enum { CAMERA_OPENING, CAMERA_ON, CAMERA_MISSING, CAMERA_BLOCKED };
Camera *camera_open(const wchar_t *id, int width, int height, uint32_t corner);
int camera_state(Camera *camera, bool *fresh); // `fresh` if its picture changed since the last call
void camera_draw(Camera *camera, HDC to);
void camera_stop(Camera *camera); // turns it off
void camera_free(Camera *camera);
int program_processes(const wchar_t *file, DWORD *pids, int room);
struct IAudioClient;
HRESULT open_process_sound(DWORD pid, struct IAudioClient **out);
#define SURFACES 5
void push_event(int32_t kind, uint32_t surface, int32_t x, int32_t y);
void forget_events(void); // all but news about files, macros and quitting
#endif
