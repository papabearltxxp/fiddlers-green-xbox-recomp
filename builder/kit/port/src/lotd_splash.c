/* Plays splash.mp4 (or .wmv / .avi / .mov) from the program's folder once, full
 * screen, before the game starts. Any key, click or controller button skips it.
 * No file, no splash. Not shown again when the game restarts itself for a level.
 * LOTD_SPLASH=0 turns it off; LOTD_SPLASH=1 shows it even in a hidden test run. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfplay.h>
#include <xinput.h>
#include <stdio.h>
#pragma comment(lib, "mfplay.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdi32.lib")

static IMFPMediaPlayer *s_player;
static int s_skip;

static LRESULT CALLBACK splash_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_KEYDOWN: case WM_LBUTTONDOWN: case WM_CLOSE: s_skip = 1; return 0;
    case WM_SETCURSOR: SetCursor(NULL); return TRUE;
    case WM_SIZE: case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(h, &ps); FillRect(ps.hdc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH)); EndPaint(h, &ps);
        if (s_player) IMFPMediaPlayer_UpdateVideo(s_player);
        return 0; }
    }
    return DefWindowProcW(h, m, w, l);
}

void lotd_splash(void)
{
    static const wchar_t *ext[] = { L"mp4", L"wmv", L"avi", L"mov" };
    wchar_t dir[MAX_PATH], file[MAX_PATH + 16], *q; const char *e = getenv("LOTD_SPLASH"); HWND w; WNDCLASSW wc = {0}; MSG msg; HRESULT hr;
    ULONGLONG t0; int i, seen = 0, held = 1;
    if (getenv("RECOMP_RELAUNCH") || (e && *e == '0') || (!e && getenv("LOTD_HIDE"))) return;
    if (!GetModuleFileNameW(NULL, dir, MAX_PATH) || !(q = wcsrchr(dir, L'\\'))) return;
    q[1] = 0;
    for (i = 0; i < 4; i++) { swprintf(file, MAX_PATH + 16, L"%lssplash.%ls", dir, ext[i]); if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES) break; }
    if (i == 4) return;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return;
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    wc.lpfnWndProc = splash_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"lotd_splash"; RegisterClassW(&wc);
    w = CreateWindowExW(getenv("LOTD_HIDE") ? WS_EX_NOACTIVATE : WS_EX_TOPMOST, L"lotd_splash", L"Land of the Dead", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, wc.hInstance, NULL);
    if (w) {
        if (!getenv("LOTD_HIDE")) { ShowWindow(w, SW_SHOW); SetForegroundWindow(w); }
        hr = MFPCreateMediaPlayer(file, TRUE, 0, NULL, w, &s_player);
        fprintf(stderr, "[SPLASH] %ls: 0x%08lX\n", file, (unsigned long)hr); fflush(stderr);
        for (t0 = GetTickCount64(); SUCCEEDED(hr) && !s_skip;) {
            MFP_MEDIAPLAYER_STATE st = MFP_MEDIAPLAYER_STATE_EMPTY; int down = 0; DWORD u;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            IMFPMediaPlayer_GetState(s_player, &st);
            if (st == MFP_MEDIAPLAYER_STATE_PLAYING) seen = 1;
            else if (seen && st == MFP_MEDIAPLAYER_STATE_STOPPED) break;        /* the end */
            else if (!seen && GetTickCount64() - t0 > 5000) { fprintf(stderr, "[SPLASH] cannot play this file\n"); break; }
            for (u = 0; u < 4; u++) { XINPUT_STATE x; if (XInputGetState(u, &x) == ERROR_SUCCESS && (x.Gamepad.wButtons & 0xF3F0)) down = 1; }
            if (down && !held) s_skip = 1;
            held = down;                                                         /* a button still held from the launcher does not skip */
            Sleep(10);
        }
        fprintf(stderr, "[SPLASH] done after %llu ms%s\n", GetTickCount64() - t0, s_skip ? ", skipped" : "");
        if (s_player) { IMFPMediaPlayer *p = s_player; s_player = NULL; IMFPMediaPlayer_Shutdown(p); IMFPMediaPlayer_Release(p); }
        DestroyWindow(w); while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    MFShutdown(); CoUninitialize();
}
