// The webcam's picture in a corner of a recording. The webcam is opened here and nowhere else: only by a
// recording that wants it, and it's off again as soon as that stops.
#define COBJMACROS
#include "toolbox_internal.h"
#include <math.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdlib.h>

struct Camera {
    wchar_t id[512];
    int area_width, area_height;
    uint32_t corner; // 1 left, 2 top
    HANDLE thread;
    SRWLOCK lock; // for everything below
    IMFMediaSource *source;
    bool stopping, fresh;
    int state;
    Dib shown; // with its rounded corners
    int x, y;
};

static int within(int value, int low, int high) { return max(low, min(high, value)); }

static HRESULT find(Camera *c, IMFMediaSource **out) {
    IMFAttributes *how = NULL;
    IMFActivate **found = NULL;
    UINT32 count = 0;
    HRESULT hr = MFCreateAttributes(&how, 1);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetGUID(how, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(how, &found, &count);
    if (SUCCEEDED(hr)) {
        hr = MF_E_NOT_FOUND;
        for (UINT32 i = 0; i < count; i++) {
            LPWSTR id = NULL;
            UINT32 length;
            // Never another one than the user chose.
            if (hr == MF_E_NOT_FOUND && SUCCEEDED(IMFActivate_GetAllocatedString(found[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &id, &length)) && _wcsicmp(id, c->id) == 0) hr = IMFActivate_ActivateObject(found[i], &IID_IMFMediaSource, (void **)out);
            CoTaskMemFree(id);
            IMFActivate_Release(found[i]);
        }
        CoTaskMemFree(found);
    }
    if (how != NULL) IMFAttributes_Release(how);
    return hr;
}

// The smallest wide picture that is sharp enough and moves well.
static HRESULT choose_size(IMFSourceReader *reader, int wanted) {
    IMFMediaType *best = NULL, *type = NULL, *plain = NULL;
    double least = 0;
    for (DWORD i = 0; SUCCEEDED(IMFSourceReader_GetNativeMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &type)); i++) {
        UINT64 size = 0, rate = 0;
        IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size);
        IMFMediaType_GetUINT64(type, &MF_MT_FRAME_RATE, &rate);
        double w = (double)(size >> 32), h = (double)(UINT32)size, each = (UINT32)rate ? (double)(rate >> 32) / (UINT32)rate : 0;
        double cost = w * h + (each < 24 ? 1e9 : 0) + (each > 31 ? 1e5 : 0) + (h < wanted ? (wanted - h) * 1e5 : 0) + (w < h * 1.5 ? 1e6 : 0);
        if (w > 0 && h > 0 && (best == NULL || cost < least)) {
            if (best != NULL) IMFMediaType_Release(best);
            best = type;
            least = cost;
        } else IMFMediaType_Release(type);
    }
    HRESULT hr = best == NULL ? MF_E_INVALIDMEDIATYPE : IMFSourceReader_SetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, best);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&plain);
    if (SUCCEEDED(hr)) {
        UINT64 size = 0;
        IMFMediaType_GetUINT64(best, &MF_MT_FRAME_SIZE, &size);
        IMFMediaType_SetGUID(plain, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(plain, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
        IMFMediaType_SetUINT64(plain, &MF_MT_FRAME_SIZE, size);
        hr = IMFSourceReader_SetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, plain);
    }
    if (plain != NULL) IMFMediaType_Release(plain);
    if (best != NULL) IMFMediaType_Release(best);
    return hr;
}

// How much of a pixel lies in the box with round corners, from 0 to 255.
static uint32_t cover(int x, int y, int w, int h, float r) {
    float dx = max(max(r - ((float)x + .5f), (float)x + .5f - ((float)w - r)), 0), dy = max(max(r - ((float)y + .5f), (float)y + .5f - ((float)h - r)), 0);
    return (uint32_t)(255 * max(0, min(1, r - sqrtf(dx * dx + dy * dy) + .5f)));
}

static void show_frame(Camera *c, Dib *work, const BYTE *top, LONG pitch, int w, int h) {
    if (work->dc == NULL) { // the first one, so the size is known now
        int wide = within(c->area_width * 22 / 100, 96, 640);
        int high = wide * h / w, most = c->area_height * 2 / 5;
        if (high > most) { high = most; wide = high * w / h; }
        wide = within(wide, 16, c->area_width);
        high = max(high, 16);
        if (!dib_open(work, wide, high)) return;
        SetStretchBltMode(work->dc, HALFTONE);
        SetBrushOrgEx(work->dc, 0, 0, NULL);
        AcquireSRWLockExclusive(&c->lock);
        int edge = within(c->area_width / 60, 6, 32);
        c->x = c->corner & 1 ? edge : c->area_width - wide - edge;
        c->y = c->corner & 2 ? edge : c->area_height - high - edge;
        bool ok = dib_open(&c->shown, wide, high);
        ReleaseSRWLockExclusive(&c->lock);
        if (!ok) { dib_close(work); return; }
    }
    BITMAPINFO info = {.bmiHeader = {sizeof(BITMAPINFOHEADER), labs(pitch) / 4, pitch < 0 ? h : -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0}};
    StretchDIBits(work->dc, 0, 0, work->width, work->height, 0, 0, w, h, pitch < 0 ? top + (LONG_PTR)pitch * (h - 1) : top, &info, DIB_RGB_COLORS, SRCCOPY);
    GdiFlush();
    float round = (float)work->width * .07f;
    AcquireSRWLockExclusive(&c->lock);
    for (int y = 0; y < work->height; y++) for (int x = 0; x < work->width; x++) {
        int at = y * work->width + x;
        uint32_t color = work->bits[at], a = cover(x, y, work->width, work->height, round);
        c->shown.bits[at] = a == 255 ? color | 0xFF000000 : a << 24 | (color >> 16 & 255) * a / 255 << 16 | (color >> 8 & 255) * a / 255 << 8 | (color & 255) * a / 255;
    }
    c->fresh = true;
    c->state = CAMERA_ON;
    ReleaseSRWLockExclusive(&c->lock);
}

static HRESULT watch(Camera *c, IMFSourceReader *reader) {
    IMFMediaType *type = NULL;
    UINT64 size = 0;
    UINT32 stride = 0;
    Dib work = {0};
    HRESULT hr = IMFSourceReader_GetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type);
    if (FAILED(hr)) return hr;
    IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size);
    int w = (int)(size >> 32), h = (int)(UINT32)size;
    if (FAILED(IMFMediaType_GetUINT32(type, &MF_MT_DEFAULT_STRIDE, &stride))) stride = (UINT32)(-w * 4); // last row first
    IMFMediaType_Release(type);
    if (w <= 0 || h <= 0) return E_FAIL;
    while (SUCCEEDED(hr)) {
        IMFSample *sample = NULL;
        IMFMediaBuffer *buffer = NULL;
        DWORD flags = 0;
        hr = IMFSourceReader_ReadSample(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, NULL, &sample);
        if (SUCCEEDED(hr) && flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) hr = E_FAIL;
        AcquireSRWLockShared(&c->lock);
        if (c->stopping) hr = E_ABORT;
        ReleaseSRWLockShared(&c->lock);
        if (SUCCEEDED(hr) && sample != NULL && SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &buffer))) {
            IMF2DBuffer *flat = NULL;
            BYTE *data = NULL;
            LONG pitch = (LONG)stride;
            DWORD length = 0;
            if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&flat))) {
                if (SUCCEEDED(IMF2DBuffer_Lock2D(flat, &data, &pitch))) {
                    show_frame(c, &work, data, pitch, w, h);
                    IMF2DBuffer_Unlock2D(flat);
                }
                IMF2DBuffer_Release(flat);
            } else if (SUCCEEDED(IMFMediaBuffer_Lock(buffer, &data, NULL, &length))) {
                if (length >= (DWORD)labs(pitch) * (DWORD)h) show_frame(c, &work, pitch < 0 ? data + (LONG_PTR)-pitch * (h - 1) : data, pitch, w, h);
                IMFMediaBuffer_Unlock(buffer);
            }
            IMFMediaBuffer_Release(buffer);
        }
        if (sample != NULL) IMFSample_Release(sample);
#ifdef TOOLBOX_TEST_CAMERA
        Sleep(33);
#endif
    }
    dib_close(&work);
    return hr;
}

static DWORD WINAPI camera_thread(void *given) {
    Camera *c = given;
    IMFMediaSource *source = NULL;
    IMFSourceReader *reader = NULL;
    IMFAttributes *how = NULL;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    bool started = SUCCEEDED(hr);
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(&how, 1);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetUINT32(how, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
#ifdef TOOLBOX_TEST_CAMERA
    if (SUCCEEDED(hr) && wcsncmp(c->id, L"test:", 5) == 0) hr = MFCreateSourceReaderFromURL(c->id + 5, how, &reader); else
#endif
    {
        if (SUCCEEDED(hr)) hr = find(c, &source);
        if (SUCCEEDED(hr)) {
            AcquireSRWLockExclusive(&c->lock);
            c->source = source;
            if (c->stopping) hr = E_ABORT;
            ReleaseSRWLockExclusive(&c->lock);
        }
        if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromMediaSource(source, how, &reader);
    }
    if (SUCCEEDED(hr)) hr = choose_size(reader, c->area_height / 4);
    if (SUCCEEDED(hr)) hr = watch(c, reader);
    AcquireSRWLockExclusive(&c->lock);
    c->source = NULL;
    c->state = hr == E_ACCESSDENIED ? CAMERA_BLOCKED : CAMERA_MISSING;
    c->fresh = true; // it disappears from the video
    ReleaseSRWLockExclusive(&c->lock);
    if (reader != NULL) IMFSourceReader_Release(reader);
    if (source != NULL) {
        IMFMediaSource_Shutdown(source);
        IMFMediaSource_Release(source);
    }
    if (how != NULL) IMFAttributes_Release(how);
    if (started) MFShutdown();
    CoUninitialize();
    return 0;
}

Camera *camera_open(const wchar_t *id, int width, int height, uint32_t corner) {
    Camera *c = *id != 0 && wcslen(id) < 512 ? calloc(1, sizeof *c) : NULL;
    if (c == NULL) return NULL;
    wcscpy(c->id, id);
    c->area_width = width;
    c->area_height = height;
    c->corner = corner;
    InitializeSRWLock(&c->lock);
    c->thread = CreateThread(NULL, 0, camera_thread, c, 0, NULL);
    if (c->thread != NULL) return c;
    free(c);
    return NULL;
}

int camera_state(Camera *c, bool *fresh) {
    AcquireSRWLockExclusive(&c->lock);
    int state = c->state;
    *fresh = c->fresh;
    c->fresh = false;
    ReleaseSRWLockExclusive(&c->lock);
    return state;
}

void camera_draw(Camera *c, HDC to) {
    AcquireSRWLockShared(&c->lock);
    if (c->state == CAMERA_ON) {
        BLENDFUNCTION how = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        GdiAlphaBlend(to, c->x, c->y, c->shown.width, c->shown.height, c->shown.dc, 0, 0, c->shown.width, c->shown.height, how);
    }
    ReleaseSRWLockShared(&c->lock);
}

void camera_stop(Camera *c) {
    AcquireSRWLockExclusive(&c->lock);
    IMFMediaSource *source = c->source;
    c->stopping = true;
    if (source != NULL) IMFMediaSource_AddRef(source);
    ReleaseSRWLockExclusive(&c->lock);
    if (source == NULL) return;
    IMFMediaSource_Shutdown(source); // its light goes out now
    IMFMediaSource_Release(source);
}

void camera_free(Camera *c) {
    camera_stop(c);
    WaitForSingleObject(c->thread, INFINITE);
    CloseHandle(c->thread);
    dib_close(&c->shown);
    free(c);
}
