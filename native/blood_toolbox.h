// What the toolbox needs from the operating system. Every function returns 0, or a negative status.
#ifndef BLOOD_TOOLBOX_H
#define BLOOD_TOOLBOX_H
#include <stddef.h>
#include <stdint.h>

#define TOOLBOX_OK 0
#define TOOLBOX_UNSUPPORTED (-1)
#define TOOLBOX_INVALID (-2)
#define TOOLBOX_NO_MEMORY (-3)
#define TOOLBOX_RUNNING (-4) // another copy already runs; it was asked to open
#define TOOLBOX_TAKEN (-5)   // another program has this shortcut
#define TOOLBOX_CANCELLED (-6)
#define TOOLBOX_FAILED (-7)

enum { TOOLBOX_NOTHING, TOOLBOX_HOTKEY, TOOLBOX_OPEN, TOOLBOX_MOVE, TOOLBOX_DOWN, TOOLBOX_UP, TOOLBOX_LEAVE, TOOLBOX_KEY, TOOLBOX_BLUR, TOOLBOX_WHEEL,
    // These are never forgotten.
    TOOLBOX_QUIT, TOOLBOX_RECORDED, TOOLBOX_SAVED, TOOLBOX_CHILD };
typedef struct ToolboxEvent { int32_t kind, surface, x, y; } ToolboxEvent; // x is the hotkey, or the key with y as its modifiers; else a place in the panel
typedef struct ToolboxArea { int32_t x, y, width, height; } ToolboxArea;

int32_t blood_toolbox_start(void);
void blood_toolbox_stop(void);
int32_t blood_toolbox_hotkey(int32_t id, uint32_t modifiers, uint32_t key);
void blood_toolbox_release(int32_t id);
// Waits for something to happen. A negative timeout waits forever, 0 for the monitor's next frame.
int32_t blood_toolbox_next(int32_t timeout_ms, ToolboxEvent *out);
// The free part of the pointer's monitor, and its scale in percent.
int32_t blood_toolbox_work_area(ToolboxArea *out, int32_t *scale);

// Surfaces are windows drawn from scratch: 0 is the panel, 1 the notice, 2 the bar
// while recording, 3 the library and 4 the viewer. Sizes and places inside
// them are in units of 1/96 inch. Colors are 0xAARRGGBB.
int32_t blood_toolbox_begin(uint32_t surface, int32_t width, int32_t height, int32_t scale);
// How solid what is drawn from now on is, from 0 to 1. `begin` sets it back to 1.
int32_t blood_toolbox_ink(float amount);
// `steps`: 0 x y moves, 1 x y draws a line, 2 and three points a curve, 3 closes, 4 x y w h r adds a round box.
int32_t blood_toolbox_path(const float *steps, size_t count, uint32_t top, uint32_t bottom, uint32_t stroke, float thickness);
// align: 0 left, 1 center, 2 right. Too long text ends in an ellipsis.
int32_t blood_toolbox_text(const uint8_t *text, size_t len, float x, float y, float width, float height, float size, uint32_t bold, uint32_t align, uint32_t color);
int32_t blood_toolbox_image(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, float x, float y, float w, float h, float radius);
// Shows what was drawn since `begin`, with its corner at this pixel.
int32_t blood_toolbox_show(uint32_t surface, int32_t x, int32_t y, uint32_t opacity, uint32_t activate);
int32_t blood_toolbox_hide(uint32_t surface);
// Lets the user move a window with the button that is down now. Then says where it is.
int32_t blood_toolbox_drag(uint32_t surface, ToolboxArea *out);
void blood_toolbox_minimize(uint32_t surface);
void blood_toolbox_front(uint32_t surface);
// Draws only inside this box from now on. A width of 0 ends that.
int32_t blood_toolbox_clip(float x, float y, float width, float height);
// Draws on a picture and not a window, until `end_picture` gives its pixels as RGBA.
int32_t blood_toolbox_begin_picture(uint32_t width, uint32_t height);
int32_t blood_toolbox_end_picture(uint8_t *out, size_t len);

// A red line around an area, click-through. A width of 0 takes it away.
int32_t blood_toolbox_outline(int32_t x, int32_t y, int32_t width, int32_t height);
// Keeps a picture on top of everything, with its corner here.
int32_t blood_toolbox_pin(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, int32_t x, int32_t y);
// See toolbox_window_win.c for what goes in and out.
int32_t blood_toolbox_ask(uint32_t surface, const uint8_t *question, size_t len, uint8_t *out, size_t room, uint64_t *used);

// Paths have / between folders.
// Writes a picture as PNG or JPEG in the background. A TOOLBOX_SAVED event tells how it went.
int32_t blood_toolbox_save(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, const uint8_t *path, size_t path_len);
int32_t blood_toolbox_save_as(uint32_t surface, uint32_t video, const uint8_t *name, size_t len, uint8_t *out, size_t room, uint64_t *used);
int32_t blood_toolbox_folder(uint32_t which, uint8_t *out, size_t room, uint64_t *used); // 0 Videos, 1 Documents, 2 Pictures
// Lets the user choose a folder, starting in this one.
int32_t blood_toolbox_pick_folder(uint32_t surface, const uint8_t *from, size_t len, uint8_t *out, size_t room, uint64_t *used);
int32_t blood_toolbox_open(const uint8_t *path, size_t len, uint32_t how); // 0 as usual, 1 in its folder, 2 as text
int32_t blood_toolbox_recycle(const uint8_t *path, size_t len);
int32_t blood_toolbox_copy_file(const uint8_t *path, size_t len);
// Starts this program again with a word after its name and this to read. A TOOLBOX_CHILD event tells
// when it ended. There can be one in each slot, from 0 to 2.
int32_t blood_toolbox_child(uint32_t slot, const uint8_t *mode, size_t len, const uint8_t *given, size_t given_len);
int32_t blood_toolbox_child_result(uint32_t slot, uint32_t *code, uint8_t *out, size_t room, uint64_t *used);
void blood_toolbox_child_stop(uint32_t slot); // asks nicely
void blood_toolbox_child_end(uint32_t slot);
uint32_t blood_toolbox_stopping(void);

// Freezes the screen and lets the user choose. mode 0: an area or a window; 1: one pixel; 2: a window.
int32_t blood_toolbox_snip(uint32_t mode, ToolboxArea *out);
// Chooses what to record: an area, a window, or the whole monitor with a button. More buttons change
// `parts`: 1 what the speakers play, 4 the microphone, and 128 the webcam, only there if that is on.
int32_t blood_toolbox_choose(uint32_t *parts, ToolboxArea *out);
// The pixels chosen last, as RGBA. `len` must be exactly right. They are forgotten afterwards.
int32_t blood_toolbox_snip_pixels(uint8_t *out, size_t len);

// Records an area of one monitor to an MP4 file until stopped. flags: 1 with what the speakers play,
// 2 without the graphics card's encoder, 4 with the microphone, 8 without the pointer, 16 with 30
// pictures a second and not 60, 32 a small file, 64 the best quality, 128 with the webcam, 256 with that
// on the left, 512 at the top. `sources` has the ids of the microphone, the program to hear and the webcam,
// each ending in the character 31. Without an id it's Windows' own microphone, and every program.
// A TOOLBOX_RECORDED event tells when it runs and when the file is ready. While it runs, y says what is
// missing, and there is another event if that changes: 1 what the speakers play, 4 the microphone, 8 the
// webcam, 16 Windows' settings forbid the webcam, 32 the program isn't open, 64 it's another microphone.
int32_t blood_toolbox_record(const ToolboxArea *area, const uint8_t *path, size_t len, uint32_t flags, const uint8_t *sources, size_t sources_len);
// What can be recorded: 0 microphones, 1 programs, 2 webcams. An id and a name for each, both ending in the
// character 31. This doesn't turn anything on.
int32_t blood_toolbox_sources(uint32_t kind, uint8_t *out, size_t room, uint64_t *used);
void blood_toolbox_record_stop(void);
// Stops and waits until the file is ready.
int32_t blood_toolbox_record_wait(void);

int32_t blood_toolbox_autostart(uint32_t *on);
int32_t blood_toolbox_set_autostart(uint32_t on);
#endif
