/*
 * NVIDIA DLSS / DLAA through NGX, Direct3D 11. The kit on this PC holds the
 * library but no headers, so the few functions used are declared here.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#pragma comment(lib, "nvsdk_ngx_d.lib")
#pragma comment(lib, "advapi32.lib")
/* Built on its own as lotd_dlss.dll (lotd_dlss_load.c in the game finds it); without the file there simply is no DLSS. */
#include <stdarg.h>
static void (*s_say)(const char *);
static void say(const char *f, ...) { char b[400]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); if (s_say) s_say(b); }
__declspec(dllexport) void lotd_dlss_log(void (*f)(const char *)) { s_say = f; }
typedef struct NgxPar NgxPar; typedef struct { unsigned id; } NgxHandle;
typedef struct { const wchar_t *const *path; unsigned n; } NgxPaths;
typedef struct { NgxPaths paths; void *internal; struct { void *cb; int level; unsigned char off; } log; } NgxInfo;
int __cdecl NVSDK_NGX_D3D11_Init_with_ProjectID(const char *project, int engine, const char *ver, const wchar_t *data, ID3D11Device *d, const NgxInfo *info, int sdk);
int __cdecl NVSDK_NGX_D3D11_GetCapabilityParameters(NgxPar **p);
int __cdecl NVSDK_NGX_D3D11_AllocateParameters(NgxPar **p);
int __cdecl NVSDK_NGX_D3D11_CreateFeature(ID3D11DeviceContext *c, int feature, NgxPar *p, NgxHandle **h);
int __cdecl NVSDK_NGX_D3D11_EvaluateFeature_C(ID3D11DeviceContext *c, const NgxHandle *h, const NgxPar *p, void *cb);
int __cdecl NVSDK_NGX_D3D11_ReleaseFeature(NgxHandle *h);
void __cdecl NVSDK_NGX_Parameter_SetUI(NgxPar *p, const char *n, unsigned v);
void __cdecl NVSDK_NGX_Parameter_SetI(NgxPar *p, const char *n, int v);
void __cdecl NVSDK_NGX_Parameter_SetF(NgxPar *p, const char *n, float v);
void __cdecl NVSDK_NGX_Parameter_SetD3d11Resource(NgxPar *p, const char *n, ID3D11Resource *v);
int __cdecl NVSDK_NGX_Parameter_GetI(NgxPar *p, const char *n, int *v);
static NgxPar *s_cap, *s_par; static NgxHandle *s_h; static unsigned s_w, s_hh, s_ow, s_oh;

/* 1: this PC can do it */
__declspec(dllexport) int lotd_dlss_init(ID3D11Device *d)
{
    static int st = -1; static wchar_t dir[MAX_PATH]; static const wchar_t *list[1]; NgxInfo in; wchar_t *e; int r, ok = 0;
    if (st >= 0) return st;
    st = 0; memset(&in, 0, sizeof in); GetModuleFileNameW(NULL, dir, MAX_PATH); if ((e = wcsrchr(dir, L'\\'))) *e = 0; list[0] = dir; in.paths.path = list; in.paths.n = 1;
    r = NVSDK_NGX_D3D11_Init_with_ProjectID("6f1c2b7e-35a4-4d0c-9a7e-51d2c8b04a11", 0, "1.0", dir, d, &in, 0x15);
    if (r != 1) { say("[DLSS] not available on this PC (0x%08X)\n", r); return 0; }
    if (NVSDK_NGX_D3D11_GetCapabilityParameters(&s_cap) != 1 || !s_cap || (NVSDK_NGX_Parameter_GetI(s_cap, "SuperSampling.Available", &ok), !ok)) { say("[DLSS] this graphics card or driver does not offer it\n"); return 0; }
    if (NVSDK_NGX_D3D11_AllocateParameters(&s_par) != 1 || !s_par) s_par = s_cap;
    say("[DLSS] ready\n");
    return st = 1;
}

__declspec(dllexport) void lotd_dlss_drop(void) { if (s_h) { NVSDK_NGX_D3D11_ReleaseFeature(s_h); s_h = NULL; } }

__declspec(dllexport) int lotd_dlss_run(ID3D11DeviceContext *c, ID3D11Texture2D *color, ID3D11Texture2D *depth, ID3D11Texture2D *mv, ID3D11Texture2D *out,
                  unsigned w, unsigned h, unsigned ow, unsigned oh, float jx, float jy, int reset, float ms)
{
    int r;
    if (s_h && (w != s_w || h != s_hh || ow != s_ow || oh != s_oh)) lotd_dlss_drop();
    if (!s_h) {
        static const char *const pr[] = { "DLSS.Hint.Render.Preset.DLAA", "DLSS.Hint.Render.Preset.Quality", "DLSS.Hint.Render.Preset.Balanced", "DLSS.Hint.Render.Preset.Performance" }; const char *e = getenv("LOTD_DLSS_MODEL"); int i, m = e && *e ? toupper(*e) - 'A' + 1 : 11;
        s_w = w; s_hh = h; s_ow = ow; s_oh = oh;
        NVSDK_NGX_Parameter_SetUI(s_par, "CreationNodeMask", 1); NVSDK_NGX_Parameter_SetUI(s_par, "VisibilityNodeMask", 1);
        NVSDK_NGX_Parameter_SetUI(s_par, "Width", w); NVSDK_NGX_Parameter_SetUI(s_par, "Height", h); NVSDK_NGX_Parameter_SetUI(s_par, "OutWidth", ow); NVSDK_NGX_Parameter_SetUI(s_par, "OutHeight", oh);
        NVSDK_NGX_Parameter_SetI(s_par, "PerfQualityValue", w == ow ? 5 : w * 100 < ow * 54 ? 0 : w * 100 < ow * 62 ? 1 : 2); NVSDK_NGX_Parameter_SetI(s_par, "DLSS.Feature.Create.Flags", 1 << 1);   /* motion at drawing size */
        NVSDK_NGX_Parameter_SetI(s_par, "DLSS.Enable.Output.Subrects", 0);
        for (i = 0; i < 4; i++) NVSDK_NGX_Parameter_SetUI(s_par, pr[i], (unsigned)m);
        r = NVSDK_NGX_D3D11_CreateFeature(c, 1, s_par, &s_h);
        say("[DLSS] %ux%u -> %ux%u, model %c: %s (0x%08X)\n", w, h, ow, oh, 'A' + m - 1, r == 1 ? "on" : "failed", r);
        if (r != 1) { s_h = NULL; return 0; }
        reset = 1;
    }
    NVSDK_NGX_Parameter_SetD3d11Resource(s_par, "Color", (ID3D11Resource *)color); NVSDK_NGX_Parameter_SetD3d11Resource(s_par, "Depth", (ID3D11Resource *)depth);
    NVSDK_NGX_Parameter_SetD3d11Resource(s_par, "MotionVectors", (ID3D11Resource *)mv); NVSDK_NGX_Parameter_SetD3d11Resource(s_par, "Output", (ID3D11Resource *)out);
    NVSDK_NGX_Parameter_SetF(s_par, "Jitter.Offset.X", jx); NVSDK_NGX_Parameter_SetF(s_par, "Jitter.Offset.Y", jy); NVSDK_NGX_Parameter_SetF(s_par, "MV.Scale.X", 1); NVSDK_NGX_Parameter_SetF(s_par, "MV.Scale.Y", 1);
    NVSDK_NGX_Parameter_SetI(s_par, "Reset", reset); NVSDK_NGX_Parameter_SetF(s_par, "Sharpness", 0); NVSDK_NGX_Parameter_SetF(s_par, "FrameTimeDeltaInMsec", ms);
    NVSDK_NGX_Parameter_SetUI(s_par, "DLSS.Render.Subrect.Dimensions.Width", w); NVSDK_NGX_Parameter_SetUI(s_par, "DLSS.Render.Subrect.Dimensions.Height", h);
    r = NVSDK_NGX_D3D11_EvaluateFeature_C(c, s_h, s_par, NULL);
    if (r != 1) { static int n; if (n++ < 4) say("[DLSS] evaluate failed (0x%08X)\n", r); return 0; }
    return 1;
}
