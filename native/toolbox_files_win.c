// Files, folders, and running a second copy of the toolbox for macros.
#define COBJMACROS
#include "toolbox_internal.h"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdlib.h>

static bool widen(const uint8_t *text, size_t len, wchar_t *out, int room) {
    int units = len > 0 && len < 4000 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, out, room - 2) : 0;
    out[units] = out[units + 1] = 0; // two, as some functions want
    for (int i = 0; i < units; i++) if (out[i] == L'/') out[i] = L'\\';
    return units > 0;
}

static int32_t narrow(const wchar_t *text, uint8_t *out, size_t room, uint64_t *used) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, (char *)out, (int)room, NULL, NULL);
    *used = bytes > 0 ? (uint64_t)bytes - 1 : 0;
    for (uint64_t i = 0; i < *used; i++) if (out[i] == '\\') out[i] = '/';
    return bytes > 0 ? TOOLBOX_OK : TOOLBOX_INVALID;
}

typedef struct Save { uint8_t *pixels; uint32_t width, height; wchar_t path[1024]; } Save;
static volatile LONG saving;

static DWORD WINAPI save_thread(void *given) {
    Save *s = given;
    // {557CF406-1A04-11D3-9A73-0000F81EF32E} is PNG, and ...401 JPEG.
    CLSID kind = {0x557CF406, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
    const wchar_t *dot = wcsrchr(s->path, L'.');
    if (dot != NULL && (_wcsicmp(dot, L".jpg") == 0 || _wcsicmp(dot, L".jpeg") == 0)) kind.Data1 = 0x557CF401;
    size_t all = (size_t)s->width * s->height;
    for (size_t i = 0; i < all; i++) {
        uint8_t red = s->pixels[i * 4];
        s->pixels[i * 4] = s->pixels[i * 4 + 2];
        s->pixels[i * 4 + 2] = red;
    }
    void *image = NULL;
    // Written beside its place first, so nobody ever sees half a picture.
    wchar_t draft[1040];
    wsprintfW(draft, L"%s.part", s->path);
    int status = GdipCreateBitmapFromScan0((INT)s->width, (INT)s->height, (INT)s->width * 4, 0x00022009 /* no alpha */, s->pixels, &image);
    if (status == 0) status = GdipSaveImageToFile(image, draft, &kind, NULL);
    if (image != NULL) GdipDisposeImage(image);
    if (status == 0) status = MoveFileExW(draft, s->path, MOVEFILE_REPLACE_EXISTING) ? 0 : 1;
    else DeleteFileW(draft);
    free(s->pixels);
    free(s);
    InterlockedDecrement(&saving);
    PostMessageW(hidden_window(), SAVED_MESSAGE, 0, status);
    return 0;
}

int32_t blood_toolbox_save(const uint8_t *pixels, size_t len, uint32_t width, uint32_t height, const uint8_t *path, size_t path_len) {
    if (width == 0 || height == 0 || len != (size_t)width * height * 4) return TOOLBOX_INVALID;
    Save *s = calloc(1, sizeof *s);
    uint8_t *copy = malloc(len);
    if (s == NULL || copy == NULL || !widen(path, path_len, s->path, 1024)) {
        free(s);
        free(copy);
        return TOOLBOX_NO_MEMORY;
    }
    memcpy(copy, pixels, len);
    s->pixels = copy;
    s->width = width;
    s->height = height;
    InterlockedIncrement(&saving);
    HANDLE thread = CreateThread(NULL, 0, save_thread, s, 0, NULL);
    if (thread == NULL) {
        InterlockedDecrement(&saving);
        free(copy);
        free(s);
        return TOOLBOX_FAILED;
    }
    CloseHandle(thread);
    return TOOLBOX_OK;
}

void finish_saving(void) { for (int i = 0; saving > 0 && i < 500; i++) Sleep(10); }

int32_t blood_toolbox_save_as(uint32_t surface, uint32_t video, const uint8_t *name, size_t len, uint8_t *out, size_t room, uint64_t *used) {
    wchar_t path[1024];
    *used = 0;
    if (!widen(name, len, path, 1024)) path[0] = 0;
    OPENFILENAMEW ask = {.lStructSize = sizeof ask, .hwndOwner = surface_window(surface), .lpstrFile = path, .nMaxFile = 1024,
        .lpstrFilter = video ? L"Video (*.mp4)\0*.mp4\0" : L"Picture (*.png)\0*.png\0Smaller picture (*.jpg)\0*.jpg\0",
        .lpstrDefExt = video ? L"mp4" : L"png", .lpstrTitle = L"Save as", .Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY};
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BOOL chosen = GetSaveFileNameW(&ask);
    CoUninitialize();
    forget_events();
    if (!chosen) return TOOLBOX_CANCELLED;
    wchar_t *dot = wcsrchr(path, L'.');
    if (!video && ask.nFilterIndex == 2 && dot != NULL && _wcsicmp(dot, L".png") == 0) wcscpy_s(dot, 5, L".jpg");
    return narrow(path, out, room, used);
}

int32_t blood_toolbox_pick_folder(uint32_t surface, const uint8_t *from, size_t len, uint8_t *out, size_t room, uint64_t *used) {
    static const GUID dialog = {0xDC1C5A9C, 0xE88A, 0x4DDE, {0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}};
    static const GUID dialog_iid = {0xD57C7288, 0xD4AD, 0x4768, {0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60}};
    static const GUID item_iid = {0x43826D1E, 0xE718, 0x42EE, {0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}};
    IFileOpenDialog *ask = NULL;
    IShellItem *start = NULL, *chosen = NULL;
    wchar_t wide[1024], *path = NULL;
    DWORD options = 0;
    *used = 0;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HRESULT hr = CoCreateInstance(&dialog, NULL, CLSCTX_INPROC_SERVER, &dialog_iid, (void **)&ask);
    if (SUCCEEDED(hr)) hr = IFileOpenDialog_GetOptions(ask, &options);
    if (SUCCEEDED(hr)) hr = IFileOpenDialog_SetOptions(ask, options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    if (SUCCEEDED(hr)) {
        IFileOpenDialog_SetTitle(ask, L"Choose a folder");
        if (widen(from, len, wide, 1024) && SUCCEEDED(SHCreateItemFromParsingName(wide, NULL, &item_iid, (void **)&start))) {
            IFileOpenDialog_SetFolder(ask, start);
            IShellItem_Release(start);
        }
        hr = IFileOpenDialog_Show(ask, surface_window(surface));
    }
    if (SUCCEEDED(hr)) hr = IFileOpenDialog_GetResult(ask, &chosen);
    if (SUCCEEDED(hr)) hr = IShellItem_GetDisplayName(chosen, SIGDN_FILESYSPATH, &path);
    int32_t status = SUCCEEDED(hr) ? narrow(path, out, room, used) : hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? TOOLBOX_CANCELLED : TOOLBOX_FAILED;
    CoTaskMemFree(path);
    if (chosen != NULL) IShellItem_Release(chosen);
    if (ask != NULL) IFileOpenDialog_Release(ask);
    CoUninitialize();
    forget_events();
    return status;
}

int32_t blood_toolbox_folder(uint32_t which, uint8_t *out, size_t room, uint64_t *used) {
    static const GUID known[] = {
        {0x18989B1D, 0x99B5, 0x455B, {0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC}}, // Videos
        {0xFDD39AD0, 0x238F, 0x46AF, {0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7}}, // Documents
        {0x33E28130, 0x4E1E, 0x4676, {0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB}}, // Pictures
    };
    wchar_t *path = NULL;
    *used = 0;
    if (which > 2) return TOOLBOX_INVALID;
    int32_t status = SUCCEEDED(SHGetKnownFolderPath(&known[which], 0, NULL, &path)) ? narrow(path, out, room, used) : TOOLBOX_FAILED;
    CoTaskMemFree(path);
    return status;
}

int32_t blood_toolbox_open(const uint8_t *path, size_t len, uint32_t how) {
    wchar_t wide[1024], line[1100];
    if (!widen(path, len, wide, 1024)) return TOOLBOX_INVALID;
    HINSTANCE done;
    if (how == 1) { // in its folder
        wsprintfW(line, L"/select,\"%s\"", wide);
        done = ShellExecuteW(NULL, NULL, L"explorer.exe", line, NULL, SW_SHOWNORMAL);
    } else if (how == 2) { // as text
        wsprintfW(line, L"\"%s\"", wide);
        done = ShellExecuteW(NULL, NULL, L"notepad.exe", line, NULL, SW_SHOWNORMAL);
    } else done = ShellExecuteW(NULL, NULL, wide, NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)done > 32 ? TOOLBOX_OK : TOOLBOX_FAILED;
}

int32_t blood_toolbox_recycle(const uint8_t *path, size_t len) {
    wchar_t wide[1024];
    if (!widen(path, len, wide, 1024)) return TOOLBOX_INVALID;
    SHFILEOPSTRUCTW work = {.wFunc = FO_DELETE, .pFrom = wide, .fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI};
    return SHFileOperationW(&work) == 0 && !work.fAnyOperationsAborted ? TOOLBOX_OK : TOOLBOX_FAILED;
}

int32_t blood_toolbox_copy_file(const uint8_t *path, size_t len) {
    wchar_t wide[1024];
    if (!widen(path, len, wide, 1024)) return TOOLBOX_INVALID;
    size_t size = (wcslen(wide) + 2) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + size);
    DROPFILES *drop = memory != NULL ? GlobalLock(memory) : NULL;
    if (drop == NULL) return TOOLBOX_NO_MEMORY;
    drop->pFiles = sizeof *drop;
    drop->fWide = TRUE;
    memcpy(drop + 1, wide, size - sizeof(wchar_t));
    GlobalUnlock(memory);
    bool open = false;
    for (int i = 0; !open && i < 50; i++) if (!(open = OpenClipboard(hidden_window()))) Sleep(10);
    bool given = open && EmptyClipboard() && SetClipboardData(CF_HDROP, memory) != NULL;
    if (open) CloseClipboard();
    if (!given) GlobalFree(memory);
    return given ? TOOLBOX_OK : TOOLBOX_FAILED;
}

// ---- Second copies, so a macro that is stuck never holds up the toolbox

#define CHILDREN 3
typedef struct Child { HANDLE process, wait, out, stop; } Child;
static Child children[CHILDREN];
static HANDLE job;

static void CALLBACK child_ended(void *slot, BOOLEAN timed_out) {
    (void)timed_out;
    PostMessageW(hidden_window(), CHILD_MESSAGE, (WPARAM)slot, 0);
}

static void forget_child(Child *c) {
    if (c->wait != NULL) UnregisterWaitEx(c->wait, INVALID_HANDLE_VALUE);
    if (c->process != NULL) CloseHandle(c->process);
    if (c->out != NULL) CloseHandle(c->out);
    if (c->stop != NULL) CloseHandle(c->stop);
    memset(c, 0, sizeof *c);
}

int32_t blood_toolbox_child(uint32_t slot, const uint8_t *mode, size_t len, const uint8_t *given, size_t given_len) {
    wchar_t self[1024], word[64], line[1300], stop[64];
    if (slot >= CHILDREN || len > 40 || given_len > 60000 || !widen(mode, len, word, 64)) return TOOLBOX_INVALID;
    if (children[slot].process != NULL) return TOOLBOX_RUNNING;
    DWORD units = GetModuleFileNameW(NULL, self, 1024);
    if (units == 0 || units >= 1024) return TOOLBOX_FAILED;
    // The last word names the event that asks it to stop.
    wsprintfW(stop, L"BloodToolboxStop-%lu-%u", GetCurrentProcessId(), slot);
    wsprintfW(line, L"\"%s\" %s %s", self, word, stop);
    if (job == NULL) { // they end when the toolbox does, however it ends
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {.BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE}};
        job = CreateJobObjectW(NULL, NULL);
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    }
    SECURITY_ATTRIBUTES shared = {sizeof shared, NULL, TRUE};
    HANDLE in_read = NULL, in_write = NULL, out_read = NULL, out_write = NULL;
    PROCESS_INFORMATION made = {0};
    BOOL ok = CreatePipe(&in_read, &in_write, &shared, 1 << 18) && CreatePipe(&out_read, &out_write, &shared, 1 << 18);
    if (ok) {
        SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in_read, .hStdOutput = out_write, .hStdError = out_write};
        ok = CreateProcessW(self, line, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &start, &made);
    }
    if (ok) {
        DWORD written;
        AssignProcessToJobObject(job, made.hProcess);
        if (given_len > 0) WriteFile(in_write, given, (DWORD)given_len, &written, NULL);
        children[slot].process = made.hProcess;
        children[slot].stop = CreateEventW(NULL, TRUE, FALSE, stop);
        if (children[slot].stop != NULL) ResetEvent(children[slot].stop);
        children[slot].out = out_read;
        out_read = NULL;
        ResumeThread(made.hThread);
        CloseHandle(made.hThread);
        RegisterWaitForSingleObject(&children[slot].wait, made.hProcess, child_ended, (void *)(ULONG_PTR)slot, INFINITE, WT_EXECUTEONLYONCE);
    }
    if (in_read != NULL) CloseHandle(in_read);
    if (in_write != NULL) CloseHandle(in_write);
    if (out_read != NULL) CloseHandle(out_read);
    if (out_write != NULL) CloseHandle(out_write);
    return ok ? TOOLBOX_OK : TOOLBOX_FAILED;
}

// After a TOOLBOX_CHILD event: how it went, and what it said.
int32_t blood_toolbox_child_result(uint32_t slot, uint32_t *code, uint8_t *out, size_t room, uint64_t *used) {
    *used = 0;
    *code = 1;
    if (slot >= CHILDREN || children[slot].process == NULL) return TOOLBOX_INVALID;
    DWORD exit = 1, size = 0;
    GetExitCodeProcess(children[slot].process, &exit);
    if (exit == STILL_ACTIVE) return TOOLBOX_RUNNING;
    *code = exit;
    while (*used < room && ReadFile(children[slot].out, out + *used, (DWORD)(room - *used), &size, NULL) && size > 0) *used += size;
    forget_child(&children[slot]);
    return TOOLBOX_OK;
}

void blood_toolbox_child_stop(uint32_t slot) { if (slot < CHILDREN && children[slot].stop != NULL) SetEvent(children[slot].stop); }

// In the second copy: whether it was asked to stop.
uint32_t blood_toolbox_stopping(void) {
    static HANDLE stop;
    if (stop == NULL) {
        const wchar_t *name = wcsrchr(GetCommandLineW(), L' ');
        if (name != NULL) stop = OpenEventW(SYNCHRONIZE, FALSE, name + 1);
    }
    return stop != NULL && WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
}

void blood_toolbox_child_end(uint32_t slot) {
    if (slot >= CHILDREN || children[slot].process == NULL) return;
    TerminateProcess(children[slot].process, 1);
    WaitForSingleObject(children[slot].process, 2000);
    forget_child(&children[slot]);
}
