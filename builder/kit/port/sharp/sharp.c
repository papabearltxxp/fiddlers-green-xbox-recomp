/* sharp.exe game.umd tex.lst net.bin net.hlsl out.pak [-warp] [-only n,n,...] [-tile n]
 * Makes every texture of the disc four times as large with Real-ESRGAN x4plus (Xintao Wang and others, BSD 3-clause) on the graphics card
 * and writes textures.pak (BC7, all mip levels). Prints "P done total" lines. A stopped run continues where it was. */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <io.h>

static void die(const char *w, HRESULT h) { printf("E %s (%08lX)\n", w, (unsigned long)h); fflush(stdout); ExitProcess(2); }
static void *mem(size_t n) { void *p = _aligned_malloc(n ? n : 1, 64); if (!p) die("not enough memory", 0); return p; }
static void *slurp(const char *fn, size_t *n)
{
    FILE *f = fopen(fn, "rb"); char *p; long long z; if (!f) die(fn, 1);
    _fseeki64(f, 0, SEEK_END); z = _ftelli64(f); _fseeki64(f, 0, SEEK_SET); p = mem(z + 1); if (fread(p, 1, z, f) != (size_t)z) die(fn, 2); p[z] = 0; fclose(f); *n = z; return p;
}
static float fmin2(float a, float b) { return a < b ? a : b; }
static float fmax2(float a, float b) { return a > b ? a : b; }
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }

/* ---- the textures of the disc ------------------------------------------- */
typedef struct { uint32_t off, len, w, h, fmt, pal, npal, masked; } Ent;
typedef struct { uint64_t key, off; uint32_t w, h, levels, len; } Pak;
static uint64_t fnv(const uint8_t *b, size_t n) { uint64_t h = 0xcbf29ce484222325ull; size_t i; uint32_t w; for (i = 0; i + 4 <= n; i += 4) { memcpy(&w, b + i, 4); h = (h ^ w) * 0x100000001b3ull; } return h; }
static void dxt(const uint8_t *b, int w, int h, int f, uint8_t *o)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4, bs = f == 3 ? 8 : 16, x, y, i, k;
    for (y = 0; y < bh; y++) for (x = 0; x < bw; x++, b += bs) {
        const uint8_t *c = b + bs - 8; int c0 = c[0] | c[1] << 8, c1 = c[2] | c[3] << 8, four = c0 > c1 || f != 3, p[4][3], al[16]; uint32_t bits; memcpy(&bits, c + 4, 4);
        for (k = 0; k < 2; k++) { int v = k ? c1 : c0, r = v >> 11, g = (v >> 5) & 63, l = v & 31; p[k][0] = r << 3 | r >> 2; p[k][1] = g << 2 | g >> 4; p[k][2] = l << 3 | l >> 2; }
        for (k = 0; k < 3; k++) { p[2][k] = four ? (2 * p[0][k] + p[1][k]) / 3 : (p[0][k] + p[1][k]) / 2; p[3][k] = four ? (p[0][k] + 2 * p[1][k]) / 3 : 0; }
        if (f == 3) for (i = 0; i < 16; i++) al[i] = !four && ((bits >> 2 * i) & 3) == 3 ? 0 : 255;
        else if (f == 7) for (i = 0; i < 16; i++) al[i] = ((b[i / 2] >> 4 * (i & 1)) & 15) * 17;
        else {
            int a0 = b[0], a1 = b[1], t[8]; uint64_t q = 0; t[0] = a0; t[1] = a1; for (i = 0; i < 6; i++) q |= (uint64_t)b[2 + i] << 8 * i;
            for (i = 1; i < 7; i++) t[i + 1] = a0 > a1 ? ((7 - i) * a0 + i * a1) / 7 : i < 5 ? ((5 - i) * a0 + i * a1) / 5 : i == 5 ? 0 : 255;
            for (i = 0; i < 16; i++) al[i] = t[(q >> 3 * i) & 7];
        }
        for (i = 0; i < 16; i++) { int px = x * 4 + (i & 3), py = y * 4 + i / 4; if (px < w && py < h) { uint8_t *d = o + (py * w + px) * 4; for (k = 0; k < 3; k++) d[k] = p[(bits >> 2 * i) & 3][k]; d[3] = al[i]; } }
    }
}
static uint64_t load(const uint8_t *D, const Ent *e, uint8_t *o)          /* pixels in o, returns the key lotd_gpu.c looks for */
{
    const uint8_t *s = D + e->off; uint32_t i, n = e->w * e->h;
    if (e->fmt == 3 || e->fmt == 7 || e->fmt == 8) { dxt(s, e->w, e->h, e->fmt, o); return fnv(s, e->len); }
    if (e->fmt == 5) for (i = 0; i < n; i++) { o[i * 4] = s[i * 4 + 2]; o[i * 4 + 1] = s[i * 4 + 1]; o[i * 4 + 2] = s[i * 4]; o[i * 4 + 3] = s[i * 4 + 3]; }
    else for (i = 0; i < n; i++) { memcpy(o + i * 4, D + e->pal + 4 * (s[i] < e->npal ? s[i] : 0), 4); if (!e->masked) o[i * 4 + 3] = 255; }
    return fnv(o, (size_t)n * 4);
}

/* ---- the network on the graphics card ------------------------------------ */
static ID3D11Device *G; static ID3D11DeviceContext *X;
typedef struct { ID3D11Buffer *b; ID3D11ShaderResourceView *s; ID3D11UnorderedAccessView *u; } Buf;
static ID3D11ComputeShader *g_cs[6]; static ID3D11Buffer *g_cb; static ID3D11ShaderResourceView *g_k; static Buf g_b[14]; static size_t g_have; static int g_tile = 512;
enum { B_IN, B_FEA, B_X, B_Y, B_C1, B_C2, B_C3, B_C4, B_O1, B_O2, B_UP1, B_UP2, B_HR, B_OUT };
typedef struct { uint32_t W, H, R, Go, woff, boff, S, lrelu; float s1, s2, a1, a2; uint32_t Gt, Y0, Y1, z; } CB;
static uint32_t g_lw[351], g_lb[351];                       /* where each layer's numbers begin */
static void mk(Buf *b, size_t n)
{
    D3D11_BUFFER_DESC d = { 0 }; D3D11_SHADER_RESOURCE_VIEW_DESC s = { 0 }; D3D11_UNORDERED_ACCESS_VIEW_DESC u = { 0 }; HRESULT h;
    if (b->b) { ID3D11Buffer_Release(b->b); ID3D11ShaderResourceView_Release(b->s); ID3D11UnorderedAccessView_Release(b->u); }
    d.ByteWidth = n * 8; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    s.Format = u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; s.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; s.Buffer.NumElements = u.Buffer.NumElements = n;
    if (FAILED(h = ID3D11Device_CreateBuffer(G, &d, NULL, &b->b)) || FAILED(h = ID3D11Device_CreateShaderResourceView(G, (ID3D11Resource *)b->b, &s, &b->s)) || FAILED(h = ID3D11Device_CreateUnorderedAccessView(G, (ID3D11Resource *)b->b, &u, &b->u))) die("the graphics card has not enough memory", h);
}
static void gpu_open(int warp, const char *hlsl, const char *net)
{
    static const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0 }; static const char *g0[6] = { "1", "16", "16", "16", "16", "16" }, *ns[6] = { "1", "1", "2", "3", "4", "5" };
    HRESULT h; IDXGIFactory6 *f = NULL; IDXGIAdapter1 *a = NULL; DXGI_ADAPTER_DESC1 ad = { 0 }; size_t n, zn; char *src = slurp(hlsl, &n); uint8_t *z = slurp(net, &zn); uint32_t p = 0; int i, j, k;
    if (!warp && SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory6, (void **)&f)) && SUCCEEDED(IDXGIFactory6_EnumAdapterByGpuPreference(f, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1, (void **)&a))) IDXGIAdapter1_GetDesc1(a, &ad);
    if (!warp && ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) die("no graphics card found", 0);
    h = D3D11CreateDevice((IDXGIAdapter *)a, warp ? D3D_DRIVER_TYPE_WARP : a ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, 0, fl, 1, D3D11_SDK_VERSION, &G, NULL, &X); if (FAILED(h)) die("the graphics card does not answer", h);
    if (ad.DedicatedVideoMemory < (5ull << 30)) g_tile = 256;
    printf("I %ls, %u MB, pieces of %d\n", warp ? L"software" : ad.Description, (unsigned)(ad.DedicatedVideoMemory >> 20), g_tile); fflush(stdout);
    for (i = 0; i < 6; i++) {
        D3D_SHADER_MACRO m[3] = { { "G0", g0[i] }, { "NS", ns[i] }, { 0 } }; ID3DBlob *b = NULL, *e = NULL;
        h = D3DCompile(src, n, "net", m, NULL, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e); if (FAILED(h)) { if (e) printf("I %s\n", (char *)ID3D10Blob_GetBufferPointer(e)); die("shader", h); }
        h = ID3D11Device_CreateComputeShader(G, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &g_cs[i]); if (FAILED(h)) die("shader", h);
    }
    { D3D11_BUFFER_DESC d = { sizeof(CB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER }; ID3D11Device_CreateBuffer(G, &d, NULL, &g_cb); }
    { D3D11_BUFFER_DESC d = { (UINT)zn, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE }; D3D11_SUBRESOURCE_DATA s = { z }; ID3D11Buffer *b; D3D11_SHADER_RESOURCE_VIEW_DESC v = { 0 };
      v.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; v.Buffer.NumElements = zn / 8;
      if (FAILED(h = ID3D11Device_CreateBuffer(G, &d, &s, &b)) || FAILED(h = ID3D11Device_CreateShaderResourceView(G, (ID3D11Resource *)b, &v, &g_k))) die("the graphics card has not enough memory", h); }
    #define LAYER(gi, go) { g_lw[k] = p; p += (go) * (gi) * 36; g_lb[k] = p; p += (go); k++; }
    k = 0; LAYER(1, 16); for (i = 0; i < 69; i++) for (j = 0; j < 5; j++) LAYER(16 + 8 * j, j == 4 ? 16 : 8);
    for (i = 0; i < 4; i++) LAYER(16, 16);
    LAYER(16, 1); if (k != 351 || p * 8ull != zn) die("the network file is damaged", p);
    free(NULL);
}
static void conv(int layer, int ns, const int *in, int Gi, int Go, int out, int W, int H, int n, int S, int lrelu, int add1, float s1, int add2, float s2)
{
    ID3D11ShaderResourceView *sv[8] = { 0 }; ID3D11UnorderedAccessView *u = g_b[out].u, *nu = NULL; ID3D11ShaderResourceView *none[8] = { 0 }; CB c = { W, H, H * n, Go, g_lw[layer], g_lb[layer], S, lrelu, s1, s2, add1 >= 0, add2 >= 0, Gi }; int i, y, step;
    for (i = 0; i < ns; i++) sv[i] = g_b[in[i]].s;
    if (add1 >= 0) sv[5] = g_b[add1].s;
    if (add2 >= 0) sv[6] = g_b[add2].s;
    sv[7] = g_k; ID3D11DeviceContext_CSSetShader(X, g_cs[Gi == 1 ? 0 : ns], NULL, 0); ID3D11DeviceContext_CSSetConstantBuffers(X, 0, 1, &g_cb);
    ID3D11DeviceContext_CSSetShaderResources(X, 0, 8, sv); ID3D11DeviceContext_CSSetUnorderedAccessViews(X, 0, 1, &u, NULL);
    step = (int)(2.5e10 / ((double)W * Gi * Go * 144)) & ~3; if (step < 4) step = 4;                       /* short pieces: the screen stays fluid, no time-out on slow cards */
    for (y = 0; y < H * n; y += step) {
        c.Y0 = y; c.Y1 = y + step < H * n ? y + step : H * n; ID3D11DeviceContext_UpdateSubresource(X, (ID3D11Resource *)g_cb, 0, NULL, &c, 0, 0);
        ID3D11DeviceContext_Dispatch(X, (W + 31) / 32, (c.Y1 - y + 3) / 4, (Go + 1) / 2); if (step < H * n) ID3D11DeviceContext_Flush(X);
    }
    ID3D11DeviceContext_CSSetUnorderedAccessViews(X, 0, 1, &nu, NULL); ID3D11DeviceContext_CSSetShaderResources(X, 0, 8, none);
}
static uint16_t half(float v) { union { float f; uint32_t u; } x = { v }; uint32_t s = (x.u >> 16) & 0x8000; int e = (int)((x.u >> 23) & 255) - 112; uint32_t m = x.u & 0x7fffff; if (e <= 0) { if (e < -10) return s; m |= 0x800000; return s | ((m >> (14 - e)) + ((m >> (13 - e)) & 1)); } if (e >= 31) return s | 0x7bff; return (s | e << 10 | m >> 13) + ((m >> 12) & 1); }
static float unhalf(uint16_t h) { int e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? m * (1.f / 16777216) : e == 31 ? 65504.f : (float)ldexp(1024 + m, e - 25); return h & 0x8000 ? -v : v; }
static ID3D11Buffer *stage(size_t bytes, int up)
{
    static ID3D11Buffer *b[2]; static size_t have[2]; D3D11_BUFFER_DESC d = { 0 }; HRESULT h;
    if (have[up] < bytes) { if (b[up]) ID3D11Buffer_Release(b[up]); d.ByteWidth = bytes; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = up ? D3D11_CPU_ACCESS_WRITE : D3D11_CPU_ACCESS_READ; if (FAILED(h = ID3D11Device_CreateBuffer(G, &d, NULL, &b[up]))) die("the graphics card has not enough memory", h); have[up] = bytes; }
    return b[up];
}
/* n pictures of W x H below one another, three planes each (r, g, b) -> four times the size */
static void net(const float *in, int W, int H, int n, float *out)
{
    size_t px = (size_t)W * H * n, i, q; int k, j, r, l = 0, x, o; ID3D11Buffer *s; D3D11_MAPPED_SUBRESOURCE m; HRESULT h; D3D11_BOX box = { 0, 0, 0, 0, 1, 1 };
    if (px > g_have) {
        mk(&g_b[B_IN], px); for (i = B_FEA; i <= B_O2; i++) mk(&g_b[i], px * (i >= B_C1 && i <= B_C4 ? 8 : 16));
        mk(&g_b[B_UP1], px * 64); mk(&g_b[B_UP2], px * 256); mk(&g_b[B_HR], px * 256); mk(&g_b[B_OUT], px * 16); g_have = px;
    }
    s = stage(px * 8, 1); if (FAILED(h = ID3D11DeviceContext_Map(X, (ID3D11Resource *)s, 0, D3D11_MAP_WRITE, 0, &m))) die("the graphics card stopped answering", ID3D11Device_GetDeviceRemovedReason(G));
    for (k = 0; k < n; k++) for (i = 0, q = (size_t)W * H; i < q; i++) { uint16_t *d = (uint16_t *)m.pData + (k * q + i) * 4; const float *a = in + k * q * 3 + i; d[0] = half(a[0]); d[1] = half(a[q]); d[2] = half(a[2 * q]); d[3] = 0; }
    ID3D11DeviceContext_Unmap(X, (ID3D11Resource *)s, 0); box.right = px * 8; ID3D11DeviceContext_CopySubresourceRegion(X, (ID3D11Resource *)g_b[B_IN].b, 0, 0, 0, 0, (ID3D11Resource *)s, 0, &box);
    k = B_IN; conv(l++, 1, &k, 1, 16, B_FEA, W, H, n, 0, 0, -1, 1, -1, 1);
    /* x = start of a block of three (kept for its end), y/o = the running value */
    x = B_FEA; { int A[3] = { B_X, B_Y, B_O1 }, free_ = 0;
        for (j = 0; j < 23; j++) {
            int cur = x, t[2], res; Buf tmp; (void)tmp; t[0] = -1;
            /* three working buffers besides fea: pick those that are not x */
            { int w[4], c = 0; for (i = 0; i < 3; i++) if (A[i] != x) w[c++] = A[i]; w[c++] = B_O2; if (x == B_O2) { w[0] = B_X; w[1] = B_Y; w[2] = B_O1; }
              for (r = 0; r < 3; r++) {
                int f[5] = { cur, B_C1, B_C2, B_C3, B_C4 }; for (i = 0; i < 4; i++) conv(l++, i + 1, f, 16 + 8 * i, 8, B_C1 + i, W, H, n, 0, 1, -1, 1, -1, 1);
                res = w[r]; conv(l++, 5, f, 48, 16, res, W, H, n, 0, 0, cur, .2f, r == 2 ? x : -1, .2f); cur = res;
              } }
            x = cur; (void)t; (void)free_; ID3D11DeviceContext_Flush(X);
        }
        o = x == B_X ? B_Y : B_X; conv(l++, 1, &x, 16, 16, o, W, H, n, 0, 0, B_FEA, 1, -1, 1); }
    conv(l++, 1, &o, 16, 16, B_UP1, W * 2, H * 2, n, 1, 1, -1, 1, -1, 1); k = B_UP1;
    conv(l++, 1, &k, 16, 16, B_UP2, W * 4, H * 4, n, 1, 1, -1, 1, -1, 1); k = B_UP2;
    conv(l++, 1, &k, 16, 16, B_HR, W * 4, H * 4, n, 0, 1, -1, 1, -1, 1); k = B_HR;
    conv(l++, 1, &k, 16, 1, B_OUT, W * 4, H * 4, n, 0, 0, -1, 1, -1, 1);
    s = stage(px * 128, 0); box.right = px * 128; ID3D11DeviceContext_CopySubresourceRegion(X, (ID3D11Resource *)s, 0, 0, 0, 0, (ID3D11Resource *)g_b[B_OUT].b, 0, &box);
    if (FAILED(h = ID3D11DeviceContext_Map(X, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m))) die("the graphics card stopped answering", ID3D11Device_GetDeviceRemovedReason(G));
    q = (size_t)W * H * 16; for (k = 0; k < n; k++) for (i = 0; i < q; i++) { const uint16_t *d = (const uint16_t *)m.pData + (k * q + i) * 4; float *a = out + k * q * 3 + i; a[0] = unhalf(d[0]); a[q] = unhalf(d[1]); a[2 * q] = unhalf(d[2]); }
    ID3D11DeviceContext_Unmap(X, (ID3D11Resource *)s, 0);
}
/* big pictures in overlapping pieces */
static void netbig(const float *in, int W, int H, float *out)
{
    int T = g_tile, O = 32, a, b, c, y; if (W <= T + 2 * O && H <= T + 2 * O) { net(in, W, H, 1, out); return; }
    float *p = mem((size_t)(T + 2 * O) * (T + 2 * O) * 3 * 4), *r = mem((size_t)(T + 2 * O) * (T + 2 * O) * 3 * 64);
    for (a = 0; a < H; a += T) for (b = 0; b < W; b += T) {
        int y0 = a > O ? a - O : 0, x0 = b > O ? b - O : 0, y1 = a + T + O < H ? a + T + O : H, x1 = b + T + O < W ? b + T + O : W, w = x1 - x0, h = y1 - y0, ey = a + T < H ? a + T : H, ex = b + T < W ? b + T : W;
        for (c = 0; c < 3; c++) for (y = 0; y < h; y++) memcpy(p + ((size_t)c * h + y) * w, in + ((size_t)c * H + y0 + y) * W + x0, w * 4);
        net(p, w, h, 1, r);
        for (c = 0; c < 3; c++) for (y = a * 4; y < ey * 4; y++) memcpy(out + ((size_t)c * H * 4 + y) * W * 4 + b * 4, r + ((size_t)c * h * 4 + y - y0 * 4) * w * 4 + (b - x0) * 4, (size_t)(ex - b) * 16);
    }
    _aligned_free(p); _aligned_free(r);
}

/* ---- the work on the processor -------------------------------------------- */
#define P 16
typedef struct { Ent e; uint64_t key; uint8_t *px; } Tex;
typedef struct { Tex *t; int W, H, alpha; float *y, *r; uint8_t *out; uint32_t len, levels; HANDLE ready; } Job;

static void fft(float *re, float *im, int n, int st)              /* in place, st = distance of the values */
{
    int i, j = 0, l, k; for (i = 1; i < n; i++) { int b = n >> 1; for (; j & b; b >>= 1) j ^= b; j |= b; if (i < j) { float t = re[i * st]; re[i * st] = re[j * st]; re[j * st] = t; t = im[i * st]; im[i * st] = im[j * st]; im[j * st] = t; } }
    for (l = 2; l <= n; l <<= 1) for (k = 0; k < l / 2; k++) {
        double g = -6.283185307179586 * k / l; float c = (float)cos(g), s = (float)sin(g);
        for (i = k; i < n; i += l) { int a = i * st, b = (i + l / 2) * st; float x = re[b] * c - im[b] * s, y = re[b] * s + im[b] * c; re[b] = re[a] - x; im[b] = im[a] - y; re[a] += x; im[a] += y; }
    }
}
static void fft2(float *re, float *im, int w, int h) { int i; for (i = 0; i < h; i++) fft(re + (size_t)i * w, im + (size_t)i * w, w, 1); for (i = 0; i < w; i++) fft(re + i, im + i, h, w); }
static int refl(int i, int n) { while (i < 0 || i >= n) i = i < 0 ? -i : 2 * (n - 1) - i; return i; }
static float pattern(const uint8_t *p, int w, int h)              /* 0..1: how well the picture matches itself shifted by four dots or more (fine detail only) */
{
    size_t n = (size_t)w * h, i; float *g = mem(n * 4), *d = mem(n * 4); double s = 0, q = 0; int x, y, k, W = 1, H = 1; float best = 0;
    for (i = 0; i < n; i++) g[i] = (.3f * p[i * 4] + .59f * p[i * 4 + 1] + .11f * p[i * 4 + 2]) / 255;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) { float t = 0; for (k = -4; k <= 4; k++) t += g[y * w + refl(x + k, w)]; d[y * w + x] = t / 9; }
    { float *c = mem(n * 4); for (y = 0; y < h; y++) for (x = 0; x < w; x++) { float t = 0; for (k = -4; k <= 4; k++) t += d[refl(y + k, h) * w + x]; c[y * w + x] = g[y * w + x] - t / 9; } _aligned_free(d); d = c; }
    for (i = 0; i < n; i++) s += d[i];
    s /= n; for (i = 0; i < n; i++) q += (d[i] - s) * (d[i] - s);
    if (sqrt(q / (n - 1)) >= .012) {
        float *re, *im; double z; while (W < w * 2) W <<= 1; while (H < h * 2) H <<= 1; re = mem((size_t)W * H * 4); im = mem((size_t)W * H * 4); memset(re, 0, (size_t)W * H * 4); memset(im, 0, (size_t)W * H * 4);
        for (y = 0; y < h; y++) memcpy(re + (size_t)y * W, d + (size_t)y * w, w * 4);
        fft2(re, im, W, H); for (i = 0; i < (size_t)W * H; i++) { re[i] = re[i] * re[i] + im[i] * im[i]; im[i] = 0; } fft2(re, im, W, H);
        z = re[0] / ((double)w * h);
        for (y = 0; y < h / 2; y++) for (x = 0; x < w / 2; x++) if (y >= 4 || x >= 4) best = fmax2(best, (float)(re[(size_t)y * W + x] / ((double)(w - x) * (h - y)) / z));
        _aligned_free(re); _aligned_free(im);
    }
    _aligned_free(g); _aligned_free(d); return best;
}
static void up_cubic(const float *s, int w, int h, float *o)      /* 4x, as torch: a = -0.75, edges repeated */
{
    float k[4][4]; int f, x, y, i, W = w * 4; float *t = mem((size_t)W * h * 4);
    for (f = 0; f < 4; f++) { float u = (f + .5f) / 4 - .5f, a = -.75f, d; u -= floorf(u); d = u + 1; k[f][0] = ((a * d - 5 * a) * d + 8 * a) * d - 4 * a; k[f][1] = ((a + 2) * u - (a + 3)) * u * u + 1; d = 1 - u; k[f][2] = ((a + 2) * d - (a + 3)) * d * d + 1; k[f][3] = 1 - k[f][0] - k[f][1] - k[f][2]; }
    for (y = 0; y < h; y++) for (x = 0; x < W; x++) { const float *r = s + (size_t)y * w, *c = k[x & 3]; int b = (x + 2) / 4 - 1; t[(size_t)y * W + x] = c[0] * r[clampi(b - 1, 0, w - 1)] + c[1] * r[clampi(b, 0, w - 1)] + c[2] * r[clampi(b + 1, 0, w - 1)] + c[3] * r[clampi(b + 2, 0, w - 1)]; }
    for (y = 0; y < h * 4; y++) { const float *c = k[y & 3], *r[4]; float *d = o + (size_t)y * W; int b = (y + 2) / 4 - 1; for (i = 0; i < 4; i++) r[i] = t + (size_t)clampi(b - 1 + i, 0, h - 1) * W; for (x = 0; x < W; x++) d[x] = c[0] * r[0][x] + c[1] * r[1][x] + c[2] * r[2][x] + c[3] * r[3][x]; }
    _aligned_free(t);
}
static void up_linear(const float *s, int w, int h, float *o)
{
    int x, y; for (y = 0; y < h * 4; y++) { int a = (y + 2) / 4 - 1; float v = (y + .5f) / 4 - .5f - a; const float *r0 = s + (size_t)clampi(a, 0, h - 1) * w, *r1 = s + (size_t)clampi(a + 1, 0, h - 1) * w;
        for (x = 0; x < w * 4; x++) { int b = (x + 2) / 4 - 1; float u = (x + .5f) / 4 - .5f - b; int i = clampi(b, 0, w - 1), j = clampi(b + 1, 0, w - 1); o[(size_t)y * w * 4 + x] = (1 - v) * ((1 - u) * r0[i] + u * r0[j]) + v * ((1 - u) * r1[i] + u * r1[j]); } }
}
static void range5(const float *s, int w, int h, float *o)        /* highest minus lowest of 5 x 5 dots */
{
    size_t n = (size_t)w * h; float *a = mem(n * 4), *b = mem(n * 4); int x, y, k;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) { float u = -9e9f, l = 9e9f; for (k = -2; k <= 2; k++) { float v = s[(size_t)y * w + clampi(x + k, 0, w - 1)]; u = fmax2(u, v); l = fmin2(l, v); } a[(size_t)y * w + x] = u; b[(size_t)y * w + x] = l; }
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) { float u = -9e9f, l = 9e9f; for (k = -2; k <= 2; k++) { size_t i = (size_t)clampi(y + k, 0, h - 1) * w + x; u = fmax2(u, a[i]); l = fmin2(l, b[i]); } o[(size_t)y * w + x] = u - l; }
    _aligned_free(a); _aligned_free(b);
}
static void box3(const float *s, int w, int h, float *o) { int x, y, i, j; for (y = 0; y < h; y++) for (x = 0; x < w; x++) { float t = 0; for (j = -1; j <= 1; j++) for (i = -1; i <= 1; i++) t += s[(size_t)clampi(y + j, 0, h - 1) * w + clampi(x + i, 0, w - 1)]; o[(size_t)y * w + x] = t / 9; } }

static const float BW[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
static void endpoint(const float *e, int *k, float *r, int *pb)
{
    float be = 9e30f; int p, c; for (p = 0; p < 2; p++) { int q[4]; float v[4], er = 0; for (c = 0; c < 4; c++) { q[c] = clampi((int)floorf((e[c] - p) / 2 + .5f), 0, 127); v[c] = (float)(q[c] * 2 + p); er += (v[c] - e[c]) * (v[c] - e[c]) * (c == 3 ? 4 : 1); } if (er < be) { be = er; *pb = p; memcpy(k, q, 16); memcpy(r, v, 16); } }
}
static float indices(const float x[4][16], const float *r0, const float *r1, int *ix)
{
    float best[16], sum = 0; int i, j; for (j = 0; j < 16; j++) best[j] = 9e30f;
    for (i = 0; i < 16; i++) { float p[4], d[16]; int c; for (c = 0; c < 4; c++) p[c] = floorf(((64 - BW[i]) * r0[c] + BW[i] * r1[c] + 32) / 64);
        for (j = 0; j < 16; j++) { float a = x[0][j] - p[0], b = x[1][j] - p[1], g = x[2][j] - p[2], h = x[3][j] - p[3]; d[j] = a * a + b * b + g * g + h * h; }
        for (j = 0; j < 16; j++) if (d[j] < best[j]) { best[j] = d[j]; ix[j] = i; } }
    for (j = 0; j < 16; j++) sum += best[j]; return sum;
}
static void bc7(const float x[4][16], uint8_t *o)                 /* mode 6: 4 x 4 dots, 0..255 */
{
    float m[4], C[4][4], v[4], lo = 9e30f, hi = -9e30f, e0[4], e1[4], r0[4], r1[4], er, aa = 0, bb = 0, ab = 0, X0[4] = { 0 }, X1[4] = { 0 }, det; int k0[4], k1[4], p0, p1, ix[16], i, j, c, n; uint64_t L = 64, H;
    for (c = 0; c < 4; c++) { m[c] = 0; for (i = 0; i < 16; i++) m[c] += x[c][i]; m[c] /= 16; }
    for (c = 0; c < 4; c++) for (j = c; j < 4; j++) { float t = 0; for (i = 0; i < 16; i++) t += (x[c][i] - m[c]) * (x[j][i] - m[j]); C[c][j] = C[j][c] = t; }
    for (c = 0; c < 4; c++) v[c] = 1 + (C[c][0] + C[c][1] + C[c][2] + C[c][3]) * 1e-3f;
    for (n = 0; n < 8; n++) { float w[4], l = 0; for (c = 0; c < 4; c++) { w[c] = C[c][0] * v[0] + C[c][1] * v[1] + C[c][2] * v[2] + C[c][3] * v[3]; l += w[c] * w[c]; } l = 1 / (sqrtf(l) + 1e-9f); for (c = 0; c < 4; c++) v[c] = w[c] * l; }
    for (i = 0; i < 16; i++) { float t = 0; for (c = 0; c < 4; c++) t += (x[c][i] - m[c]) * v[c]; lo = fmin2(lo, t); hi = fmax2(hi, t); }
    for (c = 0; c < 4; c++) { e0[c] = clampf(m[c] + lo * v[c], 0, 255); e1[c] = clampf(m[c] + hi * v[c], 0, 255); }
    endpoint(e0, k0, r0, &p0); endpoint(e1, k1, r1, &p1); er = indices(x, r0, r1, ix);
    for (i = 0; i < 16; i++) { float a = BW[ix[i]] / 64, b = 1 - a; aa += b * b; bb += a * a; ab += a * b; for (c = 0; c < 4; c++) { X0[c] += b * x[c][i]; X1[c] += a * x[c][i]; } }
    det = aa * bb - ab * ab;
    if (det > 1e-3f) {
        int K0[4], K1[4], P0, P1, I[16]; float R0[4], R1[4]; for (c = 0; c < 4; c++) { e0[c] = clampf((bb * X0[c] - ab * X1[c]) / det, 0, 255); e1[c] = clampf((aa * X1[c] - ab * X0[c]) / det, 0, 255); }
        endpoint(e0, K0, R0, &P0); endpoint(e1, K1, R1, &P1); if (indices(x, R0, R1, I) < er) { memcpy(k0, K0, 16); memcpy(k1, K1, 16); p0 = P0; p1 = P1; memcpy(ix, I, 64); }
    }
    if (ix[0] >= 8) { for (c = 0; c < 4; c++) { i = k0[c]; k0[c] = k1[c]; k1[c] = i; } i = p0; p0 = p1; p1 = i; for (i = 0; i < 16; i++) ix[i] = 15 - ix[i]; }
    for (c = 0, n = 7; c < 4; c++, n += 14) { L |= (uint64_t)k0[c] << n; L |= (uint64_t)k1[c] << (n + 7); }
    L |= (uint64_t)p0 << 63; H = p1 | (uint64_t)ix[0] << 1; for (i = 1, n = 4; i < 16; i++, n += 4) H |= (uint64_t)ix[i] << n;
    memcpy(o, &L, 8); memcpy(o + 8, &H, 8);
}
static uint32_t paksize(int w, int h, uint32_t *lv) { uint32_t n = 0, l = 0; for (;;) { n += (w + 3) / 4 * ((h + 3) / 4) * 16; l++; if (w == 1 && h == 1) break; w = w > 1 ? w >> 1 : 1; h = h > 1 ? h >> 1 : 1; } *lv = l; return n; }

/* y = the padded original, r = what the network made of it, both four planes; result: BC7 levels */
static DWORD WINAPI finish(void *a_)
{
    Job *j = a_; int W = j->W, H = j->H, c, x, k, l, w = j->t->e.w * 4, h = j->t->e.h * 4, y; size_t n = (size_t)W * H, N = n * 16, i; float *r = j->r, *low = mem(n * 4), *up = mem(N * 4), *rg[2], *g[4]; float whole[2]; uint8_t *o;
    for (c = 0; c < 4; c++) for (k = 0; k < 2; k++) {              /* same colours as the original when seen from a distance */
        float *q = r + c * N; const float *s = j->y + c * n;
        for (y = 0; y < H; y++) for (x = 0; x < W; x++) { float t = 0; int u, v; for (v = 0; v < 4; v++) for (u = 0; u < 4; u++) t += q[((size_t)y * 4 + v) * W * 4 + x * 4 + u]; low[(size_t)y * W + x] = s[(size_t)y * W + x] - t / 16; }
        up_cubic(low, W, H, up); for (i = 0; i < N; i++) q[i] += .85f * up[i];
    }
    /* the network invents stripes and grain on nearly plain pictures: only as much new detail as the original has contrast there */
    for (c = 0; c < 4; c++) { g[c] = mem(n * 4); range5(j->y + c * n, W, H, g[c]); }
    for (i = 0; i < n; i++) g[0][i] = fmax2(g[0][i], fmax2(g[1][i], g[2][i]));
    for (k = 0; k < 2; k++) { double t = 0; rg[k] = mem(N * 4); box3(g[k ? 3 : 0], W, H, low); up_linear(low, W, H, rg[k]); for (i = 0; i < N; i++) t += rg[k][i]; whole[k] = (float)(t / N) * 255; }
    for (c = 0; c < 4; c++) {
        const float *R = rg[c == 3]; float ow = whole[c == 3], lo = clampf(12 - ow * .35f, 3, 10), hi = lo + clampf(34 - ow * .7f, 8, 30), *q = r + c * N; up_cubic(j->y + c * n, W, H, up);
        for (i = 0; i < N; i++) { float t = clampf((R[i] * 255 - lo) / (hi - lo), 0, 1), m = .6f * R[i]; t = t * t * (3 - 2 * t); q[i] = clampf(up[i] + clampf((q[i] - up[i]) * t, -m, m), 0, 1); }
        _aligned_free(g[c]);
    }
    _aligned_free(low); _aligned_free(up); _aligned_free(rg[0]); _aligned_free(rg[1]);
    { float *z = mem((size_t)w * h * 16); for (c = 0; c < 4; c++) for (y = 0; y < h; y++) for (x = 0; x < w; x++) z[((size_t)c * h + y) * w + x] = c == 3 && !j->alpha ? 1 : r[c * N + ((size_t)y + 4 * P) * W * 4 + x + 4 * P];
      _aligned_free(j->r); _aligned_free(j->y); j->len = paksize(w, h, &j->levels); o = j->out = mem(j->len);
      for (l = 0; l < (int)j->levels; l++) {
        int bx, by, nw = w > 1 ? w >> 1 : 1, nh = h > 1 ? h >> 1 : 1, sx = w > 1 ? 2 : 1, sy = h > 1 ? 2 : 1;
        for (by = 0; by < (h + 3) / 4; by++) for (bx = 0; bx < (w + 3) / 4; bx++, o += 16) { float b[4][16]; for (c = 0; c < 4; c++) for (i = 0; i < 16; i++) b[c][i] = floorf(z[((size_t)c * h + clampi(by * 4 + (int)i / 4, 0, h - 1)) * w + clampi(bx * 4 + ((int)i & 3), 0, w - 1)] * 255 + .5f); bc7(b, o); }
        for (c = 0; c < 4; c++) for (y = 0; y < nh; y++) for (x = 0; x < nw; x++) { float t = 0; int u, v; for (v = 0; v < sy; v++) for (u = 0; u < sx; u++) t += z[((size_t)c * h + y * sy + v) * w + x * sx + u]; z[((size_t)c * nh + y) * nw + x] = t / (sx * sy); }
        w = nw; h = nh;
      }
      _aligned_free(z); }
    SetEvent(j->ready); return 0;
}
/* the network's part of one texture */
static void begin(Job *j)
{
    int w = j->t->e.w, h = j->t->e.h, W = w + 2 * P, H = h + 2 * P, x, y, c, k, wrapx, wrapy; const uint8_t *p = j->t->px; size_t n = (size_t)W * H, N = n * 16, i; double a = 0, b = 0, d = 0, e = 0; float *q;
    j->W = W; j->H = H; j->alpha = 0; for (i = 0; i < (size_t)w * h; i++) j->alpha |= p[i * 4 + 3] < 255;
    #define PX(x, y, c) (p[((size_t)(y) * w + (x)) * 4 + (c)] / 255.f)
    for (c = 0; c < 3; c++) { for (y = 0; y < h; y++) { a += fabsf(PX(0, y, c) - PX(w - 1, y, c)); b += fabsf(PX(0, y, c) - PX(1, y, c)); } for (x = 0; x < w; x++) { d += fabsf(PX(x, 0, c) - PX(x, h - 1, c)); e += fabsf(PX(x, 0, c) - PX(x, 1, c)); } }
    wrapx = a / (3 * h) < 1.6 * b / (3 * h) + .02; wrapy = d / (3 * w) < 1.6 * e / (3 * w) + .02;     /* repeating pictures continue at the other edge, others are mirrored */
    j->y = mem(n * 16); j->r = mem(N * 16); q = mem(N * 12);
    for (y = 0; y < H; y++) for (x = 0; x < W; x++) { int u = x - P, v = y - P; u = wrapx ? (u + w) % w : w > P ? refl(u, w) : clampi(u, 0, w - 1); v = wrapy ? (v + h) % h : h > P ? refl(v, h) : clampi(v, 0, h - 1); for (c = 0; c < 4; c++) j->y[c * n + (size_t)y * W + x] = PX(u, v, c); }
    if (j->alpha) { float *t = mem(n * 12); for (c = 0; c < 3; c++) memcpy(t + c * n, j->y + 3 * n, n * 4); netbig(t, W, H, q); for (i = 0; i < N; i++) j->r[3 * N + i] = (q[i] + q[N + i] + q[2 * N + i]) / 3; _aligned_free(t); }
    else for (i = 0; i < N; i++) j->r[3 * N + i] = 1;
    if (pattern(p, w, h) <= .33f) netbig(j->y, W, H, j->r);
    else {                                        /* repeating patterns: the network scribbles across them, differently each way round; the mean of all eight ways keeps only what is there */
        float *t = mem(n * 12); memset(j->r, 0, N * 12);
        for (k = 0; k < 8; k++) {                 /* bit 0: x and y swapped, 1: x mirrored, 2: y mirrored */
            int A = k & 1 ? H : W, B = k & 1 ? W : H;
            #define SRC(x, y, w_, h_) (k & 1 ? ((size_t)(k & 2 ? (h_) - 1 - (x) : (x)) * (w_) + (k & 4 ? (w_) - 1 - (y) : (y))) : ((size_t)(k & 4 ? (h_) - 1 - (y) : (y)) * (w_) + (k & 2 ? (w_) - 1 - (x) : (x))))
            for (c = 0; c < 3; c++) for (y = 0; y < B; y++) for (x = 0; x < A; x++) t[c * n + (size_t)y * A + x] = j->y[c * n + SRC(x, y, W, H)];
            netbig(t, A, B, q);
            for (c = 0; c < 3; c++) for (y = 0; y < B * 4; y++) for (x = 0; x < A * 4; x++) j->r[c * N + SRC(x, y, W * 4, H * 4)] += q[c * N + (size_t)y * A * 4 + x] / 8;
        }
        _aligned_free(t);
    }
    _aligned_free(q);
}
static int by_size(const void *a, const void *b) { const Tex *x = a, *y = b; uint32_t p = x->e.w * x->e.h, q = y->e.w * y->e.h; return p != q ? (p > q) - (p < q) : x->e.w != y->e.w ? (x->e.w > y->e.w) - (x->e.w < y->e.w) : (x->key > y->key) - (x->key < y->key); }
static int by_key(const void *a, const void *b) { const Pak *x = a, *y = b; return x->key != y->key ? (x->key > y->key) - (x->key < y->key) : (x->off > y->off) - (x->off < y->off); }

int main(int ac, char **av)
{
    size_t dn, ln; uint8_t *D; Ent *L; Tex *T; Pak *I; int n, i, k, m = 0, warp = 0, tile = 0; const char *only = NULL; char tmp[1024]; FILE *f; uint64_t pos = 16, have, all = 0, did = 0, fresh = 0; HANDLE pool; DWORD t0;
    if (ac < 6) return 1;
    for (i = 6; i < ac; i++) if (!strcmp(av[i], "-warp")) warp = 1; else if (!strcmp(av[i], "-only")) only = av[++i]; else if (!strcmp(av[i], "-tile")) tile = atoi(av[++i]);
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS); SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    D = slurp(av[1], &dn); L = slurp(av[2], &ln); n = ln / sizeof(Ent); T = mem(n * sizeof *T); I = mem(n * sizeof *I);
    for (i = 0; i < n; i++) {
        Tex t = { L[i] }; if (t.e.w < 16 || t.e.h < 16 || t.e.w > 1024 || t.e.h > 1024 || (uint64_t)t.e.off + t.e.len > dn || (uint64_t)t.e.pal + t.e.npal * 4ull > dn) die("the list of textures does not fit the game", i);
        if (t.e.len < (t.e.fmt == 3 ? (t.e.w + 3) / 4 * ((t.e.h + 3) / 4) * 8 : t.e.fmt == 5 ? t.e.w * t.e.h * 4 : t.e.w * t.e.h)) die("a texture is too short", i);
        t.px = mem((size_t)t.e.w * t.e.h * 4); t.key = load(D, &t.e, t.px);
        for (k = 0; k < m; k++) if (T[k].key == t.key && T[k].e.w == t.e.w && T[k].e.h == t.e.h) break;
        if (k < m) { _aligned_free(t.px); continue; }
        T[m++] = t;
    }
    qsort(T, m, sizeof *T, by_size);
    if (only) { int q = 0; const char *s = only; Tex *U = mem(m * sizeof *U); while (*s) { k = strtol(s, (char **)&s, 10); if (*s == ',') s++; if (k >= 0 && k < m) U[q++] = T[k]; } T = U; m = q; }
    for (i = 0; i < m; i++) all += (uint64_t)(T[i].e.w + 32) * (T[i].e.h + 32);
    snprintf(tmp, sizeof tmp, "%s.part", av[5]); f = fopen(tmp, "r+b"); if (!f) f = fopen(tmp, "w+b"); if (!f) die("cannot write the file", GetLastError());
    _fseeki64(f, 0, SEEK_END); have = _ftelli64(f); if (have < 16) { char z[16] = { 0 }; _fseeki64(f, 0, SEEK_SET); fwrite(z, 1, 16, f); }
    for (k = 0; k < m; k++) { Pak e = { T[k].key, pos, T[k].e.w * 4, T[k].e.h * 4 }; e.len = paksize(e.w, e.h, &e.levels); if (pos + e.len > have) break; I[k] = e; pos += e.len; did += (uint64_t)(T[k].e.w + 32) * (T[k].e.h + 32); }
    _fseeki64(f, pos, SEEK_SET); printf("I %d textures, %d already there\n", m, k); fflush(stdout); t0 = GetTickCount();
    if (k < m) {
        SYSTEM_INFO si; int cpu, head = k, tail = k; uint64_t fly = 0; Job *J = mem((size_t)m * sizeof *J); GetSystemInfo(&si); cpu = clampi((int)si.dwNumberOfProcessors - 2, 1, 16); pool = CreateSemaphoreA(NULL, cpu, cpu, NULL); (void)pool;
        gpu_open(warp, av[4], av[3]); if (tile) g_tile = tile;
        while (head < m) {
            while (tail < m && tail - head < cpu && (fly == 0 || fly + (uint64_t)(T[tail].e.w + 32) * (T[tail].e.h + 32) < 2000000)) {
                Job *j = &J[tail]; HANDLE h; memset(j, 0, sizeof *j); j->t = &T[tail]; begin(j); fly += (uint64_t)j->W * j->H; j->ready = CreateEventA(NULL, TRUE, FALSE, NULL); h = CreateThread(NULL, 0, finish, j, 0, NULL); if (!h) die("no thread", GetLastError()); CloseHandle(h); tail++;
                if (WaitForSingleObject(J[head].ready, 0) == WAIT_OBJECT_0) break;
            }
            { Job *j = &J[head]; Pak e = { j->t->key, pos, j->t->e.w * 4, j->t->e.h * 4 }; WaitForSingleObject(j->ready, INFINITE); CloseHandle(j->ready); e.len = j->len; e.levels = j->levels;
              if (fwrite(j->out, 1, j->len, f) != j->len) die("cannot write the file, is the disk full?", GetLastError()); fflush(f); _aligned_free(j->out); I[head] = e; pos += e.len; fly -= (uint64_t)j->W * j->H; did += (uint64_t)j->W * j->H; fresh += (uint64_t)j->W * j->H; head++;
              printf("P %llu %llu %d %d %lu\n", (unsigned long long)did, (unsigned long long)all, head, m, (unsigned long)((GetTickCount() - t0) / 1000)); fflush(stdout); }
        }
    }
    qsort(I, m, sizeof *I, by_key); { uint64_t o = pos; uint32_t c = m; fwrite(I, sizeof *I, m, f); _chsize_s(_fileno(f), o + (uint64_t)m * sizeof *I); _fseeki64(f, 0, SEEK_SET); fwrite("LTEX", 1, 4, f); fwrite(&c, 4, 1, f); fwrite(&o, 8, 1, f); }
    if (ferror(f) || fclose(f)) die("cannot write the file, is the disk full?", GetLastError());
    if (!MoveFileExA(tmp, av[5], MOVEFILE_REPLACE_EXISTING)) die("cannot write the file", GetLastError());
    printf("I finished in %lu s\n", (unsigned long)((GetTickCount() - t0) / 1000)); return 0;
}
