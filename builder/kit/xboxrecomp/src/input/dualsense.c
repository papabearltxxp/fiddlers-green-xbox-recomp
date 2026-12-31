/* DualSense / DualSense Edge / DualShock 4 read directly over HID (cable or
 * Bluetooth), as controller port 1. Windows' XInput does not see these pads.
 * Added for the Land of the Dead port. */
#if defined(_WIN32)
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "xinput_xbox.h"
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

static SRWLOCK s_lock = SRWLOCK_INIT;
static XBOX_GAMEPAD s_pad;
static volatile LONG s_on;

static HANDLE open_pad(int *ds4, DWORD *len)
{
    GUID g; HDEVINFO di; SP_DEVICE_INTERFACE_DATA id = { sizeof id }; DWORD i; HANDLE h = INVALID_HANDLE_VALUE;
    HidD_GetHidGuid(&g);
    di = SetupDiGetClassDevsA(&g, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (di == INVALID_HANDLE_VALUE) return h;
    for (i = 0; h == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(di, NULL, &g, i, &id); i++) {
        union { SP_DEVICE_INTERFACE_DETAIL_DATA_A d; char b[1024]; } u; HIDD_ATTRIBUTES at = { sizeof at }; PHIDP_PREPARSED_DATA pp; HIDP_CAPS c; int ok = 0;
        u.d.cbSize = sizeof u.d;
        if (!SetupDiGetDeviceInterfaceDetailA(di, &id, &u.d, sizeof u, NULL, NULL)) continue;
        if (!strstr(u.d.DevicePath, "054c") && !strstr(u.d.DevicePath, "054C")) continue;
        h = CreateFileA(u.d.DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        if (HidD_GetAttributes(h, &at) && at.VendorID == 0x054C
            && (at.ProductID == 0x0CE6 || at.ProductID == 0x0DF2 || at.ProductID == 0x05C4 || at.ProductID == 0x09CC)
            && HidD_GetPreparsedData(h, &pp)) {
            if (HidP_GetCaps(pp, &c) == HIDP_STATUS_SUCCESS && c.UsagePage == 1 && c.Usage == 5) { *len = c.InputReportByteLength; *ds4 = at.ProductID == 0x05C4 || at.ProductID == 0x09CC; ok = 1; }
            HidD_FreePreparsedData(pp);
        }
        if (!ok) { CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    }
    SetupDiDestroyDeviceInfoList(di);
    return h;
}

static SHORT axis(BYTE v, int flip)
{
    int x = ((int)v - 128) * 258;
    if (flip) x = -x;
    if (x > -4600 && x < 4600) x = 0;                    /* small rest zone */
    return (SHORT)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}

static void take(const BYTE *r, DWORD len, int ds4)
{
    static const BYTE hat[8] = { 1, 1 | 8, 8, 8 | 2, 2, 2 | 4, 4, 4 | 1 };   /* up 1 down 2 left 4 right 8 */
    const BYTE *s, *b; BYTE l2, r2; XBOX_GAMEPAD p;
    if (r[0] == 0x01 && (len <= 10 || (len > 64 && !ds4) || (ds4 && len > 64))) { s = r + 1; b = r + 5; l2 = r[8]; r2 = r[9]; }     /* Bluetooth, short */
    else if (r[0] == 0x01) { s = r + 1; if (ds4) { b = r + 5; l2 = r[8]; r2 = r[9]; } else { b = r + 8; l2 = r[5]; r2 = r[6]; } }      /* cable */
    else if (r[0] == 0x31 && !ds4) { s = r + 2; b = r + 9; l2 = r[6]; r2 = r[7]; }
    else if (r[0] == 0x11 && ds4) { s = r + 3; b = r + 7; l2 = r[10]; r2 = r[11]; }
    else return;
    memset(&p, 0, sizeof p);
    if ((b[0] & 15) < 8) p.wButtons |= hat[b[0] & 15];
    if (b[1] & 0x20) p.wButtons |= 0x10;                 /* Options -> Start */
    if (b[1] & 0x10) p.wButtons |= 0x20;                 /* Create -> Back */
    if (b[1] & 0x40) p.wButtons |= 0x40;
    if (b[1] & 0x80) p.wButtons |= 0x80;
    p.bAnalogButtons[XBOX_BUTTON_A] = (b[0] & 0x20) ? 255 : 0; p.bAnalogButtons[XBOX_BUTTON_B] = (b[0] & 0x40) ? 255 : 0;
    p.bAnalogButtons[XBOX_BUTTON_X] = (b[0] & 0x10) ? 255 : 0; p.bAnalogButtons[XBOX_BUTTON_Y] = (b[0] & 0x80) ? 255 : 0;
    p.bAnalogButtons[XBOX_BUTTON_WHITE] = (b[1] & 1) ? 255 : 0; p.bAnalogButtons[XBOX_BUTTON_BLACK] = (b[1] & 2) ? 255 : 0;
    p.bAnalogButtons[XBOX_BUTTON_LTRIGGER] = l2; p.bAnalogButtons[XBOX_BUTTON_RTRIGGER] = r2;
    p.sThumbLX = axis(s[0], 0); p.sThumbLY = axis(s[1], 1); p.sThumbRX = axis(s[2], 0); p.sThumbRY = axis(s[3], 1);
    AcquireSRWLockExclusive(&s_lock); s_pad = p; ReleaseSRWLockExclusive(&s_lock);
}

static DWORD WINAPI reader(LPVOID unused)
{
    HANDLE ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    (void)unused;
    for (;;) {
        int ds4 = 0; DWORD len = 0, got; HANDLE h = open_pad(&ds4, &len); BYTE r[1024];
        if (h == INVALID_HANDLE_VALUE || !len || len > sizeof r) { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); Sleep(1500); continue; }
        fprintf(stderr, "[PAD] PlayStation controller found (%lu-byte reports)\n", (unsigned long)len);
        for (;;) {
            OVERLAPPED o; memset(&o, 0, sizeof o); o.hEvent = ev; ResetEvent(ev);
            if (!ReadFile(h, r, len, NULL, &o) && GetLastError() != ERROR_IO_PENDING) break;
            if (!GetOverlappedResult(h, &o, &got, TRUE)) break;
            if (got >= 10) { take(r, len, ds4); InterlockedExchange(&s_on, 1); }
        }
        InterlockedExchange(&s_on, 0); CloseHandle(h);
        AcquireSRWLockExclusive(&s_lock); memset(&s_pad, 0, sizeof s_pad); ReleaseSRWLockExclusive(&s_lock);
        fprintf(stderr, "[PAD] PlayStation controller gone\n");
    }
}

/* 1 while the PlayStation pad is the one that was used last (the button prompts show its symbols) */
volatile long xbox_pad_sony;
static int touched(const XBOX_GAMEPAD *g)
{
    int i, on = g->wButtons != 0; for (i = 0; i < 8; i++) on |= g->bAnalogButtons[i] > 60;
    return on || abs(g->sThumbLX) > 12000 || abs(g->sThumbLY) > 12000 || abs(g->sThumbRX) > 12000 || abs(g->sThumbRY) > 12000;
}

/* Adds the pad to *g; returns 0 when none is connected. */
int xbox_DualSenseMerge(XBOX_GAMEPAD *g)
{
    static volatile LONG started; XBOX_GAMEPAD p; int i;
    if (!InterlockedExchange(&started, 1)) CloseHandle(CreateThread(NULL, 0, reader, NULL, 0, NULL));
    if (touched(g)) xbox_pad_sony = 0;
    if (!s_on) return 0;
    AcquireSRWLockShared(&s_lock); p = s_pad; ReleaseSRWLockShared(&s_lock);
    if (touched(&p)) xbox_pad_sony = 1;
    g->wButtons |= p.wButtons;
    for (i = 0; i < 8; i++) if (p.bAnalogButtons[i] > g->bAnalogButtons[i]) g->bAnalogButtons[i] = p.bAnalogButtons[i];
    if (p.sThumbLX) g->sThumbLX = p.sThumbLX; if (p.sThumbLY) g->sThumbLY = p.sThumbLY;
    if (p.sThumbRX) g->sThumbRX = p.sThumbRX; if (p.sThumbRY) g->sThumbRY = p.sThumbRY;
    return 1;
}
#endif
