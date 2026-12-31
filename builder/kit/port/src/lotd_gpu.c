/*
 * Direct3D 11 renderer for the translated game.
 *
 * The toolkit decodes the Xbox graphics commands; this file draws them on the
 * PC's graphics card instead of the toolkit's processor-only rasteriser. One
 * pixel shader is generated per register-combiner setup (the rules follow
 * nv2a_combiner.c). Everything runs on the toolkit's GPU thread; the window
 * has a thread of its own.
 *
 * Settings (environment): LOTD_SCALE=1..8 picture size as a multiple of the
 * Xbox's 640x480 for the small helper pictures (default 8), LOTD_AA=dlaa|dlss|super
 * (F9 in the game changes it), LOTD_WIDE=0 old 4:3 picture, LOTD_HIDE=1 no visible window, LOTD_WINDOWED=1
 * start in a window, LOTD_SHOT_MS=n write a picture every n ms to
 * LOTD_SHOT_DIR, LOTD_GPU=0 off, LOTD_GPU_STATS=1.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_5.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../xboxrecomp/src/kernel/nv2a_rc_backend.h"
#include "../../xboxrecomp/src/d3d/d3d8_xbox.h"
#include "../../xboxrecomp/src/d3d/d3d8_swizzle.h"
#include "../../xboxrecomp/src/input/keyboard.h"
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

extern ptrdiff_t xbox_GetMemoryOffset(void);
extern void recomp_exit_hook_run(const char *why);
/* the settings of the F9 menu (lotd_vmenu.inl) */
enum { V_WINDOW, V_SYNC, V_LIMIT, V_FPS, V_SHAPE, V_FOV, V_AA, V_SHARP, V_TEX, V_ANISO, V_BRI, V_CON, V_GAM, V_SAT, V_N, V_MSENS = V_N, V_MINV, V_HOLD, V_PSENS, V_PDEAD, V_SWAP, V_ALL };
static int s_v[V_ALL], s_limit_set, s_cap = -1; static void v_load(void); extern void lotd_vmenu_key(int vk, int down);

static UINT s_tear;            /* the monitor may show pictures as they come (V-Sync off) */
#define REL(x) do { if (x) { IUnknown_Release((IUnknown *)(x)); (x) = NULL; } } while (0)
#define N_VB (48u << 20)
#define N_IB (12u << 20)

static ID3D11Device *D; static ID3D11DeviceContext *C;
static IDXGISwapChain1 *s_swap; static ID3D11RenderTargetView *s_bb; static int s_bbw, s_bbh;
static HWND s_hwnd; static volatile LONG s_resized; static HANDLE s_hwnd_ready;
static ID3D11Buffer *s_vb, *s_ib, *s_cbv, *s_cbp; static uint32_t s_vpos, s_ipos;
static ID3D11VertexShader *s_vs, *s_vsblit; static ID3D11InputLayout *s_il;
static ID3D11PixelShader *s_psblit, *s_psfill;
static ID3D11SamplerState *s_linclamp; static ID3D11RasterizerState *s_rsnone; static ID3D11Texture2D *s_white; static ID3D11ShaderResourceView *s_whitesrv, *s_whitecube;
static int s_scale = 8, s_ok, s_failed;
extern int lotd_dlss_init(ID3D11Device *d); extern void lotd_dlss_drop(void);
extern int lotd_dlss_run(ID3D11DeviceContext *c, ID3D11Texture2D *color, ID3D11Texture2D *depth, ID3D11Texture2D *mv, ID3D11Texture2D *out, unsigned w, unsigned h, unsigned ow, unsigned oh, float jx, float jy, int reset, float ms);
extern void lotd_key(int vk, int down); extern void lotd_focus(int on); extern void lotd_raw(HRAWINPUT h); extern void lotd_cursor(int x, int y); extern int lotd_in_menu(void); float lotd_wide(void);
/* the screen: s_ow x s_oh is the monitor, s_rw x s_rh what the scene is drawn at */
enum { AA_DLAA, AA_DLSS, AA_SUPER }; static int s_aa, s_ow, s_oh, s_rw, s_rh; static volatile LONG s_aa_next = -1; static float s_wide = 1; static ULONGLONG s_note_until;
static uint32_t s_frame = 1, s_draws, s_tris, s_newtex, s_newsh;

static void say(const char *what, HRESULT hr) { fprintf(stderr, "[GPU11] %s (0x%08lX)\n", what, (unsigned long)hr); fflush(stderr); }

/* ---- window ---------------------------------------------------------- */
static volatile LONG s_winchg;
static void toggle_full(HWND h)
{
    if (s_v[V_WINDOW] != !!(GetWindowLongA(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW)) { s_v[V_WINDOW] = !s_v[V_WINDOW]; InterlockedExchange(&s_winchg, 1); }      /* F11: the menu follows */
    static WINDOWPLACEMENT pl = { sizeof pl };
    LONG st = GetWindowLongA(h, GWL_STYLE);
    if (st & WS_OVERLAPPEDWINDOW) {
        MONITORINFO mi = { sizeof mi };
        GetWindowPlacement(h, &pl);
        GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongA(h, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongA(h, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(h, &pl);
        SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
}

/* the mouse belongs to the game while its window is in front */
static void capture(HWND h, int on)
{
    if (on) { RECT r; GetClientRect(h, &r); MapWindowPoints(h, NULL, (POINT *)&r, 2); ClipCursor(&r); } else ClipCursor(NULL);
    lotd_focus(on);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if ((m == WM_SYSKEYDOWN && w == VK_RETURN && !(l & (1 << 30))) || (m == WM_KEYDOWN && w == VK_F11 && !(l & (1 << 30)))) { toggle_full(h); return 0; }
    switch (m) {
    case WM_CLOSE:
        recomp_exit_hook_run("window"); fflush(stderr); TerminateProcess(GetCurrentProcess(), 0); return 0;
    case WM_APP + 9: if ((int)w == !!(GetWindowLongA(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW)) toggle_full(h); return 0;
    case WM_SIZE: InterlockedExchange(&s_resized, 1); return 0;
    case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) { SetCursor(NULL); return TRUE; } break;
    case WM_INPUT: lotd_raw((HRAWINPUT)l); break;
    case WM_ACTIVATE: capture(h, LOWORD(w) != WA_INACTIVE); break;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: if (w == VK_F9) { if (!(l & (1 << 30))) lotd_vmenu_key(VK_F9, 1); return 0; } lotd_key((int)w, 1); return m == WM_SYSKEYDOWN ? DefWindowProcA(h, m, w, l) : 0;
    case WM_KEYUP: case WM_SYSKEYUP: lotd_key((int)w, 0); return m == WM_SYSKEYUP ? DefWindowProcA(h, m, w, l) : 0;
    case WM_KILLFOCUS: capture(h, 0); return 0;
    case WM_MOVE: case WM_EXITSIZEMOVE: if (GetForegroundWindow() == h) capture(h, 1); break;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_SCREENSAVE || (w & 0xFFF0) == SC_MONITORPOWER) return 0; break;
    }
    return DefWindowProcA(h, m, w, l);
}

static DWORD WINAPI window_thread(LPVOID unused)
{
    WNDCLASSA wc = {0}; MSG msg; RECT r = {0, 0, 1280, 960}; int hide = getenv("LOTD_HIDE") != NULL;
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    r.right = GetSystemMetrics(SM_CXSCREEN) * 2 / 3; r.bottom = GetSystemMetrics(SM_CYSCREEN) * 2 / 3;
    wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "lotd";
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    s_hwnd = CreateWindowA("lotd", "Land of the Dead: Road to Fiddler's Green", WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (s_hwnd && !hide) { ShowWindow(s_hwnd, SW_SHOW); if (s_v[V_WINDOW]) toggle_full(s_hwnd); SetForegroundWindow(s_hwnd); }
    if (s_hwnd && hide && getenv("LOTD_TEST_FULL")) toggle_full(s_hwnd);      /* tests: the size of the full screen without showing it */
    { RAWINPUTDEVICE rd = { 1, 2, 0, s_hwnd }; if (getenv("LOTD_RAW_SINK")) { rd.dwFlags = RIDEV_INPUTSINK; lotd_focus(1); }  /* tests: a hidden window hears the mouse too */ if (!RegisterRawInputDevices(&rd, 1, sizeof rd)) fprintf(stderr, "[INPUT] no raw mouse input\n"); }
    SetEvent(s_hwnd_ready);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    return 0;
}

/* ---- device ---------------------------------------------------------- */
static ID3DBlob *compile(const char *src, const char *entry, const char *target)
{
    ID3DBlob *b = NULL, *e = NULL;
    HRESULT hr = D3DCompile(src, strlen(src), NULL, NULL, NULL, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &b, &e);
    if (FAILED(hr)) {
        fprintf(stderr, "[GPU11] shader error: %s\n%s\n", e ? (char *)ID3D10Blob_GetBufferPointer(e) : "?", src); fflush(stderr);
        REL(b);
    }
    REL(e);
    return b;
}

static const char k_fixed[] =
"cbuffer V : register(b0) { float4 vp; float4 jit; float4 mvs; };\n"
"struct VI { float4 p:P; float4 d0:C0; float4 d1:C1; float4 f:F; float4 t0:T0; float4 t1:T1; float4 t2:T2; float4 t3:T3; float4 q:Q; };\n"
"struct VO { float4 p:SV_Position; float4 d0:C0; float4 d1:C1; float f:F; float4 t0:T0; float4 t1:T1; float4 t2:T2; float4 t3:T3; float3 ma:M0; float3 mb:M1; };\n"
"VO vs(VI i) { VO o; float w = i.p.w;\n"
" o.p = float4((i.p.x*vp.x-1)*w, (1-i.p.y*vp.y)*w, (i.p.z*vp.z+vp.w)*w, w); o.p.xy += jit.xy*w;\n"
" o.ma = float3(i.p.xy*mvs.xy*w, w); o.mb = float3(i.q.xy*mvs.xy, i.q.w);\n"
" o.d0 = saturate(i.d0); o.d1 = saturate(i.d1); o.f = i.f.x; o.t0=i.t0; o.t1=i.t1; o.t2=i.t2; o.t3=i.t3; return o; }\n"
"cbuffer B : register(b1) { float4 src; float4 fill; };\n"
"struct BO { float4 p:SV_Position; float2 t:T0; };\n"
"BO vsblit(uint id:SV_VertexID) { BO o; float2 q = float2(id&1, id>>1); o.p = float4(q.x*2-1, 1-q.y*2, fill.w<0?src.x:0, 1); o.t = src.xy + q*src.zw; return o; }\n"
"Texture2D bt:register(t0); SamplerState bs:register(s0);\n"
"float4 psblit(BO i):SV_Target { return float4(bt.Sample(bs, i.t).rgb, 1); }\n"
"cbuffer G : register(b4) { float4 g0; float4 g1; };\n"
"float4 psfinal(BO i):SV_Target { float3 c = bt.Sample(bs, i.t).rgb; if (g1.x > 0) { float2 e = float2(ddx(i.t.x), ddy(i.t.y));\n"
"  float3 n = bt.Sample(bs, i.t - float2(0, e.y)).rgb, s = bt.Sample(bs, i.t + float2(0, e.y)).rgb, w = bt.Sample(bs, i.t - float2(e.x, 0)).rgb, o = bt.Sample(bs, i.t + float2(e.x, 0)).rgb;\n"
"  float3 lo = min(c, min(min(n, s), min(w, o))), hi = max(c, max(max(n, s), max(w, o))); float3 a = sqrt(saturate(min(lo, 1 - hi) / max(hi, 1e-4))) * (-0.2 * g1.x); c = saturate((c + (n + s + w + o) * a) / (1 + 4 * a)); }\n"
" c = pow(c, g0.z) * g0.x; c = (c - 0.4) * g0.y + 0.4; c = lerp(dot(c, float3(0.2126, 0.7152, 0.0722)).xxx, c, g0.w);\n"
" c += (frac(52.9829189 * frac(dot(i.p.xy, float2(0.06711056, 0.00583715)))) - 0.5) / 255; return float4(saturate(c), 1); }\n"
"float4 psover(BO i):SV_Target { return bt.Sample(bs, i.t); }\n"
"cbuffer FC : register(b2) { float4 fillc; };\n"
"float4 psfill(BO i):SV_Target { return fillc; }\n"
/* motion of everything that did not write its own: the camera's, from the depth */
"cbuffer MC : register(b3) { row_major float4x4 dm; float4 ms; float4 mo; };\n"
"Texture2D<float> md:register(t0); Texture2D<float2> mm:register(t1);\n"
"float2 psmv(BO i):SV_Target { int3 q = int3(i.p.xy, 0); float2 m = mm.Load(q); if (m.x < 9e4) return m;\n"
" float2 c = (i.p.xy - ms.zw) / ms.xy; float4 h = mul(dm, float4(c - mo.xy, md.Load(q)*mo.w - mo.z, 1)); if (abs(h.w) < 1e-9) return 0;\n"
" return (h.xy / h.w + mo.xy - c) * ms.xy; }\n";
static ID3D11PixelShader *s_psfinal; static ID3D11Buffer *s_cbg; static int s_fin;
static ID3D11PixelShader *s_psover, *s_psmv; static ID3D11Buffer *s_cbm, *s_qb; static uint32_t s_qpos;
static ID3D11Buffer *s_cbb, *s_cbf;

static ID3D11Buffer *mkbuf(uint32_t size, UINT bind)
{
    D3D11_BUFFER_DESC d = {0}; ID3D11Buffer *b = NULL;
    d.ByteWidth = size; d.Usage = D3D11_USAGE_DYNAMIC; d.BindFlags = bind; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(D, &d, NULL, &b);
    return b;
}

static void put(ID3D11Buffer *b, const void *p, size_t n)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(C, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, p, n); ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)b, 0); }
}

static const char *const k_aa[6] = { "DLSS Performance", "DLSS Balanced", "DLSS Quality", "DLAA", "Supersampling", "no smoothing" };
static float s_part = 2 / 3.f; static int s_wdone;
static void screen_setup(int first)
{
    if (first) {
        DEVMODEA m; MONITORINFOEXA mi; memset(&m, 0, sizeof m); m.dmSize = sizeof m; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
        s_ow = 3840; s_oh = 2160;
        if (GetMonitorInfoA(MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTOPRIMARY), (MONITORINFO *)&mi) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &m) && m.dmPelsWidth >= 640) { s_ow = (int)m.dmPelsWidth; s_oh = (int)m.dmPelsHeight; }
        lotd_wide(); if (s_wide <= 1.001f) s_ow = s_oh * 4 / 3; else if ((float)s_ow / s_oh > s_wide * 4 / 3 + 0.01f) s_ow = (int)(s_oh * s_wide * 4 / 3) & ~1;
    }
    if (s_v[V_AA] <= 3 && !lotd_dlss_init(D)) s_v[V_AA] = 4;
    s_aa = s_v[V_AA] <= 2 ? AA_DLSS : s_v[V_AA] == 3 ? AA_DLAA : AA_SUPER;
    if (s_v[V_AA] == 5) { s_rw = s_ow; s_rh = s_oh; }
    else if (s_aa == AA_SUPER) { s_rw = s_ow * 2; s_rh = s_oh * 2; if (s_rw > 7680) { s_rw = s_ow * 3 / 2; s_rh = s_oh * 3 / 2; } if (s_rw > 7680) { s_rw = s_ow; s_rh = s_oh; } }
    else if (s_aa == AA_DLSS) { static const float part[3] = { 0.5f, 0.58f, 2 / 3.f }; s_part = part[s_v[V_AA]]; s_rw = ((int)(s_ow * s_part + 0.5f) + 1) & ~1; s_rh = ((int)(s_oh * s_part + 0.5f) + 1) & ~1; }
    else { s_rw = s_ow; s_rh = s_oh; }
}
/* how much wider than 4:3 the picture is; asked by the game's view code before the renderer is up */
float lotd_wide(void)
{
    if (!s_wdone) {
        v_load();
        DEVMODEA m; float a = 16.f / 9; memset(&m, 0, sizeof m); m.dmSize = sizeof m;
        if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &m) && m.dmPelsWidth && m.dmPelsHeight) a = (float)m.dmPelsWidth / m.dmPelsHeight;
        if (a < 4.f / 3) a = 4.f / 3; if (a > 2.4f) a = 2.4f; if (s_v[V_SHAPE]) a = 4.f / 3;
        s_wide = a * 3 / 4; s_wdone = 1;
    }
    return s_wide;
}
static void pak_open(void);

static int init(void)
{
    static const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0 };
    ID3DBlob *b; HRESULT hr; const char *e;
    if (s_ok || s_failed) return s_ok;
    s_failed = 1;
    if ((e = getenv("LOTD_SCALE")) && atoi(e) >= 1 && atoi(e) <= 8) s_scale = atoi(e);
    v_load(); s_hwnd_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
    WaitForSingleObject(s_hwnd_ready, 5000);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, fl, 1, D3D11_SDK_VERSION, &D, NULL, &C);
    if (FAILED(hr)) { say("no Direct3D 11 device", hr); return 0; }
    {
        IDXGIDevice1 *dd = NULL; IDXGIAdapter *ad = NULL; IDXGIFactory2 *f = NULL; DXGI_SWAP_CHAIN_DESC1 sd = {0};
        ID3D11Device_QueryInterface(D, &IID_IDXGIDevice1, (void **)&dd);
        IDXGIDevice1_SetMaximumFrameLatency(dd, 2);
        IDXGIDevice1_GetAdapter(dd, &ad); IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory2, (void **)&f);
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.Scaling = DXGI_SCALING_STRETCH;
        { IDXGIFactory5 *f5 = NULL; BOOL ok = FALSE; IDXGIFactory2_QueryInterface(f, &IID_IDXGIFactory5, (void **)&f5); if (f5 && SUCCEEDED(IDXGIFactory5_CheckFeatureSupport(f5, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &ok, sizeof ok)) && ok) s_tear = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING; REL(f5); } sd.Flags = s_tear;
        hr = IDXGIFactory2_CreateSwapChainForHwnd(f, (IUnknown *)D, s_hwnd, &sd, NULL, NULL, &s_swap);
        if (FAILED(hr)) say("no swap chain", hr);
        else IDXGIFactory2_MakeWindowAssociation(f, s_hwnd, DXGI_MWA_NO_ALT_ENTER);
        REL(f); REL(ad); REL(dd);
    }
    s_vb = mkbuf(N_VB, D3D11_BIND_VERTEX_BUFFER); s_ib = mkbuf(N_IB, D3D11_BIND_INDEX_BUFFER);
    s_cbv = mkbuf(48, D3D11_BIND_CONSTANT_BUFFER); s_cbm = mkbuf(96, D3D11_BIND_CONSTANT_BUFFER); s_qb = mkbuf(N_VB / 8, D3D11_BIND_VERTEX_BUFFER); s_cbp = mkbuf(1024, D3D11_BIND_CONSTANT_BUFFER);
    s_cbb = mkbuf(32, D3D11_BIND_CONSTANT_BUFFER); s_cbf = mkbuf(16, D3D11_BIND_CONSTANT_BUFFER);
    if (!(b = compile(k_fixed, "vs", "vs_5_0"))) return 0;
    ID3D11Device_CreateVertexShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_vs);
    {
        static const char *nm[8] = { "P", "C", "C", "F", "T", "T", "T", "T" }; static const UINT ix[8] = { 0, 0, 1, 0, 0, 1, 2, 3 };
        D3D11_INPUT_ELEMENT_DESC el[9] = { 0 }; int i;
        for (i = 0; i < 8; i++) { D3D11_INPUT_ELEMENT_DESC x = { nm[i], ix[i], DXGI_FORMAT_R32G32B32A32_FLOAT, 0, (UINT)i * 16, D3D11_INPUT_PER_VERTEX_DATA, 0 }; el[i] = x; }
        el[8].SemanticName = "Q"; el[8].Format = DXGI_FORMAT_R32G32B32A32_FLOAT; el[8].InputSlot = 1;
        hr = ID3D11Device_CreateInputLayout(D, el, 9, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), &s_il);
        if (FAILED(hr)) { say("input layout", hr); return 0; }
    }
    REL(b);
    if (!(b = compile(k_fixed, "vsblit", "vs_5_0"))) return 0;
    ID3D11Device_CreateVertexShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_vsblit); REL(b);
    if (!(b = compile(k_fixed, "psblit", "ps_5_0"))) return 0;
    ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_psblit); REL(b);
    if (!(b = compile(k_fixed, "psfinal", "ps_5_0"))) return 0;
    ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_psfinal); REL(b); s_cbg = mkbuf(32, D3D11_BIND_CONSTANT_BUFFER);
    if (!(b = compile(k_fixed, "psover", "ps_5_0"))) return 0;
    ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_psover); REL(b);
    if (!(b = compile(k_fixed, "psmv", "ps_5_0"))) return 0;
    ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_psmv); REL(b);
    if (!(b = compile(k_fixed, "psfill", "ps_5_0"))) return 0;
    ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &s_psfill); REL(b);
    {
        D3D11_SAMPLER_DESC sd = {0}; D3D11_RASTERIZER_DESC rd = {0};
        D3D11_TEXTURE2D_DESC td = {0}; D3D11_SUBRESOURCE_DATA in[6]; uint32_t wh = 0xFFFFFFFFu; int i;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = 100;
        ID3D11Device_CreateSamplerState(D, &sd, &s_linclamp);
        rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.ScissorEnable = TRUE; rd.DepthClipEnable = FALSE;
        ID3D11Device_CreateRasterizerState(D, &rd, &s_rsnone);
        for (i = 0; i < 6; i++) { in[i].pSysMem = &wh; in[i].SysMemPitch = 4; in[i].SysMemSlicePitch = 4; }
        td.Width = td.Height = td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ID3D11Device_CreateTexture2D(D, &td, in, &s_white); ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)s_white, NULL, &s_whitesrv);
        { ID3D11Texture2D *c = NULL; td.ArraySize = 6; td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
          ID3D11Device_CreateTexture2D(D, &td, in, &c); ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)c, NULL, &s_whitecube); REL(c); }
    }
    screen_setup(1); pak_open();
    fprintf(stderr, "[GPU11] ready, screen %dx%d, scene %dx%d, %s\n", s_ow, s_oh, s_rw, s_rh, k_aa[s_v[V_AA]]); fflush(stderr);
    s_failed = 0; return s_ok = 1;
}

/* ---- guest memory fingerprint ---------------------------------------- */
static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
static uint64_t fingerprint(uint32_t va, uint32_t n, int full)
{
    const uint8_t *p = (const uint8_t *)xbox_GetMemoryOffset() + va; uint64_t h = n, v; uint32_t i, st = (full || n <= 8192) ? 8 : 264;
    for (i = 0; i + 8 <= n; i += st) { memcpy(&v, p + i, 8); h = mix(h, v); }
    if (n >= 8) { memcpy(&v, p + n - 8, 8); h = mix(h, v); }
    return h;
}

/* ---- texture formats ------------------------------------------------- */
static uint32_t texel_bytes(uint32_t f)
{
    switch (f) {
    case 0x00: case 0x01: case 0x0B: case 0x13: case 0x19: case 0x1B: case 0x1F: return 1;
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x10: case 0x11: case 0x16: case 0x17: case 0x1A: case 0x1C: case 0x1D: case 0x20:
    case 0x24: case 0x25: case 0x27: case 0x28: case 0x29: case 0x2C: case 0x2D: case 0x30: case 0x31: case 0x35: return 2;
    default: return 4;
    }
}
static int fmt_swizzled(uint32_t f)
{
    return f <= 0x07 || f == 0x0B || f == 0x19 || f == 0x1A || (f >= 0x27 && f <= 0x2D) || (f >= 0x3A && f <= 0x3C);
}
#define RGBA(r, g, b, a) ((uint32_t)(r) | (uint32_t)(g) << 8 | (uint32_t)(b) << 16 | (uint32_t)(a) << 24)
static uint32_t x5(uint32_t v) { v &= 31; return v << 3 | v >> 2; }
static uint32_t x6(uint32_t v) { v &= 63; return v << 2 | v >> 4; }
static uint32_t x4(uint32_t v) { v &= 15; return v * 17; }
static uint32_t bgra(uint32_t t) { return (t & 0xFF00FF00u) | ((t & 0xFF) << 16) | ((t >> 16) & 0xFF); }

/* one row of w texels; idx gives each texel's index from p. 0: format unknown */
static int conv_row(uint32_t f, const uint8_t *p, const uint32_t *idx, uint32_t w, const uint32_t *pal, uint32_t *o)
{
    uint32_t x; const uint16_t *h = (const uint16_t *)p; const uint32_t *q = (const uint32_t *)p;
#define EACH(...) for (x = 0; x < w; x++) { uint32_t i = idx[x]; (void)i; __VA_ARGS__; } return 1
    switch (f) {
    case 0x06: case 0x12: EACH(o[x] = bgra(q[i]));
    case 0x07: case 0x1E: EACH(o[x] = bgra(q[i]) | 0xFF000000u);
    case 0x3A: case 0x3F: EACH(o[x] = q[i]);
    case 0x3B: case 0x40: EACH(uint32_t t = q[i]; o[x] = RGBA((t >> 8) & 255, (t >> 16) & 255, t >> 24, t & 255));
    case 0x3C: case 0x41: EACH(uint32_t t = q[i]; o[x] = RGBA(t >> 24, (t >> 16) & 255, (t >> 8) & 255, t & 255));
    case 0x02: case 0x10: EACH(uint32_t t = h[i]; o[x] = RGBA(x5(t >> 10), x5(t >> 5), x5(t), (t & 0x8000) ? 255 : 0));
    case 0x03: case 0x1C: EACH(uint32_t t = h[i]; o[x] = RGBA(x5(t >> 10), x5(t >> 5), x5(t), 255));
    case 0x04: case 0x1D: EACH(uint32_t t = h[i]; o[x] = RGBA(x4(t >> 8), x4(t >> 4), x4(t), x4(t >> 12)));
    case 0x05: case 0x11: EACH(uint32_t t = h[i]; o[x] = RGBA(x5(t >> 11), x6(t >> 5), x5(t), 255));
    case 0x00: case 0x13: EACH(o[x] = p[i] * 0x010101u | 0xFF000000u);
    case 0x01: case 0x1B: EACH(o[x] = p[i] * 0x01010101u);
    case 0x19: case 0x1F: EACH(o[x] = (uint32_t)p[i] << 24 | 0xFFFFFFu);
    case 0x1A: case 0x20: EACH(uint32_t t = h[i]; o[x] = (t & 255) * 0x010101u | (t >> 8) << 24);
    case 0x0B: if (!pal) return 0; EACH(o[x] = bgra(pal[p[i]]));
    case 0x28: case 0x17: EACH(uint32_t t = h[i]; o[x] = RGBA(t & 255, t >> 8, t & 255, t >> 8));           /* G8B8 */
    case 0x29: case 0x16: EACH(uint32_t t = h[i]; o[x] = RGBA(t >> 8, t >> 8, t & 255, t & 255));           /* R8B8 */
    case 0x27: EACH(uint32_t t = h[i]; o[x] = RGBA(x6(t >> 10), x5(t >> 5), x5(t), 255));                   /* R6G5B5 */
    case 0x24: case 0x25:
        EACH(uint32_t yo = f == 0x24 ? 0 : 1; const uint8_t *g = p + (size_t)(i & ~1u) * 2;
             int c = 298 * ((int)g[(i & 1) ? 2 + yo : yo] - 16) + 128, u = (int)g[1 - yo] - 128, v = (int)g[3 - yo] - 128;
             int r = (c + 409 * v) >> 8, gg = (c - 100 * u - 208 * v) >> 8, b = (c + 516 * u) >> 8;
             r = r < 0 ? 0 : r > 255 ? 255 : r; gg = gg < 0 ? 0 : gg > 255 ? 255 : gg; b = b < 0 ? 0 : b > 255 ? 255 : b;
             o[x] = RGBA(r, gg, b, 255));
    }
#undef EACH
    return 0;
}

/* w x h texels at guest address va into out (tightly packed RGBA8) */
static int decode(uint32_t f, uint32_t va, uint32_t w, uint32_t h, uint32_t pitch, uint32_t pal, int swz, uint32_t *out)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset(), *p = mem + va;
    static uint32_t idx[4096], dx[4096]; uint32_t x, y, mx = 0, my = 0, bpt = texel_bytes(f);
    const uint32_t *pl = pal ? (const uint32_t *)(mem + pal) : NULL;
    if (w > 4096 || h > 4096) return 0;
    if (swz) xbox_swizzle_masks(w, h, &mx, &my);
    for (x = 0; x < w; x++) dx[x] = swz ? swizzle_deposit(x, mx) : x;
    for (y = 0; y < h; y++) {
        if (swz) { uint32_t yy = swizzle_deposit(y, my); for (x = 0; x < w; x++) idx[x] = dx[x] | yy; }
        if (!conv_row(f, swz ? p : p + (size_t)y * pitch, swz ? idx : dx, w, pl, out + (size_t)y * w)) return 0;
        (void)bpt;
    }
    return 1;
}

/* ---- texture cache ---------------------------------------------------- */
typedef struct Tex { struct Tex *next; Nv2aRcTex k; ID3D11ShaderResourceView *srv; uint64_t fp, fpfull; uint32_t bytes, checked, used, full; int bad, big, btn; } Tex;
/* textures.pak: every texture of the disc, four times the size (scripts/upscale.py) */
typedef struct { uint64_t key, off; uint32_t w, h, levels, size; } PakEnt;
static const uint8_t *s_pak; static const PakEnt *s_pent; static uint32_t s_npak, s_pakhit, s_pakmiss;
static void pak_open(void)
{
    HANDLE f, m; LARGE_INTEGER z;
    f = CreateFileA("textures.pak", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);
    if (f == INVALID_HANDLE_VALUE) { fprintf(stderr, "[GPU11] no textures.pak: original textures\n"); return; }
    if (GetFileSizeEx(f, &z) && z.QuadPart > 16 && (m = CreateFileMappingA(f, NULL, PAGE_READONLY, 0, 0, NULL)) && (s_pak = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0))) {
        uint64_t o; memcpy(&s_npak, s_pak + 4, 4); memcpy(&o, s_pak + 8, 8);
        if (memcmp(s_pak, "LTEX", 4) || o + (uint64_t)s_npak * sizeof(PakEnt) > (uint64_t)z.QuadPart) { s_npak = 0; s_pak = NULL; } else s_pent = (const PakEnt *)(s_pak + o);
    }
    fprintf(stderr, "[GPU11] textures.pak: %u sharper textures\n", s_npak);
}
static const PakEnt *pak_find(const void *p, uint32_t n, uint32_t w, uint32_t h)
{
    uint64_t k = 0xcbf29ce484222325ull; const uint32_t *q = p; uint32_t i, a = 0, b = s_npak;
    if (!b) return NULL;
    for (i = 0; i < n / 4; i++) k = (k ^ q[i]) * 0x100000001b3ull;
    while (a < b) { uint32_t m = (a + b) / 2; if (s_pent[m].key < k) a = m + 1; else b = m; }
    for (; a < s_npak && s_pent[a].key == k; a++) if (s_pent[a].w == w * 4 && s_pent[a].h == h * 4) return &s_pent[a];
    return NULL;
}
static Tex *s_tex[4096]; static int s_ntex;

static uint32_t level_bytes(const Nv2aRcTex *t, uint32_t w, uint32_t h, uint32_t bb)
{
    return bb ? ((w + 3) / 4) * ((h + 3) / 4) * bb : w * h * texel_bytes(t->color);
}

static uint32_t tex_levels(const Nv2aRcTex *t)
{
    uint32_t m = t->width > t->height ? t->width : t->height, n = 1, lv = t->levels ? t->levels : 1;
    if (t->pitch && !fmt_swizzled(t->color) && !d3d8_format_dxt_block_bytes(t->color)) return 1;
    while (m >>= 1) n++;
    return lv > n ? n : lv;
}

static uint32_t face_bytes(const Nv2aRcTex *t)
{
    uint32_t l, n = 0, bb = d3d8_format_dxt_block_bytes(t->color);
    if (!bb && !fmt_swizzled(t->color)) return t->pitch * t->height;
    for (l = 0; l < tex_levels(t); l++) n += level_bytes(t, t->width >> l ? t->width >> l : 1, t->height >> l ? t->height >> l : 1, bb);
    return n;
}

/* The menus' pictures of the pad buttons A, B, X, Y (the glass beads). With keyboard and mouse or a PlayStation pad in use the same places show
 * that device's own signs; lotd_prompts() says what was used last. The signs are drawn here, once, at twice the beads' size. */
static int bead(const Nv2aRcTex *t)
{
    static const uint64_t key[4] = { 0xed705417d802784ull, 0x66219a645b4e521bull, 0x2c51b6000c9282d9ull, 0xfe5cdc9a14b4364aull }; uint64_t k = 0xcbf29ce484222325ull; const uint32_t *q; int i;
    if (t->cube || t->width != 128 || t->height != 128 || t->color != 0x0E) return 0;
    q = (const uint32_t *)((const uint8_t *)xbox_GetMemoryOffset() + t->offset); for (i = 0; i < 4096; i++) k = (k ^ q[i]) * 0x100000001b3ull;
    for (i = 0; i < 4; i++) if (k == key[i]) return i + 1;
    return 0;
}
static float f_box(float x, float y, float cx, float cy, float hw, float hh, float r) { float a = fabsf(x - cx) - hw + r, b = fabsf(y - cy) - hh + r, u = a > 0 ? a : 0, v = b > 0 ? b : 0; return sqrtf(u * u + v * v) + (a > b ? a < 0 ? a : 0 : b < 0 ? b : 0) - r; }
static float f_line(float x, float y, float ax, float ay, float bx, float by) { float px = x - ax, py = y - ay, ex = bx - ax, ey = by - ay, h = (px * ex + py * ey) / (ex * ex + ey * ey); h = h < 0 ? 0 : h > 1 ? 1 : h; px -= ex * h; py -= ey * h; return sqrtf(px * px + py * py); }
static float f_in(float d) { d = 0.5f - d; return d < 0 ? 0 : d > 1 ? 1 : d; }     /* distance to an edge -> how much of the dot is inside */
#define SIGN 256
static ID3D11ShaderResourceView *sign(int dev, int b)          /* dev 0 keyboard, 1 PlayStation; b 0..3 = A B X Y */
{
    static ID3D11ShaderResourceView *have[2][4]; static int tried[2][4]; static const float tint[4][3] = { {130, 178, 236}, {244, 104, 104}, {226, 136, 200}, {84, 214, 164} };
    static const char *const word[4] = { "", "Esc", "X", "Y" }; uint32_t *px, *ink = NULL, *lv[9]; int x, y, l, c; D3D11_TEXTURE2D_DESC td = {0}; D3D11_SUBRESOURCE_DATA in[9]; ID3D11Texture2D *tx = NULL; HRESULT hr;
    HDC dc = NULL; HBITMAP bm = NULL; HFONT fo = NULL;
    if (tried[dev][b]) return have[dev][b]; tried[dev][b] = 1;
    if (!dev && b) {                                            /* the word on the key */
        BITMAPINFO bi = {0}; RECT r = { 38, 40, 214, 210 }; HGDIOBJ o1, o2; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = SIGN; bi.bmiHeader.biHeight = -SIGN; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(NULL); bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&ink, NULL, 0);
        fo = CreateFontA(b == 1 ? -98 : -122, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
        if (bm && fo && ink) { o1 = SelectObject(dc, bm); o2 = SelectObject(dc, fo); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, 0xFFFFFF); DrawTextA(dc, word[b], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP); GdiFlush(); SelectObject(dc, o2); SelectObject(dc, o1); } else ink = NULL;
    }
    for (l = 0; l < 9; l++) lv[l] = malloc((size_t)(SIGN >> l) * (SIGN >> l) * 4);
    px = lv[0];
    for (y = 0; y < SIGN; y++) for (x = 0; x < SIGN; x++) {
        float fx = x + .5f, fy = y + .5f, body, rim, mark = 0, col[3], a; const float *m = tint[b]; static const float white[3] = { 240, 240, 236 };
        if (!dev) {
            float d = f_box(fx, fy, 126, 128, 90, 90, 26); body = f_in(d); rim = f_in(fabsf(d + 5) - 5); { float lip = f_box(fx, fy, 126, 122, 90, 84, 26); if (lip > 0 && d < 0) rim = 1; }
            if (!b) { float q = f_line(fx, fy, 176, 78, 176, 134), w = f_line(fx, fy, 176, 134, 84, 134), u; if (w < q) q = w; u = f_line(fx, fy, 78, 134, 112, 104); if (u < q) q = u; u = f_line(fx, fy, 78, 134, 112, 164); if (u < q) q = u; mark = f_in(q - 7.5f); }
            else if (ink) mark = ((ink[y * SIGN + x] >> 8) & 255) / 255.f;
            m = white; for (c = 0; c < 3; c++) { col[c] = 34 + (fy < 122 ? 14 : 6); col[c] += (205 - col[c]) * rim; col[c] += (m[c] - col[c]) * mark; }
        } else {
            float d = f_box(fx, fy, 126, 130, 98, 98, 98), q; body = f_in(d); rim = f_in(fabsf(d + 4) - 4);
            if (b == 0) { q = f_line(fx, fy, 86, 90, 166, 170); a = f_line(fx, fy, 166, 90, 86, 170); if (a < q) q = a; }
            else if (b == 1) { q = sqrtf((fx - 126) * (fx - 126) + (fy - 130) * (fy - 130)) - 48; q = fabsf(q); }
            else if (b == 2) q = fabsf(f_box(fx, fy, 126, 130, 42, 42, 3));
            else { q = f_line(fx, fy, 126, 74, 176, 160); a = f_line(fx, fy, 176, 160, 76, 160); if (a < q) q = a; a = f_line(fx, fy, 76, 160, 126, 74); if (a < q) q = a; }
            mark = f_in(q - 7); for (c = 0; c < 3; c++) { col[c] = 40 + (130 - fy) * .08f; col[c] += (150 - col[c]) * rim; col[c] += (m[c] - col[c]) * mark; }
        }
        px[y * SIGN + x] = (uint32_t)(body * 255 + .5f) << 24 | (uint32_t)col[2] << 16 | (uint32_t)col[1] << 8 | (uint32_t)col[0];
    }
    for (l = 1; l < 9; l++) { int n = SIGN >> l; for (y = 0; y < n; y++) for (x = 0; x < n; x++) { uint32_t o = 0; const uint32_t *q = lv[l - 1] + y * 2 * n * 2 + x * 2;
        for (c = 0; c < 32; c += 8) o |= (((q[0] >> c & 255) + (q[1] >> c & 255) + (q[2 * n] >> c & 255) + (q[2 * n + 1] >> c & 255) + 2) / 4) << c; lv[l][y * n + x] = o; } }
    td.Width = td.Height = SIGN; td.MipLevels = 9; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (l = 0; l < 9; l++) { in[l].pSysMem = lv[l]; in[l].SysMemPitch = (UINT)(SIGN >> l) * 4; in[l].SysMemSlicePitch = 0; }
    hr = ID3D11Device_CreateTexture2D(D, &td, in, &tx); if (SUCCEEDED(hr)) hr = ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)tx, NULL, &have[dev][b]);
    if (FAILED(hr)) say("button sign", hr);
    REL(tx); for (l = 0; l < 9; l++) free(lv[l]); if (fo) DeleteObject(fo); if (bm) DeleteObject(bm); if (dc) DeleteDC(dc);
    return have[dev][b];
}

static void tex_build(Tex *e)
{
    const Nv2aRcTex *t = &e->k; const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t bb = d3d8_format_dxt_block_bytes(t->color), faces = t->cube ? 6 : 1, levels = tex_levels(t), f, l, n = 0;
    uint32_t fstride = (face_bytes(t) + 127) & ~127u; int swz = fmt_swizzled(t->color);
    int native = bb && t->width >= 4 && t->height >= 4;
    D3D11_TEXTURE2D_DESC td = {0}; D3D11_SUBRESOURCE_DATA in[6 * 14]; void *mine[6 * 14] = {0}; ID3D11Texture2D *tx = NULL; HRESULT hr;
    REL(e->srv); e->bad = 1; s_newtex++; e->btn = bead(t);
    if (levels > 13) levels = 13;
    td.Width = t->width; td.Height = t->height; td.MipLevels = levels; td.ArraySize = faces; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.Format = native ? (t->color == 0x0C ? DXGI_FORMAT_BC1_UNORM : t->color == 0x0E ? DXGI_FORMAT_BC2_UNORM : DXGI_FORMAT_BC3_UNORM) : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (faces == 6) td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    e->big = 0;
    if (s_npak && s_v[V_TEX] && faces == 1 && t->width >= 8 && t->height >= 8 && t->width <= 1024 && t->height <= 1024 && (bb || swz)) {
        const PakEnt *pe = NULL; uint32_t *px = NULL;
        if (bb) pe = pak_find(mem + t->offset, level_bytes(t, t->width, t->height, bb), t->width, t->height);
        else if ((px = malloc((size_t)t->width * t->height * 4)) && decode(t->color, t->offset, t->width, t->height, t->pitch, t->palette, swz, px)) pe = pak_find(px, t->width * t->height * 4, t->width, t->height);
        free(px); if (pe) s_pakhit++; else s_pakmiss++;
        if (pe && pe->levels <= 13) {
            const uint8_t *q = s_pak + pe->off; td.Width = pe->w; td.Height = pe->h; td.MipLevels = pe->levels; td.ArraySize = 1; td.Format = DXGI_FORMAT_BC7_UNORM;
            for (l = 0; l < pe->levels; l++) { uint32_t w = pe->w >> l ? pe->w >> l : 1, h = pe->h >> l ? pe->h >> l : 1; in[l].pSysMem = q; in[l].SysMemPitch = (w + 3) / 4 * 16; in[l].SysMemSlicePitch = 0; q += in[l].SysMemPitch * ((h + 3) / 4); }
            hr = ID3D11Device_CreateTexture2D(D, &td, in, &tx); if (SUCCEEDED(hr)) hr = ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)tx, NULL, &e->srv);
            REL(tx); if (SUCCEEDED(hr)) { e->bad = 0; e->big = (int)pe->levels; return; }
            say("sharper texture", hr); td.Width = t->width; td.Height = t->height; td.MipLevels = levels; td.Format = native ? (t->color == 0x0C ? DXGI_FORMAT_BC1_UNORM : t->color == 0x0E ? DXGI_FORMAT_BC2_UNORM : DXGI_FORMAT_BC3_UNORM) : DXGI_FORMAT_R8G8B8A8_UNORM;
        }
    }
    for (f = 0; f < faces; f++) {
        uint32_t va = t->offset + f * fstride;
        for (l = 0; l < levels; l++, n++) {
            uint32_t w = t->width >> l ? t->width >> l : 1, h = t->height >> l ? t->height >> l : 1;
            in[n].SysMemSlicePitch = 0;
            if (native) { in[n].pSysMem = mem + va; in[n].SysMemPitch = ((w + 3) / 4) * bb; }
            else {
                uint32_t *o = mine[n] = malloc((size_t)w * h * 4); int ok = o != NULL;
                if (ok && bb) { uint32_t x, y, c; for (y = 0; y < h; y++) for (x = 0; x < w; x++) { c = 0; d3d8_dxt_decode_texel(mem + va, t->color, x, y, w, &c); o[y * w + x] = bgra(c); } }
                else if (ok) ok = decode(t->color, va, w, h, t->pitch, t->palette, swz, o);
                if (!ok) {
                    static uint32_t said[8]; if (!(said[(t->color >> 5) & 7] >> (t->color & 31) & 1)) { said[(t->color >> 5) & 7] |= 1u << (t->color & 31); fprintf(stderr, "[GPU11] texture format 0x%02X not supported (%ux%u)\n", t->color, w, h); }
                    goto out;
                }
                in[n].pSysMem = o; in[n].SysMemPitch = w * 4;
            }
            va += level_bytes(t, w, h, bb);
        }
    }
    hr = ID3D11Device_CreateTexture2D(D, &td, in, &tx);
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)tx, NULL, &e->srv);
    if (FAILED(hr)) fprintf(stderr, "[GPU11] texture %ux%u fmt 0x%02X levels %u: 0x%08lX\n", t->width, t->height, t->color, levels, (unsigned long)hr);
    else e->bad = 0;
    REL(tx);
out:
    for (f = 0; f < 6 * 14; f++) free(mine[f]);
}

static int s_big;   /* set by tex_get: levels of a sharper texture, 0 for an original */
static ID3D11ShaderResourceView *tex_get(const Nv2aRcTex *t)
{
    Nv2aRcTex k = *t; uint32_t h; Tex *e;
    k.addr_u = k.addr_v = k.filter = k.border = 0; k.border_color = 0; k.valid = 1; if (k.color != 0x0B) k.palette = 0;
    if (fmt_swizzled(k.color) || d3d8_format_dxt_block_bytes(k.color)) k.pitch = 0;
    h = (uint32_t)(mix(mix(k.offset, k.color | k.width << 8), k.height | (uint64_t)k.palette << 16) >> 20) & 4095;
    for (e = s_tex[h]; e && memcmp(&e->k, &k, sizeof k); e = e->next) ;
    if (!e) {
        if (!(e = calloc(1, sizeof *e))) return NULL;
        e->k = k; e->next = s_tex[h]; s_tex[h] = e; s_ntex++;
        e->bytes = k.cube ? ((face_bytes(&k) + 127) & ~127u) * 6 : face_bytes(&k);
        e->fp = fingerprint(k.offset, e->bytes, 0); e->fpfull = fingerprint(k.offset, e->bytes, 1);
        if (k.palette) e->fp = mix(e->fp, fingerprint(k.palette, 1024, 1));
        e->checked = s_frame; e->full = s_frame; tex_build(e);
    } else if (e->checked != s_frame) {
        uint64_t fp = fingerprint(k.offset, e->bytes, 0); int stale;
        if (k.palette) fp = mix(fp, fingerprint(k.palette, 1024, 1));
        stale = fp != e->fp;
        if (!stale && s_frame - e->full >= 30u + (h & 15)) { uint64_t ff = fingerprint(k.offset, e->bytes, 1); stale = ff != e->fpfull; e->full = s_frame; }
        if (stale) { e->fp = fp; e->fpfull = fingerprint(k.offset, e->bytes, 1); e->full = s_frame; tex_build(e); }
        e->checked = s_frame;
    }
    e->used = s_frame; s_big = e->big;
    if (e->btn) { extern int lotd_prompts(void); int u = lotd_prompts(); ID3D11ShaderResourceView *v = u == 1 ? NULL : sign(u == 2, e->btn - 1); if (v) { s_big = 9; return v; } }
    return e->srv;
}

static void tex_sweep(void)
{
    int i; for (i = 0; i < 4096; i++) { Tex **p = &s_tex[i]; while (*p) { Tex *e = *p; if (s_frame - e->used > 900) { *p = e->next; REL(e->srv); free(e); s_ntex--; } else p = &e->next; } }
}

/* ---- render targets --------------------------------------------------- */
typedef struct { uint32_t va, w, h, pitch, bpp, format; int swz, pw, ph, main, hi_on, scene; uint32_t fr, ctw; float sx, sy; ID3D11Texture2D *hi; ID3D11RenderTargetView *hrtv; ID3D11ShaderResourceView *hsrv; ID3D11Texture2D *t, *ct; ID3D11RenderTargetView *rtv; ID3D11ShaderResourceView *srv, *csrv; int dirty, cpu; uint64_t fp; uint32_t checked, used; } Rt;
typedef struct { uint32_t va, w, h; int pw, ph; ID3D11Texture2D *t; ID3D11DepthStencilView *v; ID3D11ShaderResourceView *srv; uint32_t used; } Zb;
static Rt s_rt[48]; static Zb s_zb[32];

static ID3D11Texture2D *mktex(uint32_t w, uint32_t h, DXGI_FORMAT f, UINT bind)
{
    D3D11_TEXTURE2D_DESC d = {0}; ID3D11Texture2D *t = NULL; HRESULT hr;
    d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1; d.BindFlags = bind;
    hr = ID3D11Device_CreateTexture2D(D, &d, NULL, &t);
    if (FAILED(hr)) say("render texture", hr);
    return t;
}

static void rt_free(Rt *r) { REL(r->hi); REL(r->hrtv); REL(r->hsrv); REL(r->t); REL(r->ct); REL(r->rtv); REL(r->srv); REL(r->csrv); memset(r, 0, sizeof *r); }

static void set_vp(uint32_t w, uint32_t h) { D3D11_VIEWPORT v = { 0, 0, 0, 0, 0, 1 }; v.Width = (float)w; v.Height = (float)h; ID3D11DeviceContext_RSSetViewports(C, 1, &v); }

/* src rectangle (0..1) of srv over the current target's viewport */
static void blit(ID3D11ShaderResourceView *srv, float u, float v, float du, float dv)
{
    float cb[8] = { u, v, du, dv, 0, 0, 0, 0 }; ID3D11ShaderResourceView *nul = NULL;
    put(s_cbb, cb, sizeof cb);
    ID3D11DeviceContext_IASetInputLayout(C, NULL); ID3D11DeviceContext_IASetPrimitiveTopology(C, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_VSSetShader(C, s_vsblit, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(C, 1, 1, &s_cbb);
    if (s_fin && (s_v[V_SHARP] || s_v[V_BRI] != 50 || s_v[V_CON] != 50 || s_v[V_GAM] != 50 || s_v[V_SAT] != 50)) {       /* the finished picture with the colors of the F9 menu */
        float g[8] = { powf(2, (s_v[V_BRI] - 50) / 50.f), powf(2, (s_v[V_CON] - 50) / 100.f), powf(2, (50 - s_v[V_GAM]) / 50.f), s_v[V_SAT] / 50.f, s_v[V_SHARP] / 100.f, 0, 0, 0 };
        put(s_cbg, g, sizeof g); ID3D11DeviceContext_PSSetConstantBuffers(C, 4, 1, &s_cbg); ID3D11DeviceContext_PSSetShader(C, s_psfinal, NULL, 0);
    } else
    ID3D11DeviceContext_PSSetShader(C, s_psblit, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(C, 0, 1, &srv); ID3D11DeviceContext_PSSetSamplers(C, 0, 1, &s_linclamp);
    ID3D11DeviceContext_RSSetState(C, s_rsnone); ID3D11DeviceContext_OMSetBlendState(C, NULL, NULL, 0xFFFFFFFFu); ID3D11DeviceContext_OMSetDepthStencilState(C, NULL, 0);
    ID3D11DeviceContext_Draw(C, 4, 0);
    ID3D11DeviceContext_PSSetShaderResources(C, 0, 1, &nul);
}

/* the title wrote pixels into this surface itself: bring them over */
static void rt_upload(Rt *r)
{
    uint32_t *px, f; D3D11_TEXTURE2D_DESC td = {0}; D3D11_SUBRESOURCE_DATA in = {0}; ID3D11Texture2D *t = NULL; ID3D11ShaderResourceView *v = NULL; D3D11_RECT sc;
    if (r->w > 4096 || r->h > 4096 || !(px = malloc((size_t)r->w * r->h * 4))) return;
    f = r->bpp == 4 ? 0x1E : r->bpp == 2 ? ((r->format & 15) == 3 ? 0x11 : 0x1C) : 0x13;
    if (decode(f, r->va, r->w, r->h, r->pitch, 0, r->swz, px)) {
        td.Width = r->w; td.Height = r->h; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        in.pSysMem = px; in.SysMemPitch = r->w * 4;
        ID3D11Device_CreateTexture2D(D, &td, &in, &t);
        if (t) ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)t, NULL, &v);
        if (v) {
            ID3D11DeviceContext_OMSetRenderTargets(C, 1, &r->rtv, NULL); set_vp(r->pw, r->ph); r->hi_on = 0;
            sc.left = sc.top = 0; sc.right = r->pw; sc.bottom = r->ph; ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc);
            blit(v, 0, 0, 1, 1); r->dirty = 1;
        }
        REL(v); REL(t);
    }
    free(px);
}

static void rt_check(Rt *r)
{
    uint64_t fp;
    if (r->checked == s_frame) return;
    r->checked = s_frame; fp = fingerprint(r->va, r->pitch * r->h, 0);
    if (fp != r->fp) { r->fp = fp; rt_upload(r); }
}

static Rt *rt_find(uint32_t va) { int i; for (i = 0; i < 48; i++) if (s_rt[i].t && s_rt[i].va == va) return &s_rt[i]; return NULL; }

static void rt_touch(Rt *r) { if (r->fr != s_frame) r->hi_on = r->scene = 0; r->fr = r->used = s_frame; }   /* a new picture starts at the drawing size again */
static Rt *rt_get(const Nv2aRcDraw *d)
{
    uint32_t w, h, bpp = d->s.bytes_per_pixel, va = d->s.color_va; int swz = ((d->format >> 8) & 15) == 2, i, best = 0; Rt *r = rt_find(va), old;
    if (!bpp || !va) return NULL;
    if (swz) { w = 1u << ((d->format >> 16) & 15); h = 1u << ((d->format >> 24) & 15); }
    else { w = d->s.pitch / bpp; h = d->clip_y + d->s.height; }
    if (!w || !h || w > 4096 || h > 4096) return NULL;
    if (r && r->w == w && r->bpp == bpp && r->swz == swz && r->h >= h) { rt_touch(r); r->format = d->format; rt_check(r); return r; }
    /* the game uses its small shadow pictures plain for the clear and swizzled for drawing, every frame: the same picture either way */
    if (r && r->w == w && r->bpp == bpp && r->h == h) { r->swz = swz; r->pitch = swz ? w * bpp : d->s.pitch; rt_touch(r); r->format = d->format; rt_check(r); return r; }
    memset(&old, 0, sizeof old);
    if (r) { if (r->w == w && r->bpp == bpp && r->swz == swz) old = *r; else rt_free(r); }
    else { for (i = 0; i < 48; i++) { if (!s_rt[i].t) { best = i; break; } if (s_rt[i].used < s_rt[best].used) best = i; } r = &s_rt[best]; if (r->t) rt_free(r); }
    memset(r, 0, sizeof *r);
    r->va = va; r->w = w; r->h = h; r->bpp = bpp; r->swz = swz; r->pitch = swz ? w * bpp : d->s.pitch; r->format = d->format; r->used = r->fr = s_frame;
    r->main = w == 640 && h == 480 && !swz && bpp >= 2; r->sx = r->main ? s_rw / 640.f : (float)s_scale; r->sy = r->main ? s_rh / 480.f : (float)s_scale;
    while (!r->main && (w * r->sx > 8192 || h * r->sy > 8192) && r->sx > 1) r->sx = r->sy = r->sx / 2;
    r->pw = (int)ceilf(w * r->sx - 0.01f); r->ph = (int)ceilf(h * r->sy - 0.01f);
    if (!(r->t = mktex(r->pw, r->ph, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE))) { rt_free(r); return NULL; }
    ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)r->t, NULL, &r->rtv);
    ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)r->t, NULL, &r->srv);
    r->fp = fingerprint(va, r->pitch * h, 0); r->checked = s_frame;
    { float z[4] = {0}; ID3D11DeviceContext_ClearRenderTargetView(C, r->rtv, z); }
    { static int n; if (n++ < 200) fprintf(stderr, "[GPU11] surface 0x%08X %ux%u, %u bytes per pixel%s\n", va, w, h, bpp, swz ? ", swizzled" : ""); }
    if (old.t) {
        D3D11_BOX b = { 0, 0, 0, 0, 0, 1 }; b.right = old.pw < r->pw ? old.pw : r->pw; b.bottom = old.ph < r->ph ? old.ph : r->ph;
        ID3D11DeviceContext_CopySubresourceRegion(C, (ID3D11Resource *)r->t, 0, 0, 0, 0, (ID3D11Resource *)old.t, 0, &b); rt_free(&old);
    }
    return r;
}

static Zb *zb_get(uint32_t va, const Rt *r)
{
    int i, best = 0, pw = r->hi_on ? s_ow : r->pw, ph = r->hi_on ? s_oh : r->ph; Zb *z;
    if (!va) return NULL;
    for (i = 0; i < 32; i++) if (s_zb[i].t && s_zb[i].va == va && s_zb[i].w == r->w && s_zb[i].h == r->h && s_zb[i].pw == pw && s_zb[i].ph == ph) { s_zb[i].used = s_frame; return &s_zb[i]; }
    for (i = 0; i < 32; i++) { if (!s_zb[i].t) { best = i; break; } if (s_zb[i].used < s_zb[best].used) best = i; }
    z = &s_zb[best]; REL(z->srv); REL(z->v); REL(z->t); z->pw = pw; z->ph = ph; z->va = va; z->w = r->w; z->h = r->h; z->used = s_frame;
    if (!(z->t = mktex(pw, ph, DXGI_FORMAT_R24G8_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE))) return NULL;
    { D3D11_DEPTH_STENCIL_VIEW_DESC v; D3D11_SHADER_RESOURCE_VIEW_DESC q; memset(&v, 0, sizeof v); memset(&q, 0, sizeof q); v.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      q.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; q.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; q.Texture2D.MipLevels = 1;
      ID3D11Device_CreateDepthStencilView(D, (ID3D11Resource *)z->t, &v, &z->v); ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)z->t, &q, &z->srv); }
    ID3D11DeviceContext_ClearDepthStencilView(C, z->v, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    return z;
}

/* ---- pixel shaders ---------------------------------------------------- */
typedef struct {
    uint32_t cicw[8], aicw[8], cocw[8], aocw[8], f0, f1, control, prog, clip, alphaf, inputs;
    uint8_t kind[4];        /* 0 2D, 1 cube */
    uint8_t one[4], kill[4];
    uint32_t rc, mv;
} PsKey;
typedef struct Ps { struct Ps *next; PsKey k; ID3D11PixelShader *ps; } Ps;
static Ps *s_ps[512]; static int s_nps;
typedef struct { float c0[8][4], c1[8][4], fc0[4], fc1[4], fog[4], ts[4][4], bm[4][4], misc[4]; } PsCb;

static char s_src[65536]; static size_t s_n;
static void E(const char *f, ...) { va_list a; va_start(a, f); s_n += vsnprintf(s_src + s_n, sizeof s_src - s_n, f, a); va_end(a); }
static const char *const k_reg[16] = { "zz", "c0", "c1", "fg", "v0", "v1", "zz", "zz", "t0", "t1", "t2", "t3", "r0", "r1", "sm", "ef" };

static const char *in_(uint32_t b, int alpha)
{
    static char buf[16][96]; static int n; char *o = buf[n++ & 15], s[24];
    snprintf(s, sizeof s, "%s.%s", k_reg[b & 15], alpha ? ((b & 16) ? "a" : "b") : ((b & 16) ? "aaa" : "rgb"));
    switch ((b >> 5) & 7) {
    case 0: snprintf(o, 96, "max(%s,0)", s); break;
    case 1: snprintf(o, 96, "(1-saturate(%s))", s); break;
    case 2: snprintf(o, 96, "(2*max(%s,0)-1)", s); break;
    case 3: snprintf(o, 96, "(1-2*max(%s,0))", s); break;
    case 4: snprintf(o, 96, "(max(%s,0)-0.5)", s); break;
    case 5: snprintf(o, 96, "(0.5-max(%s,0))", s); break;
    case 6: snprintf(o, 96, "%s", s); break;
    default: snprintf(o, 96, "(-%s)", s); break;
    }
    return o;
}

static const char *out_(uint32_t m)
{
    switch (m & 0x38) {
    case 0x08: return "clamp((%s)-0.5,-1,1)"; case 0x10: return "clamp((%s)*2,-1,1)"; case 0x18: return "clamp(((%s)-0.5)*2,-1,1)";
    case 0x20: return "clamp((%s)*4,-1,1)"; case 0x30: return "clamp((%s)*0.5,-1,1)"; default: return "clamp(%s,-1,1)";
    }
}

static void gen(const PsKey *k)
{
    uint32_t i, s, n = k->control & 0xFF, fl = k->control >> 8; s_n = 0;
    E("cbuffer P:register(b0){float4 C0[8];float4 C1[8];float4 FC0;float4 FC1;float4 FOG;float4 TS[4];float4 BM[4];float4 MISC;};\n");
    for (i = 0; i < 4; i++) E("%s T%u:register(t%u);SamplerState S%u:register(s%u);\n", k->kind[i] ? "TextureCube" : "Texture2D", i, i, i, i);
    E("float sg(float x){x*=255;return (x>=127.5?x-256:x)/127;}\n"
      "float4 main(float4 p:SV_Position,float4 v0:C0,float4 v1:C1,float f:F,float4 a0:T0,float4 a1:T1,float4 a2:T2,float4 a3:T3,float3 ma:M0,float3 mb:M1%s{\n", k->mv ? ",out float2 mvo:SV_Target1):SV_Target0" : "):SV_Target");
    E(      "float4 zz=0,c0=0,c1=0,sm=0,ef=0,r0=0,r1=0,fg=float4(FOG.rgb,f);float4 t0=float4(0,0,0,1),t1=t0,t2=t0,t3=t0;float q;\n");
    for (i = 0; i < 4; i++) {
        uint32_t m = (k->prog >> (i * 5)) & 31, src = i < 2 ? 0 : (k->inputs >> (i == 2 ? 16 : 20)) & 15; if (src >= i) src = 0;
        switch (m) {
        case 0: break;
        case 1: case 2:
            if (k->kind[i]) E("t%u=T%u.Sample(S%u,a%u.xyz);", i, i, i, i);
            else E("q=a%u.w==0?1:a%u.w;t%u=T%u.Sample(S%u,a%u.xy/q*TS[%u].xy);", i, i, i, i, i, i, i);
            break;
        case 3: if (k->kind[i]) E("t%u=T%u.Sample(S%u,a%u.xyz);", i, i, i, i); else E("t%u=T%u.Sample(S%u,a%u.xy*TS[%u].xy);", i, i, i, i, i); break;
        case 4: E("t%u=saturate(a%u);", i, i); break;
        case 5: { uint32_t j; E("t%u=0;", i); for (j = 0; j < 4; j++) E("if(a%u.%c%s0)discard;", i, "xyzw"[j], (k->clip >> (i * 4 + j)) & 1 ? ">=" : "<"); break; }
        case 6: case 7:
            if (k->kind[i]) { E("t%u=T%u.Sample(S%u,a%u.xyz);", i, i, i, i); break; }
            E("{float2 b=float2(sg(t%u.b),sg(t%u.g));q=a%u.w==0?1:a%u.w;t%u=T%u.Sample(S%u,(a%u.xy/q+float2(BM[%u].x*b.x+BM[%u].z*b.y,BM[%u].y*b.x+BM[%u].w*b.y))*TS[%u].xy);", src, src, i, i, i, i, i, i, i, i, i, i, i);
            if (m == 7) E("t%u.rgb*=TS[%u].z*t%u.r+TS[%u].w;", i, i, src, i);
            E("}"); break;
        default: E("t%u=0;", i); break;
        }
        if (m && m != 4 && m != 5 && k->one[i]) E("t%u.a=1;", i);
        if (m && m != 4 && m != 5 && k->kill[i]) E("if(t%u.a<=0)discard;", i);
        E("\n");
    }
    if (!k->rc) E("float4 o=v0*((%u)?t0:1);\n", k->prog & 31);
    else {
        if (k->prog & 31) E("r0.a=t0.a;\n"); else E("r0.a=1;\n");
        if (n > 8) n = 8;
        E("float3 A,B,Cc,Dd,ab,cd,ms;float aA,aB,aC,aD,aab,acd,ams;bool mx;\n");
        for (s = 0; s < n; s++) {
            uint32_t ic = k->cicw[s], oc = k->cocw[s], ia = k->aicw[s], oa = k->aocw[s], f = oc >> 12, af = oa >> 12;
            E("c0=C0[%u];c1=C1[%u];", (fl & 0x10) ? s : 0, (fl & 0x100) ? s : 0);
            if (((f | af) & 4)) E((fl & 1) ? "mx=r0.a>=0.5;" : "mx=((int)(r0.a*255))&1;");
            E("A=%s;B=%s;Cc=%s;Dd=%s;", in_(ic >> 24, 0), in_(ic >> 16, 0), in_(ic >> 8, 0), in_(ic, 0));
            E("aA=%s;aB=%s;aC=%s;aD=%s;\n", in_(ia >> 24, 1), in_(ia >> 16, 1), in_(ia >> 8, 1), in_(ia, 1));
            E("ab=%s;cd=%s;", (f & 2) ? "dot(A,B)" : "A*B", (f & 1) ? "dot(Cc,Dd)" : "Cc*Dd"); E("ms=%s;", (f & 4) ? "(mx?cd:ab)" : "ab+cd");
            E("ab="); E(out_(f), "ab"); E(";cd="); E(out_(f), "cd"); E(";ms="); E(out_(f), "ms"); E(";");
            E("aab=aA*aB;acd=aC*aD;ams=%s;", (af & 4) ? "(mx?acd:aab)" : "aab+acd");
            E("aab="); E(out_(af), "aab"); E(";acd="); E(out_(af), "acd"); E(";ams="); E(out_(af), "ams"); E(";\n");
#define DST(x) ((x) & 15)
            if (DST(oc >> 4)) { E("%s.rgb=ab;", k_reg[DST(oc >> 4)]); if (f & 0x80) E("%s.a=ab.b;", k_reg[DST(oc >> 4)]); }
            if (DST(oc)) { E("%s.rgb=cd;", k_reg[DST(oc)]); if (f & 0x40) E("%s.a=cd.b;", k_reg[DST(oc)]); }
            if (DST(oc >> 8)) E("%s.rgb=ms;", k_reg[DST(oc >> 8)]);
            if (DST(oa >> 4)) E("%s.a=aab;", k_reg[DST(oa >> 4)]);
            if (DST(oa)) E("%s.a=acd;", k_reg[DST(oa)]);
            if (DST(oa >> 8)) E("%s.a=ams;", k_reg[DST(oa >> 8)]);
            E("zz=0;\n");
        }
        if (k->f0 || k->f1) {
            uint32_t ff = k->f1 & 0xFF;
            E("c0=FC0;c1=FC1;sm=float4(%s+%s,0);", (ff & 0x40) ? "(1-v1.rgb)" : "v1.rgb", (ff & 0x20) ? "(1-r0.rgb)" : "r0.rgb");
            if (ff & 0x80) E("sm=saturate(sm);");
            E("ef=float4(%s*%s,0);", in_(k->f1 >> 24, 0), in_(k->f1 >> 16, 0));
            E("A=%s;B=%s;Cc=%s;Dd=%s;", in_(k->f0 >> 24, 0), in_(k->f0 >> 16, 0), in_(k->f0 >> 8, 0), in_(k->f0, 0));
            E("float4 o=saturate(float4(Dd+Cc*(1-A)+B*A,%s));\n", in_(k->f1 >> 8, 1));
        } else E("float4 o=saturate(r0);\n");
    }
    if (k->alphaf) {
        static const char *const op[8] = { "false", "a<MISC.x", "a==MISC.x", "a<=MISC.x", "a>MISC.x", "a!=MISC.x", "a>=MISC.x", "true" };
        E("float a=floor(o.a*255+0.5);if(!(%s))discard;\n", op[k->alphaf & 7]);
    }
    if (k->mv) E("mvo=mb.z>1e-6?mb.xy/mb.z-ma.xy/ma.z:float2(1e5,1e5);\n");
    E("return o;}\n");
}

static ID3D11PixelShader *ps_get(const PsKey *k)
{
    const uint32_t *w = (const uint32_t *)k; uint64_t h = 0; uint32_t i; Ps *e; ID3DBlob *b;
    for (i = 0; i < sizeof *k / 4; i++) h = mix(h, w[i]);
    for (e = s_ps[(h >> 20) & 511]; e && memcmp(&e->k, k, sizeof *k); e = e->next) ;
    if (e) return e->ps;
    if (!(e = calloc(1, sizeof *e))) return NULL;
    e->k = *k; e->next = s_ps[(h >> 20) & 511]; s_ps[(h >> 20) & 511] = e; s_nps++; s_newsh++;
    gen(k);
    if ((b = compile(s_src, "main", "ps_5_0"))) { ID3D11Device_CreatePixelShader(D, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &e->ps); REL(b); }
    if (getenv("LOTD_GPU_DUMP")) fprintf(stderr, "[GPU11] shader %d\n%s\n", s_nps, s_src);
    return e->ps;
}

/* ---- fixed state, cached by description -------------------------------- */
#define CACHE(T, DT, N, CREATE) \
static T *get_##N(const DT *d) { static struct { DT d; T *o; } c[512]; static int n; int i; HRESULT hr; \
    for (i = 0; i < n; i++) if (!memcmp(&c[i].d, d, sizeof *d)) return c[i].o; \
    if (n == 512) return c[0].o; \
    hr = CREATE(D, d, &c[n].o); if (FAILED(hr)) say(#N " state", hr); c[n].d = *d; return c[n++].o; }
CACHE(ID3D11BlendState, D3D11_BLEND_DESC, blend, ID3D11Device_CreateBlendState)
CACHE(ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC, depth, ID3D11Device_CreateDepthStencilState)
CACHE(ID3D11RasterizerState, D3D11_RASTERIZER_DESC, raster, ID3D11Device_CreateRasterizerState)
CACHE(ID3D11SamplerState, D3D11_SAMPLER_DESC, sampler, ID3D11Device_CreateSamplerState)

static D3D11_BLEND bf(uint32_t f, int a)
{
    switch (f) {
    case 0: return D3D11_BLEND_ZERO; case 1: return D3D11_BLEND_ONE;
    case 0x300: return a ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR; case 0x301: return a ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
    case 0x302: return D3D11_BLEND_SRC_ALPHA; case 0x303: return D3D11_BLEND_INV_SRC_ALPHA; case 0x304: return D3D11_BLEND_DEST_ALPHA; case 0x305: return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x306: return a ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR; case 0x307: return a ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case 0x308: return a ? D3D11_BLEND_ONE : D3D11_BLEND_SRC_ALPHA_SAT; case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR; default: return D3D11_BLEND_INV_BLEND_FACTOR;
    }
}
static D3D11_BLEND_OP bo(uint32_t e)
{
    switch (e) { case 0x8007: return D3D11_BLEND_OP_MIN; case 0x8008: return D3D11_BLEND_OP_MAX; case 0x800A: return D3D11_BLEND_OP_SUBTRACT;
    case 0x800B: case 0xF005: return D3D11_BLEND_OP_REV_SUBTRACT; default: return D3D11_BLEND_OP_ADD; }
}
static D3D11_COMPARISON_FUNC cf(uint32_t f) { return f >= 0x200 && f <= 0x207 ? (D3D11_COMPARISON_FUNC)(f - 0x200 + 1) : D3D11_COMPARISON_ALWAYS; }
static D3D11_STENCIL_OP so(uint32_t o)
{
    switch (o) { case 0: return D3D11_STENCIL_OP_ZERO; case 0x1E01: return D3D11_STENCIL_OP_REPLACE; case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT; case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT; case 0x8507: return D3D11_STENCIL_OP_INCR; case 0x8508: return D3D11_STENCIL_OP_DECR; default: return D3D11_STENCIL_OP_KEEP; }
}
static UINT8 wmask(uint32_t m) { return (UINT8)(((m >> 16) & 1) | ((m >> 8) & 1) << 1 | (m & 1) << 2 | ((m >> 24) & 1) << 3); }
static void unpack(uint32_t c, float o[4]) { o[0] = ((c >> 16) & 255) / 255.f; o[1] = ((c >> 8) & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f; }
static float regf(const Nv2aRcDraw *d, uint32_t m) { float f; memcpy(&f, &d->reg[m / 4], 4); return f; }
static float zmax(const Nv2aRcDraw *d) { return ((d->format >> 4) & 15) == 1 ? 65535.f : 16777215.f; }

static ID3D11SamplerState *samp(const Nv2aRcDraw *d, int i, int mips)
{
    const Nv2aRcTex *t = &d->tex[i]; D3D11_SAMPLER_DESC s; uint32_t mn = (t->filter >> 16) & 0xFF, mg = (t->filter >> 24) & 15, a[2], j; D3D11_TEXTURE_ADDRESS_MODE m[2]; int lb;
    int minl = mn == 2 || mn == 4 || mn == 6 || mn == 7, magl = mg == 2 || mg == 4, mipl = mn == 5 || mn == 6, usemip = (mn >= 3 && mn <= 6 && mips) || mips == 2;
    memset(&s, 0, sizeof s); a[0] = t->addr_u; a[1] = t->addr_v;
    for (j = 0; j < 2; j++) m[j] = a[j] == 1 ? D3D11_TEXTURE_ADDRESS_WRAP : a[j] == 2 ? D3D11_TEXTURE_ADDRESS_MIRROR : a[j] == 4 && t->border_color ? D3D11_TEXTURE_ADDRESS_BORDER : D3D11_TEXTURE_ADDRESS_CLAMP;
    s.AddressU = m[0]; s.AddressV = m[1]; s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (usemip && minl && magl && s_v[V_ANISO]) { s.Filter = D3D11_FILTER_ANISOTROPIC; s.MaxAnisotropy = 1u << s_v[V_ANISO]; }
    else s.Filter = (D3D11_FILTER)((minl ? 0x10 : 0) | (magl ? 0x4 : 0) | (mipl ? 0x1 : 0));
    s.MaxLOD = usemip ? 100.f : 0.f;
    lb = (int)(t->filter & 0x1FFF); if (lb & 0x1000) lb -= 0x2000; if (usemip) s.MipLODBias = (mips == 2 ? 0 : lb / 256.f) - (s_aa == AA_DLSS ? 0.415f - log2f(s_part) : s_aa == AA_DLAA ? 0.5f : 0);
    unpack(t->border, s.BorderColor); s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    return get_sampler(&s);
}

static void scissor(const Rt *r, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    D3D11_RECT s; if (x1 > r->w) x1 = r->w; if (y1 > r->h) y1 = r->h;
    s.left = (LONG)(x0 * r->sx + 0.01f); s.top = (LONG)(y0 * r->sy + 0.01f); s.right = (LONG)ceilf(x1 * r->sx - 0.01f); s.bottom = (LONG)ceilf(y1 * r->sy - 0.01f);
    if (r->hi_on) { s.left = s.left * s_ow / s_rw; s.top = s.top * s_oh / s_rh; s.right = (s.right * s_ow + s_rw - 1) / s_rw; s.bottom = (s.bottom * s_oh + s_rh - 1) / s_rh; } ID3D11DeviceContext_RSSetScissorRects(C, 1, &s);
}

/* LOTD_DRAW_LOG=N: every N seconds, list all draws of one frame. */
static int s_logging;
static void draw_log(const Nv2aRcDraw *d)
{
    uint32_t i, j; const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    fprintf(stderr, "[DRAW] frame %u target %08X %ux%u fmt %X tris %u verts %u rc %d prog %05X stages %u | blend %d %X/%X mask %08X atest %d %X/%u depth %d w%d f%X cull %d %X/%X\n", s_frame, d->s.color_va, d->s.width, d->s.height, d->format, d->ni / 3, d->nv, d->rc_seen,
            d->rc.stage_program, d->rc.control & 255, d->rs.blend_enable, d->rs.blend_src, d->rs.blend_dst, d->rs.color_mask, d->rs.alpha_test_enable, d->rs.alpha_func, d->rs.alpha_ref, d->rs.depth_test_enable, d->rs.depth_write, d->rs.depth_func, d->rs.cull_enable, d->rs.cull_face, d->rs.front_face);
    fprintf(stderr, "[DRAW]   color in %08X %08X out %08X %08X alpha in %08X out %08X final %08X %08X c0 %08X c1 %08X\n", d->rc.color_icw[0], d->rc.color_icw[1], d->rc.color_ocw[0], d->rc.color_ocw[1], d->rc.alpha_icw[0], d->rc.alpha_ocw[0], d->rc.final0, d->rc.final1, d->rc.factor0[0], d->rc.factor1[0]);
    fprintf(stderr, "[DRAW]   vertex mode %u lighting %u colmat %X lights %X ambient %.3f emission %.3f fog gen %u mode %X on %u param %g %g plane %g %g %g %g texgen %X %X %X %X matrix %u %u %u %u\n", d->reg[0x1E94 / 4] & 3, d->reg[0x314 / 4], d->reg[0x298 / 4], d->reg[0x3BC / 4], regf(d, 0xA10), regf(d, 0x3A8), d->reg[0x2A0 / 4], d->reg[0x29C / 4], d->reg[0x2A4 / 4], regf(d, 0x9C0), regf(d, 0x9C4), regf(d, 0x9D0), regf(d, 0x9D4), regf(d, 0x9D8), regf(d, 0x9DC), d->reg[0x3C0 / 4], d->reg[0x3D0 / 4], d->reg[0x3E0 / 4], d->reg[0x3F0 / 4], d->reg[0x420 / 4], d->reg[0x424 / 4], d->reg[0x428 / 4], d->reg[0x42C / 4]);
    for (i = 0; i < 4; i++) if (d->tex[i].valid) {
        const Nv2aRcTex *t = &d->tex[i]; uint32_t n = t->cube ? 0 : face_bytes(t), sum = 0;
        for (j = 0; j < n; j++) sum += mem[t->offset + j];
        fprintf(stderr, "[DRAW]   tex%u %08X %ux%u pitch %u fmt %02X levels %u cube %d, average byte %u\n", i, t->offset, t->width, t->height, t->pitch, t->color, t->levels, t->cube, n ? sum / n : 0);
    }
    for (i = 0; i < 4 && i < d->nv; i++) { const float *v = (const float *)&d->v[i]; fprintf(stderr, "[DRAW]   v%u", i); for (j = 0; j < sizeof(Nv2aVshOutput) / 4 && j < 48; j++) fprintf(stderr, " %g", v[j]); fputc('\n', stderr); }
}

static struct { Rt *r; uint32_t va; float u, v, du, dv; uint32_t w, h; } s_last;
/* ---- from the scene to the finished picture ----------------------------- */
static ID3D11Texture2D *s_mvt[2]; static ID3D11RenderTargetView *s_mvr[2]; static ID3D11ShaderResourceView *s_mvs; static int s_mvw, s_mvh;
static Zb *s_mainz; static uint32_t s_done_frame, s_mv_frame, s_njit; static float s_jx, s_jy, s_zm = 16777215.f; static ULONGLONG s_done_t; static int s_cut;
/* last picture's points, to know where every point was */
typedef struct { uint64_t key; uint32_t nv, at; int next, taken; } Mo;
#define N_MO 4096
#define N_MP 600000
typedef struct { Mo m[N_MO]; int head[1024], n; uint32_t np, frame; float (*p)[4]; } MoSet;
static MoSet s_mo[2]; static int s_moc; static uint32_t s_nmatch, s_nmiss;
/* the camera: the matrix most draws of a picture share */
typedef struct { float m[16], off[4]; int n; } Cam; static Cam s_cams[256]; static int s_ncam; static Cam s_cam_was; static int s_cam_was_ok;

static int inv4(const float *a, double *o)
{
    double m[4][8]; int i, j, k;
    for (i = 0; i < 4; i++) for (j = 0; j < 8; j++) m[i][j] = j < 4 ? a[i * 4 + j] : j - 4 == i;
    for (i = 0; i < 4; i++) {
        int b = i; double t;
        for (k = i + 1; k < 4; k++) if (fabs(m[k][i]) > fabs(m[b][i])) b = k;
        if (fabs(m[b][i]) < 1e-20) return 0;
        for (j = 0; j < 8; j++) { t = m[i][j]; m[i][j] = m[b][j]; m[b][j] = t; }
        t = m[i][i]; for (j = 0; j < 8; j++) m[i][j] /= t;
        for (k = 0; k < 4; k++) if (k != i) { t = m[k][i]; for (j = 0; j < 8; j++) m[k][j] -= t * m[i][j]; }
    }
    for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) o[i * 4 + j] = m[i][j + 4];
    return 1;
}

static void scene_begin(Rt *r)          /* first 3D draw of a picture */
{
    static const float far_[4] = { 1e5f, 1e5f, 0, 0 }; int i, n = s_aa == AA_DLSS ? s_v[V_AA] == 0 ? 64 : s_v[V_AA] == 1 ? 48 : 32 : 16; uint32_t k;
    r->scene = 1; s_mv_frame = s_frame; s_mainz = NULL; s_ncam = 0;
    s_moc ^= 1; memset(s_mo[s_moc].head, -1, sizeof s_mo[0].head); s_mo[s_moc].n = 0; s_mo[s_moc].np = 0; s_mo[s_moc].frame = s_frame;
    if (!s_mo[0].p) { s_mo[0].p = malloc(N_MP * 16); s_mo[1].p = malloc(N_MP * 16); memset(s_mo[1 - s_moc].head, -1, sizeof s_mo[0].head); }
    if (s_aa == AA_SUPER) { s_jx = s_jy = 0; return; }
    k = s_njit++ % n + 1; for (s_jx = 0, i = k, s_jy = 0.5f; i; i /= 2, s_jy /= 2) s_jx += (i % 2) * s_jy;
    { float f = 1 / 3.f, y = 0; for (i = k; i; i /= 3, f /= 3) y += (i % 3) * f; s_jy = y - 0.5f; } s_jx -= 0.5f;
    if (getenv("LOTD_NOJIT")) s_jx = s_jy = 0;
    if (!s_mvt[0] || s_mvw != r->pw || s_mvh != r->ph) {
        REL(s_mvs); for (i = 0; i < 2; i++) { REL(s_mvr[i]); REL(s_mvt[i]); if ((s_mvt[i] = mktex(r->pw, r->ph, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE))) ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)s_mvt[i], NULL, &s_mvr[i]); }
        if (s_mvt[0]) ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)s_mvt[0], NULL, &s_mvs); s_mvw = r->pw; s_mvh = r->ph;
    }
    if (s_mvr[0]) ID3D11DeviceContext_ClearRenderTargetView(C, s_mvr[0], far_);
}

/* where the points of this draw were in the last picture: x*w, y*w, 0, w each; 0 if unknown */
static int motion_find(const Nv2aRcDraw *d, float (*q)[4])
{
    MoSet *c = &s_mo[s_moc], *o = &s_mo[1 - s_moc]; uint64_t k = d->nv; uint32_t i, j; Mo *b = NULL; float best = 1e30f, lim; int e;
    if (!c->p || !o->p) return 0;
    k = mix(k, d->ni); k = mix(k, d->tex[0].valid ? d->tex[0].offset : 1); k = mix(k, d->idx[d->ni / 2] | (uint64_t)d->idx[d->ni - 1] << 32);
    if (c->n < N_MO && c->np + d->nv <= N_MP) {
        Mo *m = &c->m[c->n]; m->key = k; m->nv = d->nv; m->at = c->np; m->taken = 0; m->next = c->head[k >> 54]; c->head[k >> 54] = c->n++;
        for (i = 0; i < d->nv; i++) { const float *v = d->v[i].pos; float *t = c->p[c->np + i]; t[0] = v[0] * v[3]; t[1] = v[1] * v[3]; t[2] = 0; t[3] = v[3]; } c->np += d->nv;
    }
    if (o->frame + 1 != s_frame) return 0;
    lim = 90;                                                        /* points of a 640 wide picture; farther is another object */
    for (e = o->head[k >> 54]; e >= 0; e = o->m[e].next) {
        Mo *m = &o->m[e]; float s = 0; int n = 0;
        if (m->key != k || m->nv != d->nv || m->taken) continue;
        for (j = 0; j < 8; j++) {
            const float *v = d->v[(uint64_t)j * (d->nv - 1) / 7].pos, *t = o->p[m->at + (uint64_t)j * (d->nv - 1) / 7];
            if (v[3] <= 1 || t[3] <= 1) continue;
            s += fabsf(t[0] / t[3] - v[0]) + fabsf(t[1] / t[3] - v[1]) + 200 * fabsf(t[3] - v[3]) / (v[3] + 50); n++;
        }
        if (!n) { if (!b) b = m; continue; }
        if (s / n < best) { best = s / n; b = m; }
    }
    if (!b || (best > lim && best < 1e29f)) { s_nmiss++; return 0; }
    b->taken = 1; memcpy(q, o->p[b->at], (size_t)d->nv * 16); s_nmatch++;
    return 1;
}

static void cam_note(const Nv2aRcDraw *d)
{
    int i; const float *m = (const float *)&d->reg[0x680 / 4], *o = (const float *)&d->reg[0xA20 / 4];
    for (i = 0; i < s_ncam; i++) if (!memcmp(s_cams[i].m, m, 64)) { s_cams[i].n++; return; }
    if (s_ncam < 256) { Cam *c = &s_cams[s_ncam++]; memcpy(c->m, m, 64); memcpy(c->off, o, 16); c->n = 1; }
}

/* The scene is complete, what follows is text and display: make the picture at the screen's size. */
static void scene_end(Rt *r)
{
    ULONGLONG t = GetTickCount64(); int i, b = -1, ok = 0; D3D11_RECT sc = { 0, 0, 0, 0 };
    if (r->hi_on) return;
    if (!r->hi) {
        if (!(r->hi = mktex(s_ow, s_oh, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS))) return;
        ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)r->hi, NULL, &r->hrtv); ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)r->hi, NULL, &r->hsrv);
    }
    for (i = 0; i < s_ncam; i++) if (b < 0 || s_cams[i].n > s_cams[b].n) b = i;
    if (s_aa != AA_SUPER && s_mainz && s_mainz->srv && s_mvr[1] && s_mainz->pw == r->pw) {
        struct { float dm[16], ms[4], mo[4]; } cb; ID3D11ShaderResourceView *v[2], *nul[2] = { 0, 0 }; double iv[16]; int j, k, cut = s_done_frame + 1 != s_frame || !s_cam_was_ok;
        memset(&cb, 0, sizeof cb);
        if (b >= 0 && s_cam_was_ok && inv4(s_cams[b].m, iv)) {
            for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) { double a = 0; for (k = 0; k < 4; k++) a += s_cam_was.m[i * 4 + k] * iv[k * 4 + j]; cb.dm[i * 4 + j] = (float)a; }
        }
        cb.ms[0] = r->sx; cb.ms[1] = r->sy; if (b >= 0) { cb.mo[0] = s_cams[b].off[0]; cb.mo[1] = s_cams[b].off[1]; cb.mo[2] = s_cams[b].off[2]; } cb.mo[3] = s_zm;
        ID3D11DeviceContext_OMSetRenderTargets(C, 1, &s_mvr[1], NULL); set_vp(r->pw, r->ph); sc.right = r->pw; sc.bottom = r->ph; ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc);
        put(s_cbm, &cb, sizeof cb); { float q[8] = { 0, 0, 1, 1, 0, 0, 0, 0 }; put(s_cbb, q, sizeof q); }
        v[0] = s_mainz->srv; v[1] = s_mvs;
        ID3D11DeviceContext_IASetInputLayout(C, NULL); ID3D11DeviceContext_IASetPrimitiveTopology(C, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_VSSetShader(C, s_vsblit, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(C, 1, 1, &s_cbb); ID3D11DeviceContext_PSSetShader(C, s_psmv, NULL, 0);
        ID3D11DeviceContext_PSSetConstantBuffers(C, 3, 1, &s_cbm); ID3D11DeviceContext_PSSetShaderResources(C, 0, 2, v);
        ID3D11DeviceContext_RSSetState(C, s_rsnone); ID3D11DeviceContext_OMSetBlendState(C, NULL, NULL, 0xFFFFFFFFu); ID3D11DeviceContext_OMSetDepthStencilState(C, NULL, 0);
        ID3D11DeviceContext_Draw(C, 4, 0); ID3D11DeviceContext_PSSetShaderResources(C, 0, 2, nul); ID3D11DeviceContext_OMSetRenderTargets(C, 0, NULL, NULL);
        { static int sg; if (!sg) { const char *e = getenv("LOTD_JSIGN"); sg = e && *e == '-' ? -1 : 1; }
          ok = lotd_dlss_run(C, r->t, s_mainz->t, s_mvt[1], r->hi, r->pw, r->ph, s_ow, s_oh, s_jx * sg, s_jy * sg, cut || s_cut, (float)(t - s_done_t)); }
        s_cut = 0;
        if (!ok) { static int n; if (n++ > 30) { fprintf(stderr, "[GPU11] DLSS does not run, supersampling instead\n"); InterlockedExchange(&s_aa_next, 4); } }
    }
    s_cam_was_ok = b >= 0; if (b >= 0) s_cam_was = s_cams[b]; s_done_frame = s_frame; s_done_t = t;
    if (!ok) {
        ID3D11DeviceContext_OMSetRenderTargets(C, 1, &r->hrtv, NULL); set_vp(s_ow, s_oh); sc.right = s_ow; sc.bottom = s_oh; ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc);
        blit(r->srv, 0, 0, 1, 1);
    }
    r->hi_on = 1; r->dirty = 1;
    if (s_mainz && r->pw != s_ow) { Zb *h = zb_get(s_mainz->va, r); if (h) ID3D11DeviceContext_ClearDepthStencilView(C, h->v, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0); }   /* its own depth, empty */
}

/* another way of smoothing or another shape, from the next picture on */
static void aa_switch(void)
{
    LONG n = InterlockedExchange(&s_aa_next, -1); int i; if (n < 0) return;
    s_v[V_AA] = (int)n; s_wdone = 0; screen_setup(1); s_last.r = NULL;
    for (i = 0; i < 48; i++) if (s_rt[i].t && s_rt[i].main) rt_free(&s_rt[i]);
    for (i = 0; i < 32; i++) if (s_zb[i].t && s_zb[i].w == 640) { REL(s_zb[i].srv); REL(s_zb[i].v); REL(s_zb[i].t); memset(&s_zb[i], 0, sizeof s_zb[i]); }
    ID3D11DeviceContext_ClearState(C); lotd_dlss_drop(); s_mainz = NULL; s_cut = 1;
    fprintf(stderr, "[GPU11] now %s, scene %dx%d, screen %dx%d\n", k_aa[s_v[V_AA]], s_rw, s_rh, s_ow, s_oh); fflush(stderr);
}

static float s_qtmp[65536 * 2][4];
static void gpu_draw(const Nv2aRcDraw *d)
{
    UINT qoff = 0, qst = 0; int flat = 0, scene = 0, mv = 0, found = 0; float x0, x1, vcb[12];
    Rt *r; Zb *z = NULL; PsKey k; PsCb cb; ID3D11PixelShader *ps; ID3D11ShaderResourceView *srv[4] = {0}, *nul[4] = {0}; ID3D11SamplerState *sm[4] = {0};
    uint32_t i, vb = d->nv * sizeof(Nv2aVshOutput), ib = d->ni * 4, prog; D3D11_MAPPED_SUBRESOURCE m; UINT stride = sizeof(Nv2aVshOutput), off = 0; HRESULT hr; float bcol[4], vp[4];
    if (s_logging) draw_log(d);
    if (!init() || !d->nv || !d->ni || !(r = rt_get(d))) return;
    if (r->main) {
        flat = 1; x0 = x1 = d->v[0].pos[0];
        for (i = 0; i < d->nv; i++) { const float *v = d->v[i].pos; if (fabsf(v[3] - 1) > 1e-5f) { flat = 0; break; } if (v[0] < x0) x0 = v[0]; if (v[0] > x1) x1 = v[0]; }
        if (flat && x0 <= 1 && x1 >= 639) flat = 2;                                             /* covers the whole width */
        if (flat && d->v[0].pos[2] < 1 && r->scene) scene_end(r);                               /* display, drawn at depth 0 */
        if (!flat && !r->hi_on) { if (!r->scene) scene_begin(r); scene = 1; mv = s_aa != AA_SUPER && s_mvr[0] && (!d->rs.blend_enable || d->rs.depth_write); }
    }
    if (d->rs.depth_test_enable || d->rs.depth_write || d->rs.stencil_enable) z = zb_get(d->rs.zeta_va, r);

    memset(&k, 0, sizeof k); memset(&cb, 0, sizeof cb);
    if (scene && z && d->rs.depth_write) { s_mainz = z; s_zm = zmax(d); }
    if (mv && !z) mv = 0;
    k.mv = mv; prog = d->rc_seen ? d->rc.stage_program : (d->tex[0].valid ? 1 : 0);
    k.rc = d->rc_seen != 0; k.prog = prog;
    if (k.rc) {
        uint32_t n = d->rc.control & 0xFF; if (n > 8) n = 8;
        memcpy(k.cicw, d->rc.color_icw, n * 4); memcpy(k.aicw, d->rc.alpha_icw, n * 4); memcpy(k.cocw, d->rc.color_ocw, n * 4); memcpy(k.aocw, d->rc.alpha_ocw, n * 4);
        k.f0 = d->rc.final0; k.f1 = d->rc.final1; k.control = d->rc.control;
        for (i = 0; i < n; i++) { unpack(d->rc.factor0[i], cb.c0[i]); unpack(d->rc.factor1[i], cb.c1[i]); }
        unpack(d->rc.final_c0, cb.fc0); unpack(d->rc.final_c1, cb.fc1);
    }
    if (d->rs.alpha_test_enable && (d->rs.alpha_func & 7) != 7) k.alphaf = 8 | (d->rs.alpha_func & 7);
    cb.misc[0] = (float)(d->rs.alpha_ref & 255);
    cb.fog[0] = (d->fog_color & 255) / 255.f; cb.fog[1] = ((d->fog_color >> 8) & 255) / 255.f; cb.fog[2] = ((d->fog_color >> 16) & 255) / 255.f;
    for (i = 0; i < 4; i++) {
        const Nv2aRcTex *t = &d->tex[i]; uint32_t mode = (prog >> (i * 5)) & 31, j; Rt *a = NULL;
        cb.ts[i][0] = cb.ts[i][1] = 1;
        if (!mode || mode == 4) continue;
        if (mode == 5) { k.clip |= d->clip_plane_mode & (15u << (i * 4)); continue; }
        if (mode == 6 || mode == 7) {
            for (j = 0; j < 4; j++) cb.bm[i][j] = regf(d, 0x1B28 + i * 0x40 + j * 4);
            cb.ts[i][2] = regf(d, 0x1B38 + i * 0x40); cb.ts[i][3] = regf(d, 0x1B3C + i * 0x40); k.inputs = d->reg[0x1E78 / 4] & 0xFF0000;
        }
        if (mode >= 8) { static uint32_t said; if (!(said >> mode & 1)) { said |= 1u << mode; fprintf(stderr, "[GPU11] texture mode %u not supported\n", mode); } continue; }
        k.kill[i] = (d->reg[(0x1B0C + i * 0x40) / 4] >> 2) & 1;
        if (!t->valid || !t->width || !t->height) { srv[i] = s_whitesrv; sm[i] = s_linclamp; continue; }
        if (!t->cube) {
            a = rt_find(t->offset);
            if (a && a != r) rt_check(a);
            if (a && (texel_bytes(t->color) != a->bpp || d3d8_format_dxt_block_bytes(t->color))) a = NULL;
        }
        if (!fmt_swizzled(t->color) && !d3d8_format_dxt_block_bytes(t->color)) { cb.ts[i][0] = 1.f / t->width; cb.ts[i][1] = 1.f / t->height; }
        if (a) {
            cb.ts[i][0] *= (float)t->width / a->w; cb.ts[i][1] *= (float)t->height / a->h;
            if (a == r) {
                { uint32_t cw = a->hi_on ? s_ow : a->pw; if (a->ct && a->ctw != cw) { REL(a->csrv); REL(a->ct); } a->ctw = cw; }
                if (!a->ct) { a->ct = mktex(a->ctw, a->hi_on ? s_oh : a->ph, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE); if (a->ct) ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)a->ct, NULL, &a->csrv); a->dirty = 1; }
                if (a->ct && a->dirty) { ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)a->ct, (ID3D11Resource *)(a->hi_on ? a->hi : a->t)); a->dirty = 0; }
                srv[i] = a->csrv;
            } else srv[i] = a->hi_on ? a->hsrv : a->srv;
            a->used = s_frame;
            k.one[i] = t->color == 0x07 || t->color == 0x1E || t->color == 0x05 || t->color == 0x11 || t->color == 0x03 || t->color == 0x1C;
            sm[i] = samp(d, i, 0);
        } else {
            srv[i] = tex_get(t); k.kind[i] = (uint8_t)(t->cube != 0);
            if (!srv[i]) srv[i] = t->cube ? s_whitecube : s_whitesrv;
            sm[i] = samp(d, i, s_big ? 2 : tex_levels(t) > 1);
        }
    }
    if (!(ps = ps_get(&k))) return;

    if (vb > N_VB || ib > N_IB) return;
    hr = ID3D11DeviceContext_Map(C, (ID3D11Resource *)s_vb, 0, s_vpos + vb > N_VB ? (s_vpos = 0, D3D11_MAP_WRITE_DISCARD) : s_vpos ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m);
    if (FAILED(hr)) { static int n; if (n++ < 4) { say("vertex buffer", hr); if (hr == DXGI_ERROR_DEVICE_REMOVED) say("device removed", ID3D11Device_GetDeviceRemovedReason(D)); } return; }
    memcpy((uint8_t *)m.pData + s_vpos, d->v, vb);
    if (flat == 1 && s_wide > 1.001f && d->v[0].pos[2] < 1) {                                   /* text and display keep their shape */
        Nv2aVshOutput *o = (Nv2aVshOutput *)((uint8_t *)m.pData + s_vpos); for (i = 0; i < d->nv; i++) o[i].pos[0] = 320 + (d->v[i].pos[0] - 320) / s_wide;
    }
    ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)s_vb, 0);
    hr = ID3D11DeviceContext_Map(C, (ID3D11Resource *)s_ib, 0, s_ipos + ib > N_IB ? (s_ipos = 0, D3D11_MAP_WRITE_DISCARD) : s_ipos ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m);
    if (FAILED(hr)) return;
    memcpy((uint8_t *)m.pData + s_ipos, d->idx, ib); ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)s_ib, 0);

    vp[0] = 2.f / r->w; vp[1] = 2.f / r->h; vp[2] = 1.f / zmax(d); vp[3] = 0;
    {
        D3D11_BLEND_DESC b; D3D11_DEPTH_STENCIL_DESC s; D3D11_RASTERIZER_DESC q; int all;
        memset(&b, 0, sizeof b); memset(&s, 0, sizeof s); memset(&q, 0, sizeof q);
        b.RenderTarget[0].BlendEnable = d->rs.blend_enable != 0;
        b.RenderTarget[0].SrcBlend = bf(d->rs.blend_src, 0); b.RenderTarget[0].DestBlend = bf(d->rs.blend_dst, 0); b.RenderTarget[0].SrcBlendAlpha = bf(d->rs.blend_src, 1); b.RenderTarget[0].DestBlendAlpha = bf(d->rs.blend_dst, 1);
        b.RenderTarget[0].BlendOp = b.RenderTarget[0].BlendOpAlpha = bo(d->rs.blend_eq); b.RenderTarget[0].RenderTargetWriteMask = wmask(d->rs.color_mask);
        unpack(d->rs.blend_color, bcol);
        if (d->rs.blend_src == 0x8003 || d->rs.blend_dst == 0x8003 || d->rs.blend_src == 0x8004 || d->rs.blend_dst == 0x8004) bcol[0] = bcol[1] = bcol[2] = bcol[3];
        if (mv) { b.IndependentBlendEnable = TRUE; b.RenderTarget[1] = b.RenderTarget[0]; b.RenderTarget[1].BlendEnable = FALSE; b.RenderTarget[1].RenderTargetWriteMask = b.RenderTarget[0].RenderTargetWriteMask ? 3 : 0; }
        ID3D11DeviceContext_OMSetBlendState(C, get_blend(&b), bcol, 0xFFFFFFFFu);
        s.DepthEnable = z && (d->rs.depth_test_enable != 0);       /* depth writes need the test on, as on the Xbox */
        s.DepthFunc = cf(d->rs.depth_func); s.DepthWriteMask = d->rs.depth_write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        s.StencilEnable = z && d->rs.stencil_enable; s.StencilReadMask = (UINT8)d->rs.stencil_func_mask; s.StencilWriteMask = (UINT8)d->rs.stencil_write_mask;
        s.FrontFace.StencilFailOp = so(d->rs.stencil_fail); s.FrontFace.StencilDepthFailOp = so(d->rs.stencil_zfail); s.FrontFace.StencilPassOp = so(d->rs.stencil_zpass); s.FrontFace.StencilFunc = cf(d->rs.stencil_func); s.BackFace = s.FrontFace;
        ID3D11DeviceContext_OMSetDepthStencilState(C, get_depth(&s), d->rs.stencil_ref & 255);
        all = d->rs.cull_enable && d->rs.cull_face == 0x408; if (all) return;
        q.FillMode = D3D11_FILL_SOLID; q.CullMode = !d->rs.cull_enable ? D3D11_CULL_NONE : d->rs.cull_face == 0x404 ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
        q.FrontCounterClockwise = d->rs.front_face != 0x900; q.ScissorEnable = TRUE; q.DepthClipEnable = ((d->reg[0x1D78 / 4] >> 4) & 1) == 0;
        if (d->reg[0x0338 / 4]) { q.SlopeScaledDepthBias = regf(d, 0x0384); vp[3] = regf(d, 0x0388) / zmax(d); }
        ID3D11DeviceContext_RSSetState(C, get_raster(&q));
    }
    memset(vcb, 0, sizeof vcb); memcpy(vcb, vp, 16); vcb[8] = r->sx; vcb[9] = r->sy;
    if (scene && s_aa != AA_SUPER) { vcb[4] = 2 * s_jx / r->pw; vcb[5] = -2 * s_jy / r->ph; }
    if (scene) cam_note(d);
    if (mv) found = d->nv <= 65536 * 2 && motion_find(d, s_qtmp);
    {   /* second stream: the points' last places, zeros when not known (one zero point for all then) */
        UINT st1 = found ? 16 : 0, o1; uint32_t n = found ? d->nv * 16 : 16; static const float zero[4]; D3D11_MAPPED_SUBRESOURCE m1; int fresh = s_qpos + n > N_VB / 8 || !s_qpos;
        if (fresh) s_qpos = 0;
        if (SUCCEEDED(ID3D11DeviceContext_Map(C, (ID3D11Resource *)s_qb, 0, fresh ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m1))) { memcpy((uint8_t *)m1.pData + s_qpos, found ? (const void *)s_qtmp : zero, n); ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)s_qb, 0); }
        o1 = s_qpos; s_qpos += n;
        qoff = o1; qst = st1;
    }
    put(s_cbv, vcb, sizeof vcb); put(s_cbp, &cb, sizeof cb);
    { ID3D11RenderTargetView *rt[2]; rt[0] = r->hi_on ? r->hrtv : r->rtv; rt[1] = s_mvr[0]; ID3D11DeviceContext_OMSetRenderTargets(C, mv ? 2 : 1, rt, z ? z->v : NULL); }
    if (r->hi_on) set_vp(s_ow, s_oh); else set_vp(r->pw, r->ph);
    scissor(r, d->clip_x, d->clip_y, d->clip_x + d->s.width, d->clip_y + d->s.height);
    ID3D11DeviceContext_IASetInputLayout(C, s_il); ID3D11DeviceContext_IASetPrimitiveTopology(C, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {   /* DrawIndexed adds the base vertex to both streams: take it off the second one */
        ID3D11Buffer *bf2[2]; UINT ss[2], oo[2]; bf2[0] = s_vb; bf2[1] = s_qb; ss[0] = stride; ss[1] = qst; oo[0] = off = s_vpos; oo[1] = qoff; ID3D11DeviceContext_IASetVertexBuffers(C, 0, 2, bf2, ss, oo); } ID3D11DeviceContext_IASetIndexBuffer(C, s_ib, DXGI_FORMAT_R32_UINT, 0);
    ID3D11DeviceContext_VSSetShader(C, s_vs, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(C, 0, 1, &s_cbv);
    ID3D11DeviceContext_PSSetShader(C, ps, NULL, 0); ID3D11DeviceContext_PSSetConstantBuffers(C, 0, 1, &s_cbp);
    ID3D11DeviceContext_PSSetShaderResources(C, 0, 4, srv); ID3D11DeviceContext_PSSetSamplers(C, 0, 4, sm);
    ID3D11DeviceContext_DrawIndexed(C, d->ni, s_ipos / 4, 0);
    ID3D11DeviceContext_PSSetShaderResources(C, 0, 4, nul); if (mv) ID3D11DeviceContext_OMSetRenderTargets(C, 0, NULL, NULL);
    s_vpos += vb; s_ipos += ib; r->dirty = 1; s_draws++; s_tris += d->ni / 3;
}

static void gpu_clear(const Nv2aRcDraw *d, uint32_t flags, uint32_t argb, uint32_t zst, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    Rt *r; Zb *z = NULL; float c[4], zv; UINT8 st; int whole;
    if (!init() || !(r = rt_get(d))) return;
    if (r->main && r->hi_on && (flags & 0xF0) == 0xF0 && !x0 && !y0 && x1 >= r->w && y1 >= r->h) r->hi_on = r->scene = 0;       /* starts over */
    if ((flags & 3) && d->rs.zeta_va) z = zb_get(d->rs.zeta_va, r);
    if (x1 > r->w) x1 = r->w; if (y1 > r->h) y1 = r->h; if (x0 >= x1 || y0 >= y1) return;
    unpack(argb, c); whole = !x0 && !y0 && x1 == r->w && y1 == r->h;
    if (((d->format >> 4) & 15) == 1) { zv = (zst & 0xFFFF) / 65535.f; st = 0; } else { zv = (zst >> 8) / 16777215.f; st = (UINT8)zst; }
    if (whole && ((flags & 0xF0) == 0xF0 || !(flags & 0xF0))) {
        if (flags & 0xF0) { ID3D11DeviceContext_ClearRenderTargetView(C, r->hi_on ? r->hrtv : r->rtv, c); r->dirty = 1; }
        if (z) ID3D11DeviceContext_ClearDepthStencilView(C, z->v, ((flags & 1) ? D3D11_CLEAR_DEPTH : 0) | ((flags & 2) ? D3D11_CLEAR_STENCIL : 0), zv, st);
        return;
    }
    {
        D3D11_BLEND_DESC b; D3D11_DEPTH_STENCIL_DESC s; float bb[8] = { 0, 0, 0, 0, 0, 0, 0, -1 }; bb[0] = zv;
        memset(&b, 0, sizeof b); memset(&s, 0, sizeof s);
        b.RenderTarget[0].SrcBlend = b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; b.RenderTarget[0].DestBlend = b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; b.RenderTarget[0].BlendOp = b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        b.RenderTarget[0].RenderTargetWriteMask = (UINT8)((flags >> 4) & 15);          /* R 0x10, G 0x20, B 0x40, A 0x80 */
        s.DepthEnable = (flags & 1) != 0; s.DepthFunc = D3D11_COMPARISON_ALWAYS; s.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; s.StencilEnable = (flags & 2) != 0; s.StencilReadMask = s.StencilWriteMask = 255;
        s.FrontFace.StencilFailOp = s.FrontFace.StencilDepthFailOp = s.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE; s.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS; s.BackFace = s.FrontFace;
        put(s_cbb, bb, 32); put(s_cbf, c, 16);
        ID3D11DeviceContext_OMSetRenderTargets(C, 1, r->hi_on ? &r->hrtv : &r->rtv, z ? z->v : NULL); if (r->hi_on) set_vp(s_ow, s_oh); else set_vp(r->pw, r->ph); scissor(r, x0, y0, x1, y1);
        ID3D11DeviceContext_IASetInputLayout(C, NULL); ID3D11DeviceContext_IASetPrimitiveTopology(C, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_VSSetShader(C, s_vsblit, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(C, 1, 1, &s_cbb);
        ID3D11DeviceContext_PSSetShader(C, s_psfill, NULL, 0); ID3D11DeviceContext_PSSetConstantBuffers(C, 2, 1, &s_cbf);
        ID3D11DeviceContext_RSSetState(C, s_rsnone); ID3D11DeviceContext_OMSetBlendState(C, get_blend(&b), NULL, 0xFFFFFFFFu); ID3D11DeviceContext_OMSetDepthStencilState(C, get_depth(&s), st);
        ID3D11DeviceContext_Draw(C, 4, 0); r->dirty = 1;
    }
}

/* a picture of the finished frame, at the Xbox's own size */
/* ---- video overlay (NV2A PVIDEO): the game plays its films through it ---- */
static CRITICAL_SECTION s_lock; static volatile int g_lotd_overlay_ready;
static struct { int on; uint32_t offset, size_in, point_out, size_out, format, w, h; ID3D11Texture2D *t; ID3D11ShaderResourceView *srv; uint32_t top, bot; int lit, black; } s_ov;
int lotd_film(void) { uint32_t w = s_ov.size_in & 0xFFFE, h = s_ov.size_in >> 16; return !s_ov.on || !h ? 0 : w * 10 < h * 16 ? 1 : 2; }      /* a film is playing: 1 = 4:3 (logos, trailer, attract), 2 = a story film */
static uint32_t *ov_reg(uint32_t a) { return (uint32_t *)((uint8_t *)xbox_GetMemoryOffset() + 0xFD000000u + a); }
static uint32_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint32_t)v; }

static void ov_upload(void)
{
    uint32_t w = s_ov.size_in & 0xFFFE, h = s_ov.size_in >> 16, pitch = s_ov.format & 0xFFFF, x, y; D3D11_MAPPED_SUBRESOURCE m;
    const uint8_t *src = (const uint8_t *)xbox_GetMemoryOffset() + 0x80000000u + (s_ov.offset & 0x03FFFFFF);
    if (!w || !h || w > 2048 || h > 2048 || pitch < w * 2 || (s_ov.offset & 0x03FFFFFF) + (uint64_t)pitch * h > 0x04000000) return;
    if (!s_ov.t || s_ov.w != w || s_ov.h != h) {
        D3D11_TEXTURE2D_DESC d = {0}; REL(s_ov.srv); REL(s_ov.t); d.Width = s_ov.w = w; d.Height = s_ov.h = h; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.Usage = D3D11_USAGE_DYNAMIC; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(ID3D11Device_CreateTexture2D(D, &d, NULL, &s_ov.t)) || FAILED(ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)s_ov.t, NULL, &s_ov.srv))) { REL(s_ov.t); return; }
        fprintf(stderr, "[GPU11] video overlay %ux%u, at %u,%u size %ux%u, format %08X\n", w, h, s_ov.point_out & 0xFFFF, s_ov.point_out >> 16, s_ov.size_out & 0xFFFF, s_ov.size_out >> 16, s_ov.format);
    }
    if (FAILED(ID3D11DeviceContext_Map(C, (ID3D11Resource *)s_ov.t, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    int bl = s_ov.black > 16 ? s_ov.black : 16, sc = 298 * 219 / (235 - bl);
    for (y = 0; y < h; y++) {
        const uint8_t *q = src + (size_t)y * pitch; uint32_t *o = (uint32_t *)((uint8_t *)m.pData + (size_t)y * m.RowPitch);
        for (x = 0; x < w; x += 2, q += 4) {         /* Y0 U Y1 V, BT.601 studio range */
            int u = q[1] - 128, v = q[3] - 128, r = 409 * v + 128, g = -100 * u - 208 * v + 128, b = 516 * u + 128, k;
            for (k = 0; k < 2; k++) { int l = sc * (q[k * 2] - bl); o[x + k] = clamp8((l + r) >> 8) | clamp8((l + g) >> 8) << 8 | clamp8((l + b) >> 8) << 16 | 0xFF000000u; }
        }
    }
    ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)s_ov.t, 0);
}

/* Films with bars of their own (the trailer: 640x336 inside 640x480, bars a slightly noisy dark grey, not even black). Finds the picture's
 * rows once they have stood still for a few frames; after that the picture can only grow, so a dark scene changes nothing. The colour of the
 * bars is what the film calls black. */
static int ov_row_plain(const uint8_t *q, uint32_t w, int c) { uint32_t x, n = 0; for (x = 0; x < w * 2; x += 2) { int d = q[x] - c; n += d > 8 || d < -8; } return n <= w / 160; }
static void ov_bars(void)
{
    uint32_t w = s_ov.size_in & 0xFFFE, h = s_ov.size_in >> 16, pitch = s_ov.format & 0xFFFF, a, b;
    const uint8_t *src = (const uint8_t *)xbox_GetMemoryOffset() + 0x80000000u + (s_ov.offset & 0x03FFFFFF);
    static uint32_t top, bot, la, lb; static int found, same, first; uint32_t x, y, sum = 0;
    if (!s_ov.bot) { top = 0; bot = h; s_ov.lit = 0; found = same = 0; first = 1; }           /* a new film */
    if (found >= 0 && w * 10 < h * 16 && h > 64 && src[4 * (size_t)pitch + w] <= 40) {
        int c = src[4 * (size_t)pitch + (w & ~1u)];             /* the outermost rows can be a different black (the trailer's last one is) */
        for (a = 4; a < h - 4 && ov_row_plain(src + (size_t)a * pitch, w, c); a++) ;
        for (b = h - 4; b > a && ov_row_plain(src + (size_t)(b - 1) * pitch, w, c); b--) ;
        if (first && a >= h - 4 && c > 16) s_ov.black = c;      /* it opens on its own black */
        first = 0;
        if (a < h - 4) {                                         /* a picture all of one colour says nothing */
            uint32_t t0 = top, b0 = bot;
            if (!found) {
                int ok = a >= h / 10 && b - a >= h * 6 / 10 && a + b + 10 > h && a + b < h + 10;      /* bars are equal and wide */
                same = ok && a <= la + 1 && la <= a + 1 && b <= lb + 1 && lb <= b + 1 ? same + 1 : 0; la = a; lb = b;
                if (same >= 4) { found = 1; top = a; bot = b; s_ov.black = c > 16 ? c : 16; }
            } else {
                if (a < top) top = a; if (b > bot) bot = b;
                if (top < h / 10 || h - bot < h / 10) { found = -1; top = 0; bot = h; s_ov.black = 16; }       /* they were no bars */
            }
            if (top != t0 || bot != b0) fprintf(stderr, "[GPU11] film picture in rows %u to %u of %u, black is %d\n", top, bot, h, s_ov.black);
        }
    }
    s_ov.top = top; s_ov.bot = bot;
    if (!s_ov.lit) {                                         /* does the picture reach the left and right edge? (logos on black do not) */
        for (y = top; y < bot; y += 4) for (x = 0; x < 8; x += 2) sum += src[(size_t)y * pitch + x] + src[(size_t)y * pitch + w * 2 - 8 + x];
        s_ov.lit = sum / (((bot - top + 3) / 4) * 8) > 26;
    }
}

/* small pictures of our own over the finished one: mouse pointer, a line of text */
static ID3D11ShaderResourceView *ov_make(const uint32_t *px, int w, int h)
{
    D3D11_TEXTURE2D_DESC d = {0}; D3D11_SUBRESOURCE_DATA in = {0}; ID3D11Texture2D *t = NULL; ID3D11ShaderResourceView *v = NULL;
    d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; in.pSysMem = px; in.SysMemPitch = w * 4;
    ID3D11Device_CreateTexture2D(D, &d, &in, &t); if (t) ID3D11Device_CreateShaderResourceView(D, (ID3D11Resource *)t, NULL, &v); REL(t); return v;
}
static void ov_draw(ID3D11ShaderResourceView *v, float x, float y, float w, float h)
{
    D3D11_VIEWPORT p = { 0, 0, 0, 0, 0, 1 }; D3D11_BLEND_DESC b; float cb[8] = { 0, 0, 1, 1, 0, 0, 0, 0 }; ID3D11ShaderResourceView *nul = NULL;
    if (!v) return;
    memset(&b, 0, sizeof b); b.RenderTarget[0].BlendEnable = TRUE; b.RenderTarget[0].SrcBlend = b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA; b.RenderTarget[0].DestBlend = b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOp = b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; b.RenderTarget[0].RenderTargetWriteMask = 7;
    p.TopLeftX = x; p.TopLeftY = y; p.Width = w; p.Height = h; ID3D11DeviceContext_RSSetViewports(C, 1, &p); put(s_cbb, cb, sizeof cb);
    ID3D11DeviceContext_IASetInputLayout(C, NULL); ID3D11DeviceContext_IASetPrimitiveTopology(C, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_VSSetShader(C, s_vsblit, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(C, 1, 1, &s_cbb); ID3D11DeviceContext_PSSetShader(C, s_psover, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(C, 0, 1, &v); ID3D11DeviceContext_PSSetSamplers(C, 0, 1, &s_linclamp); ID3D11DeviceContext_RSSetState(C, s_rsnone);
    ID3D11DeviceContext_OMSetBlendState(C, get_blend(&b), NULL, 0xFFFFFFFFu); ID3D11DeviceContext_OMSetDepthStencilState(C, NULL, 0); ID3D11DeviceContext_Draw(C, 4, 0); ID3D11DeviceContext_PSSetShaderResources(C, 0, 1, &nul);
}
/* the cursor of the game's own PC menus (Menu.MouseCursor on the disc, 32x32), drawn again with smooth edges: 160x160, one of its dots is 5 of ours, 1 dot of room around */
static int in_poly(const float (*P)[2], int n, float X, float Y, float *best)
{
    int i, j, c = 0;
    for (i = 0, j = n - 1; i < n; j = i++) {
        float ax = P[j][0], ay = P[j][1], bx = P[i][0], by = P[i][1], t = ((X - ax) * (bx - ax) + (Y - ay) * (by - ay)) / ((bx - ax) * (bx - ax) + (by - ay) * (by - ay)), dx, dy;
        if ((by > Y) != (ay > Y) && X < (ax - bx) * (Y - by) / (ay - by) + bx) c = !c;
        t = t < 0 ? 0 : t > 1 ? 1 : t; dx = X - ax - t * (bx - ax); dy = Y - ay - t * (by - ay); if (dx * dx + dy * dy < *best) *best = dx * dx + dy * dy;
    }
    return c;
}
static ID3D11ShaderResourceView *pointer_make(void)
{
    static uint32_t px[160 * 160]; int x, y, sx, sy;
    static const float left[4][2] = { {0,0}, {4.2f,4.2f}, {4.2f,9.6f}, {0,13.4f} }, right[3][2] = { {4.2f,4.2f}, {9.6f,9.6f}, {4.2f,9.6f} }, tail[4][2] = { {4.0f,10.6f}, {5.9f,10.1f}, {9.2f,16.7f}, {7.2f,17.3f} };
    for (y = 0; y < 160; y++) for (x = 0; x < 160; x++) {
        int n = 0, r = 0, g = 0, b = 0;
        for (sy = 0; sy < 4; sy++) for (sx = 0; sx < 4; sx++) {
            float X = (x + sx / 4.f + .125f) / 5 - 1, Y = (y + sy / 4.f + .125f) / 5 - 1, best = 1e9f; int l = in_poly(left, 4, X, Y, &best), q = in_poly(right, 3, X, Y, &best), t = in_poly(tail, 4, X, Y, &best);
            if (!l && !q && !t) { if (best > 0.42f) continue; n++; r += 18; g += 24; b += 16; continue; }        /* thin dark rim: readable on white too */
            n++; if (q) r += 190, g += 222, b += 192; else if (l && X < 0.9f) r += 150, g += 158, b += 150; else r += 250, g += 255, b += 248;
        }
        px[y * 160 + x] = n ? RGBA(r / n, g / n, b / n, n * 255 / 16) : 0;
    }
    return ov_make(px, 160, 160);
}
static ID3D11ShaderResourceView *text_make(const char *s)   /* 1024x96, white on a dark strip */
{
    BITMAPINFO bi; void *bits = NULL; HDC dc = CreateCompatibleDC(NULL); HBITMAP bm; HFONT f; RECT r = { 0, 0, 1024, 96 }; ID3D11ShaderResourceView *v = NULL; int i;
    memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = 1024; bi.bmiHeader.biHeight = -96; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    if ((bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0)) && bits) {
        SelectObject(dc, bm); f = CreateFontA(-52, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI"); SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, 0xFFFFFF); DrawTextA(dc, s, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE); GdiFlush();
        for (i = 0; i < 1024 * 96; i++) { uint32_t *p = (uint32_t *)bits + i, a = *p & 255; *p = RGBA(a, a, a, 150 + a * 105 / 255); }
        v = ov_make(bits, 1024, 96); DeleteDC(dc); dc = NULL; DeleteObject(bm); DeleteObject(f);
    }
    if (dc) DeleteDC(dc); return v;
}
static ID3D11ShaderResourceView *s_ptr;
#include "lotd_vmenu.inl"
static void ov_all(const D3D11_VIEWPORT *p)
{
    float x, y, k = p->Height / 2160; extern int lotd_pointer(float *x, float *y);
    if (!s_ptr) s_ptr = pointer_make();
    if (!s_ov.on && !s_vopen && lotd_pointer(&x, &y)) ov_draw(s_ptr, p->TopLeftX + p->Width * (0.5f + (x - 320) / 640 / s_wide) - 4.5f * k, p->TopLeftY + p->Height * y / 480 - 4.5f * k, 144 * k, 144 * k);
    v_show(p, s_ptr);
}

void lotd_quit(void) { PostMessageA(s_hwnd, WM_CLOSE, 0, 0); }
double lotd_view_fov(double half, float w, float h)            /* the F9 menu's field of view; half the angle, in radians */
{
    float b = lotd_base_fov() * 0.0087266f; double r; if (!s_v[V_FOV] || h < 400 || fabsf(w / h - 4.f / 3) >= 0.01f) return half;
    r = atan(tan(half) * tan(b + s_v[V_FOV] * 0.0087266f) / tan(b)); return r > 1.4 ? 1.4 : r;
}
/* the last shown picture into the bound target; p: where 640x480 goes */
static void compose(const D3D11_VIEWPORT *p)
{
    s_fin = 1;
    ID3D11DeviceContext_RSSetViewports(C, 1, p);
    if (s_last.r && s_last.r->t && s_last.r->va == s_last.va) blit(s_last.r->hi_on ? s_last.r->hsrv : s_last.r->srv, s_last.u, s_last.v, s_last.du, s_last.dv);
    if (s_ov.on && s_ov.srv) {
        D3D11_VIEWPORT o = *p; float sw = s_last.w ? (float)s_last.w : 640.f, sh = s_last.h ? (float)s_last.h : 480.f;
        o.TopLeftX += p->Width * (1 - 1 / s_wide) / 2 + p->Width / s_wide * (s_ov.point_out & 0xFFFF) / sw; o.TopLeftY += p->Height * (s_ov.point_out >> 16) / sh;
        o.Width = p->Width / s_wide * (s_ov.size_out & 0xFFFF) / sw; o.Height = p->Height * (s_ov.size_out >> 16) / sh;
        float ph = (float)(s_ov.bot - s_ov.top), want = p->Width / p->Height, du = 1, dv = 1;
        float shape = ph > 0 && s_ov.size_out >> 16 ? (float)(s_ov.size_out & 0xFFFF) / ((s_ov.size_out >> 16) * ph / s_ov.h) : 1;
        if (s_wide > 1.001f && ph > 0 && (shape > 1.6f || (s_ov.lit && shape > 1.2f))) {      /* the film's own picture over the whole screen */
            if (shape > want) du = want / shape; else dv = shape / want;
            ID3D11DeviceContext_RSSetViewports(C, 1, p);
            blit(s_ov.srv, (1 - du) / 2, (s_ov.top + ph * (1 - dv) * (shape > 1.6f ? 0.5f : 0.7f) + 1) / s_ov.h, du, (ph * dv - 2) / s_ov.h);     /* 4:3: writing sits low, so more is cut above */
        } else { ID3D11DeviceContext_RSSetViewports(C, 1, &o); blit(s_ov.srv, 0, 0, 1, 1); }
    }
    s_fin = 0; ov_all(p);
}

static ID3D11Texture2D *s_outpic;          /* tests: save this very picture instead of drawing one */
static void shot(uint32_t w, uint32_t h)
{
    static int n; ID3D11Texture2D *t, *st = NULL; ID3D11RenderTargetView *rv = NULL; D3D11_TEXTURE2D_DESC d; D3D11_MAPPED_SUBRESOURCE m; D3D11_RECT sc = { 0, 0, 0, 0 }; char p[MAX_PATH]; FILE *f; uint32_t y, x;
    const char *dir = getenv("LOTD_SHOT_DIR"); if (!dir || !(t = mktex(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET))) return;
    ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)t, NULL, &rv); ID3D11DeviceContext_OMSetRenderTargets(C, 1, &rv, NULL); sc.right = w; sc.bottom = h; ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc);
    if (s_outpic) ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)t, (ID3D11Resource *)s_outpic); else
    { static const float black[4] = { 0, 0, 0, 1 }; D3D11_VIEWPORT p = { 0, 0, 0, 0, 0, 1 }; p.Width = (float)w; p.Height = (float)h; ID3D11DeviceContext_ClearRenderTargetView(C, rv, black); compose(&p); }
    ID3D11Texture2D_GetDesc(t, &d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Device_CreateTexture2D(D, &d, NULL, &st);
    ID3D11DeviceContext_CopyResource(C, (ID3D11Resource *)st, (ID3D11Resource *)t);
    do snprintf(p, sizeof p, "%s\\shot_%04d.bmp", dir, n++); while (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES);  /* go on after a restart */
    if (SUCCEEDED(ID3D11DeviceContext_Map(C, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) {
        if ((f = fopen(p, "wb"))) {
            BITMAPFILEHEADER fh = {0}; BITMAPINFOHEADER ih = {0}; uint32_t rb = (w * 3 + 3) & ~3u; uint8_t *row = calloc(1, rb);
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + rb * h; ih.biSize = sizeof ih; ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24;
            fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
            for (y = h; y-- > 0; ) { const uint8_t *s = (const uint8_t *)m.pData + (size_t)y * m.RowPitch; for (x = 0; x < w; x++) { row[x * 3] = s[x * 4 + 2]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4]; } fwrite(row, 1, rb, f); }
            fclose(f); free(row);
        }
        ID3D11DeviceContext_Unmap(C, (ID3D11Resource *)st, 0);
    }
    REL(st); REL(rv); REL(t);
}

/* Frame rate: as many pictures a second as the monitor shows, unless LOTD_FPS says otherwise (0: no limit).
 * The game itself has no limit; its steps follow the clock, so it runs at the right speed at any rate. */
#define FPS_SOUND 160          /* above this the game's sound goes wrong (open fault): the automatic limit stays below it */
static int s_vsync;
static void pace_setup(void)
{
    const char *e = getenv("LOTD_FPS"), *v = getenv("LOTD_VSYNC"); DEVMODEA m; MONITORINFOEXA mi; int hz = 60;
    memset(&m, 0, sizeof m); m.dmSize = sizeof m; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
    if (GetMonitorInfoA(MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTOPRIMARY), (MONITORINFO *)&mi) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &m) && m.dmDisplayFrequency > 1) hz = (int)m.dmDisplayFrequency;
    s_vhz = hz; s_vdirty = 1; s_cap = e && *e && !s_limit_set ? atoi(e) : k_fps[s_v[V_LIMIT]] ? k_fps[s_v[V_LIMIT]] : hz > FPS_SOUND ? FPS_SOUND : hz; if (s_cap < 0) s_cap = 0;
    s_vsync = s_v[V_SYNC] && !(v && *v == '0') && !getenv("LOTD_HIDE") && s_cap == hz;      /* wait for the monitor itself when the target is its own rate */
    fprintf(stderr, "[GPU11] monitor %d Hz, limit %d fps%s\n", hz, s_cap, s_vsync ? ", in step with the monitor" : "");
    if (s_vsync) s_cap += s_cap / 32 + 1;                                     /* the monitor decides, this is only the safety net */
}
static void pace(void)
{
    static LARGE_INTEGER f, due; static HANDLE t; LARGE_INTEGER n; LONGLONG step, left;
    if (s_cap < 0) { if (!s_hwnd) return; pace_setup(); }
    if (!s_cap) return;
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); t = CreateWaitableTimerExW(NULL, NULL, 2 /* high resolution */, TIMER_ALL_ACCESS); }
    step = f.QuadPart / s_cap; QueryPerformanceCounter(&n);
    if (n.QuadPart - due.QuadPart > step) { due = n; return; }               /* late: start afresh, do not rush after it */
    due.QuadPart += step; left = (due.QuadPart - n.QuadPart) * 10000000 / f.QuadPart - 6000;
    if (left > 0 && t) { LARGE_INTEGER w; w.QuadPart = -left; if (SetWaitableTimer(t, &w, 0, NULL, NULL, FALSE)) WaitForSingleObject(t, 100); }
    do { YieldProcessor(); QueryPerformanceCounter(&n); } while (n.QuadPart < due.QuadPart);
}

static void show(void)
{
    static int shot_ms = -1; static ULONGLONG next; ULONGLONG now = GetTickCount64(); HRESULT hr;
    if (s_swap) {
        if (InterlockedExchange(&s_resized, 0) || !s_bb) {
            RECT rc; ID3D11Texture2D *b = NULL; GetClientRect(s_hwnd, &rc); REL(s_bb); ID3D11DeviceContext_OMSetRenderTargets(C, 0, NULL, NULL); ID3D11DeviceContext_ClearState(C); ID3D11DeviceContext_Flush(C);
            if (rc.right > 0 && rc.bottom > 0) { hr = IDXGISwapChain1_ResizeBuffers(s_swap, 0, rc.right, rc.bottom, DXGI_FORMAT_UNKNOWN, s_tear); if (FAILED(hr)) say("resize", hr); }
            IDXGISwapChain1_GetBuffer(s_swap, 0, &IID_ID3D11Texture2D, (void **)&b);
            if (b) { D3D11_TEXTURE2D_DESC d; ID3D11Texture2D_GetDesc(b, &d); s_bbw = d.Width; s_bbh = d.Height;
                fprintf(stderr, "[GPU11] output to the monitor: %dx%d%s\n", s_bbw, s_bbh, s_bbw == s_ow && s_bbh == s_oh ? ", dot for dot" : ""); fflush(stderr); ID3D11Device_CreateRenderTargetView(D, (ID3D11Resource *)b, NULL, &s_bb); REL(b); }
        }
        if (s_bb) {
            static const float black[4] = { 0, 0, 0, 1 }; D3D11_VIEWPORT p = { 0, 0, 0, 0, 0, 1 }; D3D11_RECT sc = { 0, 0, 0, 0 };
            p.Width = (float)s_bbw; p.Height = p.Width * 3 / 4 / s_wide; if (p.Height > s_bbh || fabsf(p.Height - s_bbh) < 2) { p.Height = (float)s_bbh; p.Width = p.Height * 4 / 3 * s_wide; if (p.Width > s_bbw || fabsf(p.Width - s_bbw) < 2) p.Width = (float)s_bbw; }
            p.TopLeftX = floorf((s_bbw - p.Width) / 2); p.TopLeftY = floorf((s_bbh - p.Height) / 2); sc.right = s_bbw; sc.bottom = s_bbh;
            ID3D11DeviceContext_OMSetRenderTargets(C, 1, &s_bb, NULL); ID3D11DeviceContext_ClearRenderTargetView(C, s_bb, black); ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc);
            compose(&p);
            /* Overlays (Afterburner, RivaTuner and others) draw into this picture next and take over the drawing area they find: the whole screen,
             * not the little square of the mouse pointer. */
            { D3D11_VIEWPORT all = { 0, 0, 0, 0, 0, 1 }; all.Width = (float)s_bbw; all.Height = (float)s_bbh; ID3D11DeviceContext_OMSetRenderTargets(C, 1, &s_bb, NULL); ID3D11DeviceContext_RSSetViewports(C, 1, &all); ID3D11DeviceContext_RSSetScissorRects(C, 1, &sc); }
            { static const char *z; static int on = -1; if (on < 0) { z = getenv("LOTD_SHOT_OUT"); on = z != NULL; }      /* tests: what really goes to the monitor */
              if (on && GetFileAttributesA(z) != INVALID_FILE_ATTRIBUTES) { DeleteFileA(z); s_outpic = NULL; IDXGISwapChain1_GetBuffer(s_swap, 0, &IID_ID3D11Texture2D, (void **)&s_outpic); if (s_outpic) shot((uint32_t)s_bbw, (uint32_t)s_bbh); REL(s_outpic);
                  ID3D11DeviceContext_OMSetRenderTargets(C, 1, &s_bb, NULL); } }
            { static int said = -2; if (said == -2) said = getenv("LOTD_SHOT_OUT") ? 0 : -1; if (said >= 0) { D3D11_VIEWPORT q; UINT one = 1; int now_; ID3D11DeviceContext_RSGetViewports(C, &one, &q); now_ = (int)(q.TopLeftX * 7 + q.TopLeftY * 13 + q.Width + q.Height); if (now_ != said) { said = now_; fprintf(stderr, "[GPU11] area an overlay finds: %.0f,%.0f %.0fx%.0f\n", q.TopLeftX, q.TopLeftY, q.Width, q.Height); fflush(stderr); } } }
            hr = IDXGISwapChain1_Present(s_swap, s_vsync, !s_vsync && s_tear && !s_v[V_SYNC] ? DXGI_PRESENT_ALLOW_TEARING : 0); if (FAILED(hr)) { static int n; if (n++ < 4) { say("present", hr); say("reason", ID3D11Device_GetDeviceRemovedReason(D)); } }
        }
    }
    if (shot_ms < 0) { const char *e = getenv("LOTD_SHOT_MS"); shot_ms = e ? atoi(e) : 0; }
    if (shot_ms > 0 && now >= next) { next = now + shot_ms; { const char *z = getenv("LOTD_SHOT_BIG"); if (z && GetFileAttributesA(z) != INVALID_FILE_ATTRIBUTES) { DeleteFileA(z); shot(s_ow, s_oh); } else shot((uint32_t)(480 * 4 / 3 * s_wide + 0.5f) & ~3u, 480); } }
}

/* Stands in for the overlay's half of the chip: takes over each new video
 * picture and answers the stop request the game waits for. */
static DWORD WINAPI overlay_thread(LPVOID unused)
{
    (void)unused;
    for (;; Sleep(2)) {
        uint32_t v[5]; if (!xbox_GetMemoryOffset() || !g_lotd_overlay_ready) continue;
        if (*ov_reg(0x8704) & 1) {
            EnterCriticalSection(&s_lock); s_ov.on = 0; s_ov.offset = 0; s_ov.bot = 0; s_ov.black = 0; LeaveCriticalSection(&s_lock);
            *ov_reg(0x8704) = 0; MemoryBarrier(); *ov_reg(0x8700) = 0; continue;
        }
        if (!(*ov_reg(0x8700) & 1)) continue;
        v[0] = *ov_reg(0x8920); v[1] = *ov_reg(0x8928); v[2] = *ov_reg(0x8948); v[3] = *ov_reg(0x8950); v[4] = *ov_reg(0x8958);
        if (s_ov.on && !memcmp(v, &s_ov.offset, sizeof v)) continue;
        if (*ov_reg(0x8704) & 1) continue;
        EnterCriticalSection(&s_lock);
        if (init()) { memcpy(&s_ov.offset, v, sizeof v); s_ov.on = 1; ov_upload(); if (s_ov.srv) ov_bars(); show(); }
        LeaveCriticalSection(&s_lock);
    }
}

static void gpu_flip(uint32_t va, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    static ULONGLONG t0; static uint32_t f0; ULONGLONG now = GetTickCount64(); Rt *r;
    if (!init()) return;
    r = rt_find(va);
    if (r && w && h) {
        rt_check(r); if (r->main && r->scene && r->fr == s_frame) scene_end(r);
        s_last.r = r; s_last.va = va; s_last.u = (float)x / r->w; s_last.v = (float)y / r->h; s_last.du = (float)w / r->w; s_last.dv = (float)h / r->h; s_last.w = w; s_last.h = h;
        show();
    }
    s_frame++; if (InterlockedExchange(&s_winchg, 0)) s_vdirty = 1, s_vsave = 1; v_update(); if (s_aa_next >= 0) aa_switch();
    { static int every = -1; static ULONGLONG due; if (every < 0) { const char *e = getenv("LOTD_DRAW_LOG"); every = e ? atoi(e) * 1000 : 0; } if (every) { ULONGLONG n = GetTickCount64(); s_logging = n >= due; if (s_logging) due = n + every; } }
    if (!(s_frame & 255)) tex_sweep();
    if (now - t0 >= 5000) {
        if (t0 && getenv("LOTD_GPU_STATS")) { uint32_t n = s_frame - f0; if (!n) n = 1; fprintf(stderr, "[GPU11] %.1f fps, per frame: %u draws, %u triangles; %d shaders (+%u), %d textures (+%u); sharper %u, plain %u; motion known %u, camera only %u\n", n * 1000.0 / (now - t0), s_draws / n, s_tris / n, s_nps, s_newsh, s_ntex, s_newtex, s_pakhit, s_pakmiss, s_nmatch / n, s_nmiss / n); fflush(stderr); } s_nmatch = s_nmiss = 0;
        t0 = now; f0 = s_frame; s_draws = s_tris = s_newtex = s_newsh = 0;
    }
}

static void l_draw(const Nv2aRcDraw *d) { EnterCriticalSection(&s_lock); gpu_draw(d); LeaveCriticalSection(&s_lock); }
static void l_clear(const Nv2aRcDraw *d, uint32_t f, uint32_t c, uint32_t z, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) { EnterCriticalSection(&s_lock); gpu_clear(d, f, c, z, x0, y0, x1, y1); LeaveCriticalSection(&s_lock); }
static void l_flip(uint32_t va, uint32_t x, uint32_t y, uint32_t w, uint32_t h) { EnterCriticalSection(&s_lock); gpu_flip(va, x, y, w, h); LeaveCriticalSection(&s_lock); pace(); }

/* call once guest memory is mapped */
void lotd_gpu_start(void) { g_lotd_overlay_ready = 1; }

void lotd_gpu_register(void)
{
    static const Nv2aRcBackend b = { l_draw, l_clear, l_flip }; const char *e = getenv("LOTD_GPU");
    InitializeCriticalSection(&s_lock);
    if (!(e && e[0] == '0')) { nv2a_rc_backend_register(&b); CreateThread(NULL, 0, overlay_thread, NULL, 0, NULL); }
}
