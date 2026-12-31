/* The DLSS part lives in lotd_dlss.dll beside the exe. Missing: the game runs without it (supersampling instead). */
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
typedef int (*FnInit)(ID3D11Device *); typedef void (*FnDrop)(void); typedef void (*FnLog)(void (*)(const char *));
typedef int (*FnRun)(ID3D11DeviceContext *, ID3D11Texture2D *, ID3D11Texture2D *, ID3D11Texture2D *, ID3D11Texture2D *, unsigned, unsigned, unsigned, unsigned, float, float, int, float);
static FnInit p_init; static FnDrop p_drop; static FnRun p_run;
static void out(const char *t) { fputs(t, stderr); fflush(stderr); }
int lotd_dlss_init(ID3D11Device *d)
{
    static int st = -1; wchar_t f[MAX_PATH + 16], *e; HMODULE m; FnLog l; if (st >= 0) return st; st = 0;
    GetModuleFileNameW(NULL, f, MAX_PATH); if (!(e = wcsrchr(f, L'\\'))) return 0; wcscpy(e + 1, L"lotd_dlss.dll");
    if (!(m = LoadLibraryW(f))) { out("[DLSS] no lotd_dlss.dll, going on without\n"); return 0; }
    p_init = (FnInit)(void *)GetProcAddress(m, "lotd_dlss_init"); p_drop = (FnDrop)(void *)GetProcAddress(m, "lotd_dlss_drop"); p_run = (FnRun)(void *)GetProcAddress(m, "lotd_dlss_run"); l = (FnLog)(void *)GetProcAddress(m, "lotd_dlss_log");
    if (l) l(out); return st = p_init && p_drop && p_run ? p_init(d) : 0;
}
void lotd_dlss_drop(void) { if (p_drop) p_drop(); }
int lotd_dlss_run(ID3D11DeviceContext *c, ID3D11Texture2D *color, ID3D11Texture2D *depth, ID3D11Texture2D *mv, ID3D11Texture2D *o, unsigned w, unsigned h, unsigned ow, unsigned oh, float jx, float jy, int reset, float ms)
{ return p_run ? p_run(c, color, depth, mv, o, w, h, ow, oh, jx, jy, reset, ms) : 0; }
