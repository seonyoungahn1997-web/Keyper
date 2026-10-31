#define WIN32_LEAN_AND_MEAN
#include "raw_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { HANDLE handle; char id[KP_ID]; uint64_t sequence; int used; } RawDevice;
struct KpRawInput { KpApp *app; HWND target; RawDevice devices[KP_MAX_DEVICES]; LARGE_INTEGER frequency; uint64_t session; int failed; };

static void fail(KpRawInput *raw) {
    if (!raw->failed) kp_app_input_fault(raw->app, "Raw Input read/identity/device-limit error. Restart input receiver; no uncertain device identity will be allowed.");
    raw->failed = 1;
}

static RawDevice *register_device(KpRawInput *raw, HANDLE handle) {
    RID_DEVICE_INFO info;
    UINT size = sizeof(info), length = 0;
    wchar_t *path;
    char stable[KP_ID], name[KP_NAME];
    int bytes;
    size_t i;
    RawDevice *device = NULL;
    if (!handle) { fail(raw); return NULL; }
    for (i = 0; i < KP_MAX_DEVICES; ++i) {
        if (raw->devices[i].used && raw->devices[i].handle == handle) return &raw->devices[i];
        if (!raw->devices[i].used && !device) device = &raw->devices[i];
    }
    memset(&info, 0, sizeof(info)); info.cbSize = sizeof(info);
    if (GetRawInputDeviceInfoW(handle, RIDI_DEVICEINFO, &info, &size) == (UINT)-1) { fail(raw); return NULL; }
    if (info.dwType != RIM_TYPEKEYBOARD) return NULL;
    if (!device) { fail(raw); return NULL; }
    if (GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, NULL, &length) == (UINT)-1 || !length || length > 32768) { fail(raw); return NULL; }
    path = calloc((size_t)length + 1, sizeof(wchar_t));
    if (!path) { fail(raw); return NULL; }
    if (GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, path, &length) == (UINT)-1 || !path[0]) { free(path); fail(raw); return NULL; }
    bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    if (bytes <= 1 || bytes > KP_ID) { free(path); fail(raw); return NULL; }
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, stable, sizeof(stable), NULL, NULL);
    free(path);
    memset(device, 0, sizeof(*device));
    snprintf(device->id, sizeof(device->id), "raw:%p", handle);
    snprintf(name, sizeof(name), "HID keyboard %lu (%p)", info.keyboard.dwType, handle);
    if (!kp_app_connect(raw->app, device->id, stable, name)) { fail(raw); return NULL; }
    device->handle = handle; device->used = 1;
    return device;
}

KpRawInput *kp_raw_start(HWND target, KpApp *app, char *error, size_t cap) {
    KpRawInput *raw = calloc(1, sizeof(*raw));
    RAWINPUTDEVICE registration;
    RAWINPUTDEVICELIST *list = NULL;
    FILETIME now;
    UINT count = 0, i, result;
    if (!raw) { snprintf(error, cap, "Raw Input allocation failed"); return NULL; }
    raw->app = app; raw->target = target;
    QueryPerformanceFrequency(&raw->frequency);
    GetSystemTimeAsFileTime(&now);
    raw->session = (((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime) ^ ((uint64_t)GetCurrentProcessId() << 17);
    registration.usUsagePage = 1; registration.usUsage = 6;
    registration.dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    registration.hwndTarget = target;
    if (!RegisterRawInputDevices(&registration, 1, sizeof(registration))) {
        snprintf(error, cap, "Raw Input registration failed (Windows %lu)", GetLastError()); free(raw); return NULL;
    }
    result = GetRawInputDeviceList(NULL, &count, sizeof(RAWINPUTDEVICELIST));
    if (result == (UINT)-1) fail(raw);
    else if (count) {
        list = calloc(count, sizeof(*list));
        if (!list) fail(raw);
        else {
            result = GetRawInputDeviceList(list, &count, sizeof(*list));
            if (result == (UINT)-1) fail(raw);
            else for (i = 0; i < result; ++i) if (list[i].dwType == RIM_TYPEKEYBOARD) register_device(raw, list[i].hDevice);
            free(list);
        }
    }
    kp_app_set_input_ready(app, !raw->failed);
    if (raw->failed) snprintf(error, cap, "Raw Input device identification failed; analysis is unavailable");
    return raw;
}

void kp_raw_message(KpRawInput *raw, UINT message, WPARAM wp, LPARAM lp) {
    size_t i;
    if (!raw) return;
    if (message == WM_INPUT_DEVICE_CHANGE) {
        if (wp == GIDC_ARRIVAL) register_device(raw, (HANDLE)lp);
        else if (wp == GIDC_REMOVAL) {
            for (i = 0; i < KP_MAX_DEVICES; ++i) if (raw->devices[i].used && raw->devices[i].handle == (HANDLE)lp) {
                kp_app_disconnect(raw->app, raw->devices[i].id); memset(&raw->devices[i], 0, sizeof(raw->devices[i])); break;
            }
        }
        return;
    }
    if (message == WM_INPUT) {
        RAWINPUT input;
        UINT size = sizeof(input);
        RawDevice *device;
        KpInputEvent event;
        LARGE_INTEGER tick;
        uint64_t q, f;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) { fail(raw); return; }
        if (input.header.dwType != RIM_TYPEKEYBOARD || input.data.keyboard.VKey == 255) return;
        device = register_device(raw, input.header.hDevice);
        if (!device) return;
        QueryPerformanceCounter(&tick);
        q = (uint64_t)tick.QuadPart; f = (uint64_t)raw->frequency.QuadPart;
        memset(&event, 0, sizeof(event));
        event.schema_version = 1; event.session_id = raw->session;
        strcpy(event.device_id, device->id); event.sequence_no = ++device->sequence;
        event.timestamp_us = (q / f) * 1000000ULL + (q % f) * 1000000ULL / f;
        event.key_code = input.data.keyboard.MakeCode;
        if (!event.key_code) event.key_code = (uint16_t)(0x4000 | input.data.keyboard.VKey);
        if (input.data.keyboard.Flags & RI_KEY_E0) event.key_code |= 0x0100;
        if (input.data.keyboard.Flags & RI_KEY_E1) event.key_code |= 0x0200;
        event.key_action = (input.data.keyboard.Flags & RI_KEY_BREAK) ? 0 : 1;
        kp_app_submit(raw->app, &event);
        SecureZeroMemory(&event, sizeof(event));
    }
}

void kp_raw_stop(KpRawInput *raw) {
    RAWINPUTDEVICE registration;
    size_t i;
    if (!raw) return;
    registration.usUsagePage = 1; registration.usUsage = 6;
    registration.dwFlags = RIDEV_REMOVE; registration.hwndTarget = NULL;
    RegisterRawInputDevices(&registration, 1, sizeof(registration));
    kp_app_set_input_ready(raw->app, 0);
    for (i = 0; i < KP_MAX_DEVICES; ++i) if (raw->devices[i].used) kp_app_disconnect(raw->app, raw->devices[i].id);
    SecureZeroMemory(raw, sizeof(*raw)); free(raw);
}
