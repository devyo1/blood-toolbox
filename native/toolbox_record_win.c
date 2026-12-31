// Records part of a monitor to an MP4 file on its own thread. Pictures stay on the graphics card
// from the desktop to the encoder, so the processor has little to do.
#define COBJMACROS
#include "toolbox_internal.h"
#include <audioclient.h>
#include <codecapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>

#define POOL 12
#define RATE 48000
#define SOURCES 10
#define MIX (RATE * 2) // how much sound can wait to be written
#define SECOND 10000000ll // Media Foundation counts in 100 nanoseconds
#define DROP(type, p) do { if (p) { type##_Release(p); (p) = NULL; } } while (0)

typedef struct Slot { ID3D11Texture2D *texture; IDXGISurface1 *surface; IMFMediaBuffer *buffer; IMFSample *sample; } Slot;

// The speakers, the microphone, or one process of a program. `frames` is how far its sound got.
typedef struct Source { DWORD pid; IAudioClient *client; IAudioCaptureClient *capture; LONGLONG frames; } Source;

typedef struct Recorder {
    ToolboxArea area;
    wchar_t path[1024];
    uint32_t flags;
    HWND tell;
    IDXGIAdapter1 *adapter;
    IDXGIOutput1 *output;
    POINT corner; // of the monitor
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGIOutputDuplication *copy; // none if Windows can't give one: then plain, slower pictures are taken
    IMFDXGIDeviceManager *manager;
    IMFSinkWriter *writer;
    DWORD video, audio;
    Slot clean, pool[POOL], *latest;
    wchar_t microphone[260], program[260], webcam[512];
    Source sources[SOURCES]; // the speakers, the microphone, and the processes of the program
    uint32_t missing;
    Camera *camera;
    int16_t *mix; // both sounds together, in a ring; none without sound
    LONGLONG start, sound_frames, frame; // `frame` is how long one picture lasts
    CURSORINFO pointer;
} Recorder;

// The Windows libraries don't hold these.
static const GUID DEVICES = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID DEVICES_IID = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID CLIENT_IID = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID CAPTURE_IID = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static HANDLE thread, stop_event;

static LONGLONG now_100ns(void) {
    static LARGE_INTEGER rate;
    LARGE_INTEGER count;
    if (rate.QuadPart == 0) QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&count);
    return count.QuadPart / rate.QuadPart * SECOND + count.QuadPart % rate.QuadPart * SECOND / rate.QuadPart;
}

// The monitor with the middle of the area. The area is cut down to it, and to an even size.
static HRESULT choose_monitor(Recorder *r) {
    IDXGIFactory1 *factory = NULL;
    POINT middle = {r->area.x + r->area.width / 2, r->area.y + r->area.height / 2};
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory);
    if (FAILED(hr)) return hr;
    hr = DXGI_ERROR_NOT_FOUND;
    IDXGIAdapter1 *adapter;
    for (UINT i = 0; hr == DXGI_ERROR_NOT_FOUND && IDXGIFactory1_EnumAdapters1(factory, i, &adapter) == S_OK; i++) {
        IDXGIOutput *output;
        for (UINT j = 0; hr == DXGI_ERROR_NOT_FOUND && IDXGIAdapter1_EnumOutputs(adapter, j, &output) == S_OK; j++) {
            DXGI_OUTPUT_DESC desc;
            if (SUCCEEDED(IDXGIOutput_GetDesc(output, &desc)) && PtInRect(&desc.DesktopCoordinates, middle)) {
                RECT m = desc.DesktopCoordinates;
                int left = max(r->area.x, m.left), top = max(r->area.y, m.top);
                int right = min(r->area.x + r->area.width, m.right), bottom = min(r->area.y + r->area.height, m.bottom);
                r->area = (ToolboxArea){left, top, (right - left) & ~1, (bottom - top) & ~1};
                r->corner = (POINT){m.left, m.top};
                hr = IDXGIOutput_QueryInterface(output, &IID_IDXGIOutput1, (void **)&r->output);
                r->adapter = adapter;
                IDXGIAdapter1_AddRef(adapter);
            }
            IDXGIOutput_Release(output);
        }
        IDXGIAdapter1_Release(adapter);
    }
    IDXGIFactory1_Release(factory);
    return hr;
}

static void open_copy(Recorder *r) {
    DXGI_OUTDUPL_DESC desc;
    DROP(IDXGIOutputDuplication, r->copy);
    if (FAILED(IDXGIOutput1_DuplicateOutput(r->output, (IUnknown *)r->device, &r->copy))) { r->copy = NULL; return; }
    IDXGIOutputDuplication_GetDesc(r->copy, &desc);
    // Turned monitors and unusual colors go the slower way.
    if (desc.Rotation > DXGI_MODE_ROTATION_IDENTITY || desc.ModeDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) DROP(IDXGIOutputDuplication, r->copy);
}

static HRESULT open_slot(Recorder *r, Slot *slot, bool sample) {
    D3D11_TEXTURE2D_DESC desc = {(UINT)r->area.width, (UINT)r->area.height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_GDI_COMPATIBLE};
    HRESULT hr = ID3D11Device_CreateTexture2D(r->device, &desc, NULL, &slot->texture);
    if (SUCCEEDED(hr)) hr = ID3D11Texture2D_QueryInterface(slot->texture, &IID_IDXGISurface1, (void **)&slot->surface);
    if (SUCCEEDED(hr) && sample) hr = MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)slot->texture, 0, FALSE, &slot->buffer);
    if (SUCCEEDED(hr) && sample) hr = IMFMediaBuffer_SetCurrentLength(slot->buffer, (DWORD)(r->area.width * r->area.height * 4));
    if (SUCCEEDED(hr) && sample) hr = MFCreateSample(&slot->sample);
    if (SUCCEEDED(hr) && sample) hr = IMFSample_AddBuffer(slot->sample, slot->buffer);
    return hr;
}

static void close_slot(Slot *slot) {
    DROP(IMFSample, slot->sample);
    DROP(IMFMediaBuffer, slot->buffer);
    DROP(IDXGISurface1, slot->surface);
    DROP(ID3D11Texture2D, slot->texture);
}

static void close_source(Source *source) {
    if (source->client != NULL) IAudioClient_Stop(source->client);
    DROP(IAudioCaptureClient, source->capture);
    DROP(IAudioClient, source->client);
    source->pid = 0;
}

static HRESULT start_source(Source *source, DWORD how) {
    WAVEFORMATEX format = {WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0};
    how |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    HRESULT hr = IAudioClient_Initialize(source->client, AUDCLNT_SHAREMODE_SHARED, how, SECOND, 0, &format, NULL);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(source->client, &CAPTURE_IID, (void **)&source->capture);
    if (SUCCEEDED(hr)) hr = IAudioClient_Start(source->client);
    return hr;
}

// Without an id it's the one Windows uses.
static bool open_source(Source *source, bool speakers, const wchar_t *id) {
    IMMDeviceEnumerator *all = NULL;
    IMMDevice *device = NULL;
    HRESULT hr = CoCreateInstance(&DEVICES, NULL, CLSCTX_ALL, &DEVICES_IID, (void **)&all);
    if (SUCCEEDED(hr)) hr = *id != 0 ? IMMDeviceEnumerator_GetDevice(all, id, &device) : IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, speakers ? eRender : eCapture, eConsole, &device);
    if (SUCCEEDED(hr)) hr = IMMDevice_Activate(device, &CLIENT_IID, CLSCTX_ALL, NULL, (void **)&source->client);
    if (SUCCEEDED(hr)) hr = start_source(source, speakers ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
    DROP(IMMDevice, device);
    DROP(IMMDeviceEnumerator, all);
    if (FAILED(hr)) close_source(source);
    return SUCCEEDED(hr);
}

// Listens to every process of the program, also ones that started since. Returns what is missing.
static uint32_t follow_program(Recorder *r) {
    DWORD pids[SOURCES - 2];
    int count = program_processes(r->program, pids, SOURCES - 2);
    bool heard = false;
    for (int i = 2; i < SOURCES; i++) {
        bool here = false;
        for (int j = 0; j < count; j++) if (pids[j] != 0 && r->sources[i].pid == pids[j]) { here = true; pids[j] = 0; }
        if (!here && r->sources[i].pid != 0) close_source(&r->sources[i]);
        heard |= here;
    }
    for (int j = 0, i = 2; j < count; j++) {
        if (pids[j] == 0) continue;
        while (i < SOURCES && r->sources[i].pid != 0) i++;
        if (i == SOURCES) break;
        Source *source = &r->sources[i];
        *source = (Source){0};
        HRESULT hr = open_process_sound(pids[j], &source->client);
        if (SUCCEEDED(hr)) hr = start_source(source, AUDCLNT_STREAMFLAGS_LOOPBACK);
        if (FAILED(hr)) { close_source(source); continue; }
        source->pid = pids[j];
        heard = true;
    }
    return heard ? 0 : count > 0 ? 1 : 32;
}

// Returns the wanted sounds that don't work, as in blood_toolbox.h.
static uint32_t open_sound(Recorder *r) {
    uint32_t missing = 0;
    if (r->flags & 5) r->mix = calloc(MIX, 4);
    bool program = r->flags & 1 && r->program[0] != 0 && r->mix != NULL; // it may still start
    if (program) missing |= follow_program(r);
    else if (r->flags & 1 && (r->mix == NULL || !open_source(&r->sources[0], true, L""))) missing |= 1;
    if (r->flags & 4 && r->mix == NULL) missing |= 4;
    else if (r->flags & 4 && !open_source(&r->sources[1], false, r->microphone)) missing |= r->microphone[0] != 0 && open_source(&r->sources[1], false, L"") ? 64 : 4;
    if (!program && r->sources[0].capture == NULL && r->sources[1].capture == NULL) {
        free(r->mix);
        r->mix = NULL;
    }
    return missing;
}

static HRESULT open_file(Recorder *r, bool hardware) {
    IMFAttributes *how = NULL;
    IMFMediaType *out = NULL, *in = NULL;
    UINT32 w = (UINT32)r->area.width, h = (UINT32)r->area.height;
    HRESULT hr = MFCreateAttributes(&how, 3);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetUINT32(how, &MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware);
    if (SUCCEEDED(hr) && hardware) hr = IMFAttributes_SetUnknown(how, &MF_SINK_WRITER_D3D_MANAGER, (IUnknown *)r->manager);
    if (SUCCEEDED(hr)) hr = MFCreateSinkWriterFromURL(r->path, NULL, how, &r->writer);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&out);
    if (SUCCEEDED(hr)) {
        // About 12 million bits a second for 1920 by 1080, half as many or twice as many.
        uint64_t bits = (uint64_t)w * h * (r->flags & 32 ? 3 : r->flags & 64 ? 12 : 6);
        if (r->flags & 16) bits = bits * 2 / 3;
        UINT32 rate = (UINT32)max(r->flags & 32 ? 800000 : 1500000, min(bits, 60000000)), pictures = r->flags & 16 ? 30 : 60;
        IMFMediaType_SetGUID(out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(out, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
        IMFMediaType_SetUINT32(out, &MF_MT_AVG_BITRATE, rate);
        IMFMediaType_SetUINT32(out, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        IMFMediaType_SetUINT32(out, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        IMFMediaType_SetUINT32(out, &MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        IMFMediaType_SetUINT32(out, &MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        // Windows turns pictures up to 576 lines high into the older kind of colors, so say so.
        IMFMediaType_SetUINT32(out, &MF_MT_YUV_MATRIX, h > 576 ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601);
        IMFMediaType_SetUINT32(out, &MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        IMFMediaType_SetUINT64(out, &MF_MT_FRAME_SIZE, (UINT64)w << 32 | h);
        IMFMediaType_SetUINT64(out, &MF_MT_FRAME_RATE, (UINT64)pictures << 32 | 1);
        IMFMediaType_SetUINT64(out, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
        hr = IMFSinkWriter_AddStream(r->writer, out, &r->video);
    }
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in);
    if (SUCCEEDED(hr)) {
        IMFMediaType_SetGUID(in, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(in, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
        IMFMediaType_SetUINT32(in, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        IMFMediaType_SetUINT32(in, &MF_MT_DEFAULT_STRIDE, w * 4); // top row first
        IMFMediaType_SetUINT64(in, &MF_MT_FRAME_SIZE, (UINT64)w << 32 | h);
        IMFMediaType_SetUINT64(in, &MF_MT_FRAME_RATE, (UINT64)(r->flags & 16 ? 30 : 60) << 32 | 1);
        IMFMediaType_SetUINT64(in, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
        hr = IMFSinkWriter_SetInputMediaType(r->writer, r->video, in, NULL);
    }
    DROP(IMFMediaType, out);
    DROP(IMFMediaType, in);
    if (SUCCEEDED(hr) && r->mix != NULL) {
        hr = MFCreateMediaType(&out);
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in);
        IMFMediaType *both[] = {out, in};
        for (int i = 0; SUCCEEDED(hr) && i < 2; i++) {
            IMFMediaType_SetGUID(both[i], &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
            IMFMediaType_SetGUID(both[i], &MF_MT_SUBTYPE, i == 0 ? &MFAudioFormat_AAC : &MFAudioFormat_PCM);
            IMFMediaType_SetUINT32(both[i], &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            IMFMediaType_SetUINT32(both[i], &MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
            IMFMediaType_SetUINT32(both[i], &MF_MT_AUDIO_NUM_CHANNELS, 2);
            IMFMediaType_SetUINT32(both[i], &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, i == 0 ? 20000 : RATE * 4);
            if (i == 1) IMFMediaType_SetUINT32(both[i], &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        }
        if (SUCCEEDED(hr)) hr = IMFSinkWriter_AddStream(r->writer, out, &r->audio);
        if (SUCCEEDED(hr)) hr = IMFSinkWriter_SetInputMediaType(r->writer, r->audio, in, NULL);
        DROP(IMFMediaType, out);
        DROP(IMFMediaType, in);
    }
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_BeginWriting(r->writer);
    DROP(IMFAttributes, how);
    if (FAILED(hr)) DROP(IMFSinkWriter, r->writer);
    return hr;
}

// Writes the mixed sound up to here and makes room for what comes later.
static HRESULT put_sound(Recorder *r, LONGLONG until) {
    HRESULT hr = S_OK;
    while (SUCCEEDED(hr) && r->sound_frames < until) {
        LONGLONG place = r->sound_frames % MIX;
        DWORD part = (DWORD)min(min(until - r->sound_frames, RATE / 10), MIX - place), size = part * 4;
        int16_t *samples = r->mix + place * 2;
        IMFMediaBuffer *buffer = NULL;
        IMFSample *sample = NULL;
        BYTE *to = NULL;
        hr = MFCreateMemoryBuffer(size, &buffer);
        if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(buffer, &to, NULL, NULL);
        if (SUCCEEDED(hr)) {
            memcpy(to, samples, size);
            IMFMediaBuffer_Unlock(buffer);
            IMFMediaBuffer_SetCurrentLength(buffer, size);
            hr = MFCreateSample(&sample);
        }
        if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(sample, buffer);
        if (SUCCEEDED(hr)) {
            IMFSample_SetSampleTime(sample, r->sound_frames * SECOND / RATE);
            IMFSample_SetSampleDuration(sample, part * SECOND / RATE);
            hr = IMFSinkWriter_WriteSample(r->writer, r->audio, sample);
        }
        DROP(IMFSample, sample);
        DROP(IMFMediaBuffer, buffer);
        memset(samples, 0, size);
        r->sound_frames += part;
    }
    return hr;
}

// Adds sound to what is there already.
static HRESULT mix_in(Recorder *r, const int16_t *from, LONGLONG place, LONGLONG frames) {
    LONGLONG late = max(r->sound_frames - place, 0); // that part is written already
    HRESULT hr = put_sound(r, place + frames - MIX);
    for (LONGLONG i = late; i < frames; i++) {
        int16_t *to = r->mix + (place + i) % MIX * 2;
        for (int side = 0; side < 2; side++) to[side] = (int16_t)max(-32768, min(32767, to[side] + from[i * 2 + side]));
    }
    return hr;
}

// Moves on whatever was heard. Windows says nothing while the speakers are silent, so every piece goes
// to its place in time, or the sound would slip away from the picture.
static HRESULT take_sound(Recorder *r, LONGLONG until) {
    HRESULT hr = S_OK;
    if (r->mix == NULL) return S_OK;
    for (int i = 0; i < SOURCES; i++) {
        Source *source = &r->sources[i];
        UINT32 frames = 0;
        while (SUCCEEDED(hr) && source->capture != NULL && SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(source->capture, &frames)) && frames > 0) {
            BYTE *data;
            DWORD flags;
            UINT64 at;
            if (IAudioCaptureClient_GetBuffer(source->capture, &data, &frames, &flags, NULL, &at) != S_OK) break;
            LONGLONG place = flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR ? source->frames : ((LONGLONG)at - r->start) * RATE / SECOND, skip = 0;
            // Small differences are only the clock's.
            if (place > source->frames + RATE / 50) source->frames = place;
            if (place < source->frames - RATE / 50) skip = min(source->frames - place, (LONGLONG)frames);
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) hr = mix_in(r, (const int16_t *)data + skip * 2, source->frames, frames - skip);
            source->frames += frames - skip;
            IAudioCaptureClient_ReleaseBuffer(source->capture, frames);
        }
    }
    if (SUCCEEDED(hr)) hr = put_sound(r, (until - r->start) * RATE / SECOND);
    return hr;
}

static void plain_picture(Recorder *r) {
    HDC to, screen = GetDC(NULL);
    if (SUCCEEDED(IDXGISurface1_GetDC(r->clean.surface, TRUE, &to))) {
        BitBlt(to, 0, 0, r->area.width, r->area.height, screen, r->area.x, r->area.y, SRCCOPY);
        IDXGISurface1_ReleaseDC(r->clean.surface, NULL);
    }
    ReleaseDC(NULL, screen);
}

// True if the desktop changed since last time.
static bool new_picture(Recorder *r) {
    if (r->copy == NULL) {
        plain_picture(r);
        return true;
    }
    DXGI_OUTDUPL_FRAME_INFO info;
    IDXGIResource *found = NULL;
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(r->copy, 0, &info, &found);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return false;
    if (FAILED(hr)) { // another program went full screen, or the computer was locked
        open_copy(r);
        return false;
    }
    bool changed = info.LastPresentTime.QuadPart != 0;
    ID3D11Texture2D *desktop = NULL;
    if (changed && SUCCEEDED(IDXGIResource_QueryInterface(found, &IID_ID3D11Texture2D, (void **)&desktop))) {
        UINT left = (UINT)(r->area.x - r->corner.x), top = (UINT)(r->area.y - r->corner.y);
        D3D11_BOX box = {left, top, 0, left + (UINT)r->area.width, top + (UINT)r->area.height, 1};
        ID3D11DeviceContext_CopySubresourceRegion(r->context, (ID3D11Resource *)r->clean.texture, 0, 0, 0, 0, (ID3D11Resource *)desktop, 0, &box);
        ID3D11Texture2D_Release(desktop);
    }
    IDXGIResource_Release(found);
    IDXGIOutputDuplication_ReleaseFrame(r->copy);
    return changed;
}

static void draw_pointer(Recorder *r, Slot *slot) {
    ICONINFO icon;
    HDC dc;
    if (!(r->pointer.flags & CURSOR_SHOWING) || !GetIconInfo(r->pointer.hCursor, &icon)) return;
    int x = r->pointer.ptScreenPos.x - (int)icon.xHotspot - r->area.x, y = r->pointer.ptScreenPos.y - (int)icon.yHotspot - r->area.y;
    if (icon.hbmMask != NULL) DeleteObject(icon.hbmMask);
    if (icon.hbmColor != NULL) DeleteObject(icon.hbmColor);
    if (x > r->area.width || y > r->area.height || x < -256 || y < -256) return;
    if (FAILED(IDXGISurface1_GetDC(slot->surface, FALSE, &dc))) return;
    DrawIconEx(dc, x, y, r->pointer.hCursor, 0, 0, 0, NULL, DI_NORMAL);
    IDXGISurface1_ReleaseDC(slot->surface, NULL);
}

static void draw_camera(Recorder *r, Slot *slot) {
    HDC dc;
    if (FAILED(IDXGISurface1_GetDC(slot->surface, FALSE, &dc))) return;
    camera_draw(r->camera, dc);
    IDXGISurface1_ReleaseDC(slot->surface, NULL);
}

// A picture the encoder is done with, or none.
static Slot *free_slot(Recorder *r) {
    for (int i = 0; i < POOL; i++) {
        Slot *slot = &r->pool[i];
        if (slot->texture == NULL) return SUCCEEDED(open_slot(r, slot, true)) ? slot : NULL;
        IMFSample_AddRef(slot->sample);
        IMFMediaBuffer_AddRef(slot->buffer);
        ULONG samples = IMFSample_Release(slot->sample), buffers = IMFMediaBuffer_Release(slot->buffer);
        if (samples == 1 && buffers == 2) return slot;
    }
    return NULL;
}

// Writes the picture as it is now, or the latest written one again.
static HRESULT put_picture(Recorder *r, LONGLONG at, bool again) {
    Slot *slot = free_slot(r);
    if (slot == NULL) return S_FALSE; // the encoder is behind; leave one out
    Slot *from = again ? r->latest : &r->clean;
    if (slot != from) ID3D11DeviceContext_CopyResource(r->context, (ID3D11Resource *)slot->texture, (ID3D11Resource *)from->texture);
    if (!again && r->camera != NULL) draw_camera(r, slot);
    if (!again && !(r->flags & 8)) draw_pointer(r, slot);
    r->latest = slot;
    IMFSample_SetSampleTime(slot->sample, at - r->start);
    IMFSample_SetSampleDuration(slot->sample, r->frame);
    return IMFSinkWriter_WriteSample(r->writer, r->video, slot->sample);
}

// Tells what is missing if that changed.
static void tell(Recorder *r, uint32_t missing) {
    if (missing == r->missing) return;
    r->missing = missing;
    if (r->tell != NULL) PostMessageW(r->tell, RECORDED_MESSAGE, 1, (LPARAM)missing);
}

static HRESULT record(Recorder *r) {
    HRESULT hr = S_OK;
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 2 /* high resolution */, TIMER_ALL_ACCESS);
    if (timer == NULL) timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    HANDLE waits[] = {stop_event, timer};
    plain_picture(r); // in case nothing moves at first
    r->start = now_100ns();
    if (r->tell != NULL) PostMessageW(r->tell, RECORDED_MESSAGE, 1, (LPARAM)r->missing); // it runs
    LONGLONG tick = r->start, written = 0, last = 0, looked = r->start;
    bool pending = true;
    while (SUCCEEDED(hr)) {
        CURSORINFO pointer = {.cbSize = sizeof pointer};
        GetCursorInfo(&pointer);
        if (new_picture(r)) pending = true;
        if (!(r->flags & 8) && (pointer.flags != r->pointer.flags || pointer.hCursor != r->pointer.hCursor || pointer.ptScreenPos.x != r->pointer.ptScreenPos.x || pointer.ptScreenPos.y != r->pointer.ptScreenPos.y)) pending = true;
        r->pointer = pointer;
        if (r->camera != NULL) {
            bool fresh;
            int state = camera_state(r->camera, &fresh);
            if (fresh) pending = true;
            tell(r, (r->missing & ~24u) | (state == CAMERA_MISSING ? 8u : state == CAMERA_BLOCKED ? 16u : 0u));
        }
        LONGLONG now = now_100ns();
        if (r->mix != NULL && r->flags & 1 && r->program[0] != 0 && now - looked > 2 * SECOND) {
            tell(r, (r->missing & ~33u) | follow_program(r));
            looked = now;
        }
        // Nothing is written while nothing changes, but players like to see a picture now and then.
        if (pending || now - written > SECOND / 2) {
            // Windows fills a gap with whichever picture is nearer in time, so after a still while the
            // new one would show too early. The old one again, right before it, prevents that.
            if (r->latest != NULL && now - written > r->frame * 2) hr = put_picture(r, now - r->frame, true);
            if (hr == S_OK) hr = put_picture(r, now, false);
            if (hr == S_OK) { pending = false; written = last = now; }
        }
        // Sound arrives a little late.
        if (SUCCEEDED(hr)) hr = take_sound(r, now - SECOND / 4);
        tick += r->frame;
        if (tick < now - SECOND / 10) tick = now;
        LARGE_INTEGER due = {.QuadPart = -max(tick - now_100ns(), 10000)};
        SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
        if (WaitForMultipleObjects(2, waits, FALSE, 1000) == WAIT_OBJECT_0) break;
    }
    LONGLONG end = now_100ns();
    if (r->camera != NULL) camera_stop(r->camera);
    if (SUCCEEDED(hr)) hr = take_sound(r, end);
    // The last picture again, so the video is as long as the recording.
    for (int i = 0; SUCCEEDED(hr) && end - last > r->frame && i < 20; i++) {
        hr = put_picture(r, end, false);
        if (hr == S_OK) break;
        Sleep(10);
    }
    CloseHandle(timer);
    return hr;
}

static DWORD WINAPI record_thread(void *given) {
    Recorder *r = given;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    UINT token = 0;
    if (SUCCEEDED(hr)) hr = choose_monitor(r);
    if (SUCCEEDED(hr) && (r->area.width < 32 || r->area.height < 32)) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) hr = D3D11CreateDevice((IDXGIAdapter *)r->adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &r->device, NULL, &r->context);
    if (SUCCEEDED(hr)) {
        ID3D10Multithread *lock = NULL;
        if (SUCCEEDED(ID3D11Device_QueryInterface(r->device, &IID_ID3D10Multithread, (void **)&lock))) {
            ID3D10Multithread_SetMultithreadProtected(lock, TRUE); // the encoder uses it from other threads
            ID3D10Multithread_Release(lock);
        }
        hr = MFCreateDXGIDeviceManager(&token, &r->manager);
    }
    if (SUCCEEDED(hr)) hr = IMFDXGIDeviceManager_ResetDevice(r->manager, (IUnknown *)r->device, token);
    if (SUCCEEDED(hr)) hr = open_slot(r, &r->clean, false);
    if (SUCCEEDED(hr)) {
        r->missing = open_sound(r);
        open_copy(r);
        hr = r->flags & 2 ? E_FAIL : open_file(r, true);
        if (FAILED(hr)) hr = open_file(r, false); // no encoder on the graphics card, or not for this size
    }
    if (SUCCEEDED(hr)) {
        if (r->flags & 128) {
            r->camera = camera_open(r->webcam, r->area.width, r->area.height, r->flags >> 8 & 3);
            if (r->camera == NULL) r->missing |= 8;
        }
        hr = record(r);
        HRESULT closed = IMFSinkWriter_Finalize(r->writer);
        if (SUCCEEDED(hr)) hr = closed;
    }
    for (int i = 0; i < SOURCES; i++) close_source(&r->sources[i]);
    if (r->camera != NULL) camera_free(r->camera);
    free(r->mix);
    DROP(IMFSinkWriter, r->writer);
    for (int i = 0; i < POOL; i++) close_slot(&r->pool[i]);
    close_slot(&r->clean);
    DROP(IDXGIOutputDuplication, r->copy);
    DROP(IMFDXGIDeviceManager, r->manager);
    DROP(ID3D11DeviceContext, r->context);
    DROP(ID3D11Device, r->device);
    DROP(IDXGIOutput1, r->output);
    DROP(IDXGIAdapter1, r->adapter);
    MFShutdown();
    CoUninitialize();
    if (FAILED(hr)) DeleteFileW(r->path); // it can't be played
    if (r->tell != NULL) PostMessageW(r->tell, RECORDED_MESSAGE, 0, (LPARAM)hr);
    free(r);
    return (DWORD)hr;
}

// Takes the next id off the front.
static void take_id(const uint8_t **from, const uint8_t *end, wchar_t *out, int room) {
    const uint8_t *start = *from;
    while (*from < end && **from != 31) ++*from;
    int units = *from > start ? MultiByteToWideChar(CP_UTF8, 0, (const char *)start, (int)(*from - start), out, room - 1) : 0;
    out[units] = 0;
    if (*from < end) ++*from;
}

int32_t blood_toolbox_record(const ToolboxArea *area, const uint8_t *path, size_t len, uint32_t flags, const uint8_t *sources, size_t sources_len) {
    blood_toolbox_record_wait();
    Recorder *r = calloc(1, sizeof *r);
    if (r == NULL) return TOOLBOX_NO_MEMORY;
    r->area = *area;
    r->flags = flags;
    r->frame = SECOND / (flags & 16 ? 30 : 60);
    r->tell = hidden_window();
    if (len == 0 || len > 1000 || MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)len, r->path, 1023) <= 0) {
        free(r);
        return TOOLBOX_INVALID;
    }
    const uint8_t *end = sources + sources_len;
    take_id(&sources, end, r->microphone, 260);
    take_id(&sources, end, r->program, 260);
    take_id(&sources, end, r->webcam, 512);
    if (stop_event == NULL) stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ResetEvent(stop_event);
    thread = CreateThread(NULL, 0, record_thread, r, 0, NULL);
    if (thread != NULL) return TOOLBOX_OK;
    free(r);
    return TOOLBOX_FAILED;
}

void blood_toolbox_record_stop(void) { if (thread != NULL) SetEvent(stop_event); }

int32_t blood_toolbox_record_wait(void) {
    DWORD code = 0;
    if (thread == NULL) return TOOLBOX_OK;
    SetEvent(stop_event);
    WaitForSingleObject(thread, INFINITE);
    GetExitCodeThread(thread, &code);
    CloseHandle(thread);
    thread = NULL;
    return SUCCEEDED((HRESULT)code) ? TOOLBOX_OK : TOOLBOX_FAILED;
}
