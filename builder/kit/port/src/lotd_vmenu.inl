/*
 * F9: the video settings. Part of lotd_gpu.c (included there): everything here runs on the drawing thread, except the few functions that
 * take keys, mouse and pad and only leave notes for it. The settings live in Controls.ini, [Picture].
 */
static struct { const wchar_t *name, *help; } const k_v[V_ALL] = {
    { L"Full screen",       L"Off shows the game in a window. F11 does the same." },
    { L"V-Sync",            L"Shows whole pictures only, in step with your monitor. Off reacts a touch faster but can tear." },
    { L"FPS limit",         L"Please stay at 160 or below: anything above it, or Unlocked, causes sound problems until a patch fixes that." },
    { L"Show FPS",          L"A small counter in the top right corner." },
    { L"Picture shape",     L"Wide fills your screen. Original is the 4:3 picture of the Xbox." },
    { L"Field of view",     L"How much you see to the sides while playing." },
    { L"Edge smoothing",    L"DLAA is the best all-round choice. The DLSS levels draw less and run lighter. Supersampling draws much more, without AI." },
    { L"Sharpening",        L"Makes fine detail stand out. A little goes a long way." },
    { L"Textures",          L"Sharp uses the reworked textures, four times the size. Original shows the ones on the disc. Needs textures.pak beside the game." },
    { L"Texture filtering", L"Keeps floors and walls crisp when you see them at a flat angle." },
    { L"Brightness",        L"Makes the whole picture lighter or darker." },
    { L"Contrast",          L"The distance between light and dark." },
    { L"Dark areas",        L"Lifts the shadows without washing out the rest. Good for the night levels." },
    { L"Saturation",        L"How strong the colors are. All the way down is black and white." },
    { L"Mouse speed",       L"Page Up and Page Down change this while playing as well." },
    { L"Invert mouse",      L"Mouse forward looks down instead of up." },
    { L"Hold to aim",       L"On: aim while the button is held. Off: one press on, one press off." },
    { L"Camera speed",      L"How fast the stick turns the view." },
    { L"Dead zone",         L"How far the stick moves before it counts. Raise it if the view drifts by itself." },
    { L"Swap sticks",       L"Walk with the right stick, look with the left one." } };
static const wchar_t *const k_kname[18] = { L"Forward", L"Backward", L"Left", L"Right", L"Fire", L"Alt fire", L"Aim", L"Action", L"Reload", L"Jump", L"Run", L"Crouch", L"Next melee weapon", L"Next grenade", L"Previous gun", L"Next gun", L"Objectives", L"Pause" };
static const wchar_t *const k_pname[14] = { L"Fire", L"Alt fire", L"Aim", L"Action", L"Reload", L"Jump", L"Run", L"Crouch", L"Next melee weapon", L"Next grenade", L"Previous gun", L"Next gun", L"Objectives", L"Pause" };
static const uint8_t k_pfn[14] = { 15, 9, 7, 10, 11, 8, 14, 6, 0, 1, 2, 3, 5, 4 };
#define KEY0 100                /* rows 100..117: an action on the keyboard; 200..213: one on the pad */
#define PAD0 200
extern int lotd_opt(int id, int set, int v), lotd_bind_get(int a, int slot), lotd_pad_get(int f); extern void lotd_bind_set(int a, int slot, int k), lotd_bind_reset(int a), lotd_pad_set(int f, int btn), lotd_pad_reset(void), lotd_controls_save(void), lotd_controls_load(void), lotd_key_label(int k, char *o, int n); extern const char *lotd_btn_label(int b, int sony);
static const wchar_t *const k_page[5] = { L"Screen", L"Quality", L"Color", L"Keyboard & mouse", L"Controller" }; static const int k_first[6] = { V_WINDOW, V_AA, V_BRI, V_MSENS, V_PSENS, V_ALL };
static const int k_def[V_ALL] = { 1, 1, 0, 0, 0, 0, 3, 0, 1, 4, 50, 50, 50, 50, 100, 0, 1, 100, 9, 0 };
static const int k_fps[] = { 0, 30, 60, 75, 90, 120, 144, 160, 180, 240, -1 };
static const wchar_t *const k_mode[6] = { L"DLSS Performance", L"DLSS Balanced", L"DLSS Quality", L"DLAA", L"Supersampling", L"Off" }, *const k_shape[2] = { L"Wide", L"Original 4:3" }, *const k_tex[2] = { L"Original", L"Sharp" }, *const k_ani[5] = { L"Original", L"2x", L"4x", L"8x", L"16x" };
static const char *const k_ini[V_N] = { "FullScreen", "VSync", "FpsLimit", "ShowFps", "Original43", "FieldOfView", "Edges", "Sharpening", "SharpTextures", "TextureFilter", "Brightness", "Contrast", "DarkAreas", "Saturation" };
static const char *const k_edge[6] = { "dlssp", "dlssb", "dlss", "dlaa", "super", "off" };
extern float lotd_base_fov(void); extern void lotd_input_clear(void); extern void lotd_use(int pad); extern int lotd_prompts(void);
static int v_max(int i) { switch (i) { case V_LIMIT: return 10; case V_AA: return 5; case V_ANISO: return 4; case V_FOV: return 30; case V_SHARP: case V_BRI: case V_CON: case V_GAM: case V_SAT: return 100; case V_MSENS: case V_PSENS: return 300; case V_PDEAD: return 40; default: return 1; } }
static int v_min(int i) { return i == V_FOV ? -10 : i == V_MSENS || i == V_PSENS ? 10 : 0; }
static int v_kind(int i) { return i >= KEY0 ? 3 : i == V_WINDOW || i == V_SYNC || i == V_FPS || i == V_MINV || i == V_HOLD || i == V_SWAP ? 0 : i == V_FOV || i == V_SHARP || i >= V_BRI ? 2 : 1; }      /* switch, list, slider, button to choose */

static void v_load(void)
{
    static int done; char f[MAX_PATH], b[32]; const char *e; int i, j; if (done) return; done = 1; lotd_controls_load();
    GetFullPathNameA("Controls.ini", sizeof f, f, NULL);
    for (i = 0; i < V_N; i++) {
        s_v[i] = k_def[i]; GetPrivateProfileStringA("Picture", k_ini[i], "", b, sizeof b, f); e = b;
        if (i == V_AA) { if (getenv("LOTD_AA")) e = getenv("LOTD_AA"); for (j = 0; j < 6; j++) if (!_stricmp(e, k_edge[j])) s_v[i] = j; continue; }
        if (!*e) continue; j = atoi(e);
        if (i == V_LIMIT) { int k; for (k = 0; k < 11; k++) if (k_fps[k] == j) s_v[i] = k; } else s_v[i] = j < v_min(i) ? v_min(i) : j > v_max(i) ? v_max(i) : j;
    }
    if ((e = getenv("LOTD_WIDE")) && *e == '0') s_v[V_SHAPE] = 1; if ((e = getenv("LOTD_TEXTURES")) && *e == '0') s_v[V_TEX] = 0; if (getenv("LOTD_WINDOWED")) s_v[V_WINDOW] = 0;
}
static void v_save(void)
{
    char f[MAX_PATH], b[32]; int i; GetFullPathNameA("Controls.ini", sizeof f, f, NULL);
    for (i = 0; i < V_N; i++) { snprintf(b, sizeof b, "%d", i == V_LIMIT ? k_fps[s_v[i]] : s_v[i]); WritePrivateProfileStringA("Picture", k_ini[i], i == V_AA ? k_edge[s_v[i]] : b, f); }
    lotd_controls_save();
}

/* ---- notes from keys, mouse and pad -------------------------------------- */
static volatile LONG s_vopen, s_evq[64], s_evw, s_vmx, s_vmy; static volatile int s_vptr = 1; static int s_vdrain; static volatile LONG s_vcap;      /* waiting for: 1 a key, 2 a pad button */
int lotd_vmenu(void) { return s_vopen; }
static void v_push(int vk, int down) { LONG i = InterlockedIncrement(&s_evw) - 1; s_evq[i & 63] = vk | down << 8; }      /* down: 1 pressed, 3 still held, 5 a button of the pad */
static void v_toggle(int on) { if (on == s_vopen) return; if (on) lotd_input_clear(); InterlockedExchange(&s_vopen, on); fprintf(stderr, "[GPU11] video settings %s\n", on ? "open" : "closed"); fflush(stderr); }
void lotd_vmenu_key(int vk, int down) { if (vk == VK_F9) { if (down) { s_vptr = 1; v_toggle(!s_vopen); } return; }
    { static uint8_t held[256]; int rep = down && vk < 0xE0 && held[vk & 255]; held[vk & 255] = (uint8_t)down; if (down && vk != 1 && !s_vcap) s_vptr = vk >= 0xE0; v_push(vk, down ? rep ? 3 : 1 : 0); } }
void lotd_vmenu_mouse(int dx, int dy) { InterlockedExchangeAdd(&s_vmx, dx); InterlockedExchangeAdd(&s_vmy, dy); if (dx || dy) s_vptr = 1; }
/* the pad's report, before the game sees it: both sticks pressed open and close the menu; while it is open the game gets a pad at rest */
void lotd_vmenu_pad(uint8_t *o)
{
    static uint32_t was; static ULONGLONG again; static int both; uint32_t b = 0, n; int i; int16_t ax[2]; ULONGLONG t = GetTickCount64();
    static const int vk[10] = { 38, 40, 37, 39, 13, 27, 'R', 'Q', 'E', 27 };
    memcpy(ax, o + 12, 4);
    if ((o[2] & 0xC0) == 0xC0) { if (!both) { both = 1; lotd_use(1); s_vptr = 0; v_toggle(!s_vopen); s_vdrain = 1; } } else both = 0;
    if (!s_vopen && !s_vdrain) { was = 0; return; }
    if ((o[2] & 1) || ax[1] > 18000) b |= 1; if ((o[2] & 2) || ax[1] < -18000) b |= 2; if ((o[2] & 4) || ax[0] < -18000) b |= 4; if ((o[2] & 8) || ax[0] > 18000) b |= 8;
    if (o[4] > 60) b |= 16; if (o[5] > 60) b |= 32; if (o[7] > 60) b |= 64; if (o[9] > 60 || o[10] > 60) b |= 128; if (o[8] > 60 || o[11] > 60) b |= 256; if (o[2] & 0x10) b |= 512;
    if (s_vcap) {               /* a button is being chosen: the first new one is it */
        static uint32_t held = 0xFFFF; static LONG cap; uint32_t a = o[2]; for (i = 0; i < 8; i++) if (o[4 + i] > 90) a |= 256u << i; if (cap != s_evw) { cap = s_evw; held = a; }
        n = a & ~held; held = a; if (n && s_vcap == 2) { for (i = 0; !(n >> i & 1); i++) ; v_push(i, 5); s_vcap = 3; } else if (n && s_vcap == 1 && (n & 512)) v_push(27, 1);
        was = b; again = t + 400; s_vdrain = 1; memset(o + 2, 0, 18); return;
    }
    if (s_vopen) {
        n = b & ~was; if (n) again = t + 380; else if ((b & 15) && t >= again) { n = b & 15; again = t + 70; }
        for (i = 0; i < 10; i++) if (n >> i & 1) { lotd_use(1); s_vptr = 0; v_push(vk[i], 1); }
        s_vdrain = 1;
    } else if (!b && !both) s_vdrain = 0;                       /* the press that closed the menu is not one for the game */
    was = b; memset(o + 2, 0, 18);
}

/* ---- drawing: a picture in memory, one unit = one dot at 2160 lines ------- */
typedef struct { int w, h; float k; uint32_t *px; HDC dc; HBITMAP bm; } Cv;
static int cv_new(Cv *c, float w, float h, float k)
{
    BITMAPINFO bi; memset(c, 0, sizeof *c); c->k = k; c->w = (int)(w * k + .5f); c->h = (int)(h * k + .5f); memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = c->w; bi.bmiHeader.biHeight = -c->h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    c->dc = CreateCompatibleDC(NULL); c->bm = CreateDIBSection(c->dc, &bi, DIB_RGB_COLORS, (void **)&c->px, NULL, 0); if (!c->bm || !c->px) { DeleteDC(c->dc); return 0; }
    SelectObject(c->dc, c->bm); SetBkMode(c->dc, TRANSPARENT); return 1;
}
static ID3D11ShaderResourceView *cv_done(Cv *c, float r, int alpha)      /* rounded corners, even see-through */
{
    ID3D11ShaderResourceView *v; int x, y; float R = r * c->k; GdiFlush();
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        uint32_t *p = &c->px[y * c->w + x], q = *p; float a = 1; if ((x < R || x >= c->w - R) && (y < R || y >= c->h - R)) a = f_in(f_box(x + .5f, y + .5f, c->w / 2.f, c->h / 2.f, c->w / 2.f, c->h / 2.f, R));
        *p = (q >> 16 & 255) | (q & 0xFF00) | (q & 255) << 16 | (uint32_t)(alpha * a + .5f) << 24;
    }
    v = ov_make(c->px, c->w, c->h); DeleteDC(c->dc); DeleteObject(c->bm); return v;
}
static void cv_rr(Cv *c, float x, float y, float w, float h, float r, uint32_t rgb)         /* rounded box */
{
    int X, Y, x0, x1, y0, y1; GdiFlush(); x *= c->k; y *= c->k; w *= c->k; h *= c->k; r *= c->k; x0 = (int)x - 1; y0 = (int)y - 1; x1 = (int)(x + w) + 2; y1 = (int)(y + h) + 2;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > c->w) x1 = c->w; if (y1 > c->h) y1 = c->h;
    for (Y = y0; Y < y1; Y++) for (X = x0; X < x1; X++) { float a = f_in(f_box(X + .5f, Y + .5f, x + w / 2, y + h / 2, w / 2, h / 2, r)); uint32_t *p = &c->px[Y * c->w + X], q = *p, o = 0; int s; if (a <= 0) continue;
        for (s = 0; s < 24; s += 8) o |= (uint32_t)((q >> s & 255) * (1 - a) + (rgb >> s & 255) * a + .5f) << s; *p = o; }
}
static void cv_chev(Cv *c, float x, float y, int dir, uint32_t rgb)      /* < or > */
{
    int X, Y; float k = c->k, d; GdiFlush();
    for (Y = (int)((y - 20) * k); Y < (y + 20) * k; Y++) for (X = (int)((x - 16) * k); X < (x + 16) * k; X++) { float fx = (X + .5f) / k - x, fy = (Y + .5f) / k - y, a; uint32_t *p, o = 0; int s; if (X < 0 || Y < 0 || X >= c->w || Y >= c->h) continue;
        d = f_line(fx, fy, 6.f * dir, 0, -6.f * dir, -12); a = f_line(fx, fy, 6.f * dir, 0, -6.f * dir, 12); if (a < d) d = a; a = f_in((d - 2.2f) * k); p = &c->px[Y * c->w + X]; for (s = 0; s < 24; s += 8) o |= (uint32_t)((*p >> s & 255) * (1 - a) + (rgb >> s & 255) * a + .5f) << s; *p = o; }
}
static float cv_text(Cv *c, const wchar_t *t, float x, float y, float w, float h, float size, int bold, uint32_t rgb, UINT how)     /* gives the width */
{
    static struct { int px, bold; HFONT f; } fo[16]; static int nf; int i, px = (int)(size * c->k + .5f); RECT r = { (LONG)(x * c->k + .5f), (LONG)(y * c->k + .5f), (LONG)((x + w) * c->k + .5f), (LONG)((y + h) * c->k + .5f) }; SIZE s = { 0, 0 };
    for (i = 0; i < nf && (fo[i].px != px || fo[i].bold != bold); i++) ;
    if (i == nf) { if (nf == 16) { i = 0; DeleteObject(fo[0].f); } else nf++; fo[i].px = px; fo[i].bold = bold; fo[i].f = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); }
    SelectObject(c->dc, fo[i].f); SetTextColor(c->dc, RGB(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255)); DrawTextW(c->dc, t, -1, &r, how | DT_NOPREFIX | (how & DT_WORDBREAK ? 0 : DT_SINGLELINE | DT_VCENTER)); GetTextExtentPoint32W(c->dc, t, (int)wcslen(t), &s);
    SelectObject(c->dc, GetStockObject(SYSTEM_FONT)); return s.cx / c->k;
}

/* ---- the menu ------------------------------------------------------------- */
#define PW 1500.f
#define PH 1520.f
#define PX 130.f
#define PY ((2160 - PH) / 2)
#define ROW0 300.f
#define ROWH 104.f
#define NROW 9
#define VX 860.f                /* the values' column */
#define VW 560.f
#define INK 0x12140F            /* ground */
#define ACC 0xB9CC3A            /* the yellow green of the game's own boxes */
static int s_vpage, s_vsel, s_vdirty = 1, s_vdrag = -1, s_vhz = 60; static float s_vpx = PX + VX, s_vpy = 1080; static ULONGLONG s_vsave; static ID3D11ShaderResourceView *s_vtex, *s_vfps; static float s_vk, s_rate;
static int s_vtop, s_vslot, s_vask; static ULONGLONG s_vtill, s_vaskt;
static int v_rows(void) { return k_first[s_vpage + 1] - k_first[s_vpage] + (s_vpage == 3 ? 18 : s_vpage == 4 ? 14 : 0); }
static int v_id(int r) { int n = k_first[s_vpage + 1] - k_first[s_vpage]; return r < n ? k_first[s_vpage] + r : (s_vpage == 3 ? KEY0 : PAD0) + r - n; }
static void v_see(void) { int m = v_rows() - NROW; if (s_vsel < s_vtop) s_vtop = s_vsel; if (s_vsel >= s_vtop + NROW) s_vtop = s_vsel - NROW + 1; if (s_vtop > m) s_vtop = m; if (s_vtop < 0) s_vtop = 0; }
static void v_page(int p) { s_vpage = p; s_vsel = s_vtop = s_vslot = s_vask = 0; s_vdirty = 1; }
static void v_choose(int id) { s_vask = 0; s_vtill = GetTickCount64() + 6000; s_vcap = id >= PAD0 ? 2 : 1; s_vdirty = 1; }

static void v_value(int i, wchar_t *o, int n)
{
    int v = s_v[i];
    switch (i) {
    case V_LIMIT: if (k_fps[v] < 0) swprintf(o, n, L"Unlocked"); else if (!k_fps[v]) swprintf(o, n, L"Monitor (%d)", s_vhz > 160 ? 160 : s_vhz); else swprintf(o, n, L"%d", k_fps[v]); break;
    case V_AA: swprintf(o, n, L"%ls", k_mode[v]); break; case V_SHAPE: swprintf(o, n, L"%ls", k_shape[v]); break; case V_TEX: swprintf(o, n, L"%ls", k_tex[s_npak ? v : 0]); break; case V_ANISO: swprintf(o, n, L"%ls", k_ani[v]); break;
    case V_FOV: swprintf(o, n, L"%.0f\x00B0", 2 * atanf(tanf((lotd_base_fov() + v) * 0.0087266f) * s_wide) * 57.29578f); break;
    case V_MSENS: case V_PSENS: swprintf(o, n, L"%.2f", v / 100.f); break; case V_PDEAD: swprintf(o, n, L"%d %%", v); break;
    default: swprintf(o, n, L"%d", v);
    }
}
static float s_vtab[6];
static void v_draw(float k)
{
    Cv c; int i, n = v_rows(), dev = lotd_prompts(); float x; wchar_t b[64]; static const wchar_t *const keyR[3] = { L"R", L"Y", L"Triangle" }, *const keyB[3] = { L"Esc", L"B", L"Circle" };
    if (!cv_new(&c, PW, PH, k)) return;
    cv_rr(&c, -4, -4, PW + 8, PH + 8, 0, INK);
    cv_text(&c, L"Settings", 70, 52, 600, 90, 66, 1, 0xF4F5EE, DT_LEFT);
    for (i = 0, x = 74; i < 5; i++) { float w = cv_text(&c, k_page[i], x, 172, 400, 60, 40, s_vpage == i, s_vpage == i ? 0xF4F5EE : 0x858A7C, DT_LEFT); if (s_vpage == i) cv_rr(&c, x, 238, w, 5, 2.5f, ACC); s_vtab[i] = x - 28; x += w + 56; s_vtab[i + 1] = x - 28; }
    if (n > NROW) { float h = NROW * ROWH - 8; cv_rr(&c, PW - 26, ROW0, 6, h, 3, 0x262A20); cv_rr(&c, PW - 26, ROW0 + h * s_vtop / n, 6, h * NROW / n, 3, 0x858A7C); }
    for (i = 0; i < n && i < NROW; i++) {
        int id = v_id(i + s_vtop), on = i + s_vtop == s_vsel, kind = v_kind(id), v = id < V_ALL ? s_v[id] : 0; float y = ROW0 + i * ROWH, m = y + ROWH / 2 - 4; uint32_t ink = on ? 0xFFFFFF : 0xC4C8BC;
        if (on) cv_rr(&c, 40, y, PW - 80, ROWH - 8, 18, 0x262A20);
        cv_text(&c, id >= PAD0 ? k_pname[id - PAD0] : id >= KEY0 ? k_kname[id - KEY0] : k_v[id].name, 74, y, 760, ROWH - 8, 40, 0, ink, DT_LEFT);
        if (kind == 0) { cv_rr(&c, VX + VW - 100, m - 26, 100, 52, 26, v ? ACC : 0x4A4F44); cv_rr(&c, VX + VW - 100 + (v ? 52 : 4), m - 22, 44, 44, 22, v ? 0x12140F : 0xC4C8BC); }
        else if (kind == 1) { v_value(id, b, 64); cv_text(&c, b, VX + 50, y, VW - 100, ROWH - 8, 40, 0, ink, DT_CENTER); cv_chev(&c, VX + 20, m, -1, v > v_min(id) ? on ? ACC : 0x858A7C : 0x3A3E35); cv_chev(&c, VX + VW - 14, m, 1, v < v_max(id) ? on ? ACC : 0x858A7C : 0x3A3E35); }
        else if (kind == 3) {                                       /* one box for the pad, two for the keys */
            int s, ns = id >= PAD0 ? 1 : 2; float w = (VW - 16 * (ns - 1)) / ns;
            for (s = 0; s < ns; s++) { char t[40]; int sel = on && (ns == 1 || s == s_vslot), key = ns == 1 ? 1 : lotd_bind_get(id - KEY0, s); float bx = VX + s * (w + 16);
                if (sel) cv_rr(&c, bx - 3, y + 9, w + 6, ROWH - 26, 15, ACC); cv_rr(&c, bx, y + 12, w, ROWH - 32, 12, sel && s_vcap ? 0x4A5220 : on ? 0x3A3F33 : 0x20231B);
                if (sel && s_vcap) snprintf(t, sizeof t, ns == 1 ? "Press a button" : "Press a key"); else if (ns == 1) snprintf(t, sizeof t, "%s", lotd_btn_label(lotd_pad_get(k_pfn[id - PAD0]), dev == 2)); else if (key) lotd_key_label(key, t, sizeof t); else t[0] = 0;
                swprintf(b, 64, L"%hs", t); cv_text(&c, b, bx, y, w, ROWH - 8, 36, 0, ink, DT_CENTER); }
        }
        else { float f = (float)(v - v_min(id)) / (v_max(id) - v_min(id)), w = VW - 150; cv_rr(&c, VX, m - 4, w, 8, 4, 0x4A4F44); if (f > 0) cv_rr(&c, VX, m - 4, w * f, 8, 4, on ? ACC : 0x9AA55A); cv_rr(&c, VX + w * f - 16, m - 16, 32, 32, 16, on ? 0xFFFFFF : 0xC4C8BC); v_value(id, b, 64); cv_text(&c, b, VX + VW - 130, y, 130, ROWH - 8, 40, 0, ink, DT_RIGHT); }
    }
    cv_rr(&c, 70, PH - 268, PW - 140, 2, 0, 0x33372D);
    { int id = v_id(s_vsel); const wchar_t *h = id < V_ALL ? k_v[id].help : s_vcap == 2 ? L"Press the button you want. Esc on the keyboard cancels." : s_vcap ? L"Press the key or mouse button you want, or turn the wheel. Esc cancels." :
        id >= PAD0 ? L"Choose it, then press the new button. If it already has a job, the two swap. Menus always use the standard buttons." : L"Choose a box, then press the new key. If it already has a job, the two swap. Delete empties a box.";
    cv_text(&c, h, 74, PH - 244, PW - 148, 100, 34, 0, 0xA5AA9C, DT_LEFT | DT_WORDBREAK); }
    x = 74; x += cv_text(&c, keyR[dev], x, PH - 104, 300, 60, 32, 1, 0xF4F5EE, DT_LEFT) + 14; cv_text(&c, s_vask ? L"Press again to reset this page" : L"Reset page", x, PH - 104, 600, 60, 32, 0, s_vask ? ACC : 0x858A7C, DT_LEFT);
    { float w = cv_text(&c, L"Close", VX, PH - 104, VW, 60, 32, 0, 0x858A7C, DT_RIGHT); cv_text(&c, keyB[dev], VX, PH - 104, VW - w - 14, 60, 32, 1, 0xF4F5EE, DT_RIGHT); }
    REL(s_vtex); s_vtex = cv_done(&c, 28, 240); s_vk = k; s_vdirty = 0;
}

static void v_apply(int id)
{
    int i; s_vdirty = 1; s_vsave = GetTickCount64() + 700;
    if (id >= V_N) { lotd_opt(id - V_N, 1, s_v[id]); return; }
    switch (id) {
    case V_WINDOW: PostMessageA(s_hwnd, WM_APP + 9, s_v[id], 0); break;
    case V_SYNC: case V_LIMIT: s_cap = -1; s_limit_set = 1; break;
    case V_SHAPE: case V_AA: InterlockedExchange(&s_aa_next, s_v[V_AA]); break;
    case V_TEX: for (i = 0; i < 4096; i++) { Tex *e; for (e = s_tex[i]; e; e = e->next) e->fp ^= 1; } break;      /* made again at their next use */
    }
}
static void v_set(int id, int v) { int lo = v_min(id), hi = v_max(id); if (id == V_TEX && !s_npak) return;       /* no textures.pak: nothing to choose */
    v = v < lo ? lo : v > hi ? hi : v; if (v != s_v[id]) { s_v[id] = v; v_apply(id); } }
static void v_step(int id, int d) { int k = v_kind(id); if (k == 0) v_set(id, !s_v[id]); else v_set(id, s_v[id] + d * (k == 2 && id != V_FOV && id != V_PDEAD ? 5 : 1)); }

static void v_mouse(int press)              /* s_vpx, s_vpy: the pointer in units of a 2160-line screen */
{
    float x = s_vpx - PX, y = s_vpy - PY; int i, r = (int)floorf((y - ROW0) / ROWH), id; if (s_vcap) return;
    if (s_vdrag >= 0) { id = s_vdrag; { float f = (x - VX) / (VW - 150); v_set(id, (int)floorf(v_min(id) + f * (v_max(id) - v_min(id)) + .5f)); } return; }
    if (x < 0 || y < 0 || x > PW || y > PH) return;
    if (r >= 0 && r < NROW && r + s_vtop < v_rows() && y >= ROW0) {
        r += s_vtop; if (s_vsel != r) s_vsel = r, s_vdirty = 1; id = v_id(r);
        if (id >= KEY0 && id < PAD0) { i = x > VX + VW / 2; if (i != s_vslot) s_vslot = i, s_vdirty = 1; }
        if (!press) return; if (id >= KEY0) { if (x > VX - 20) v_choose(id); return; }
        if (v_kind(id) == 2) { if (x > VX - 30 && x < VX + VW - 130) { s_vdrag = id; v_mouse(0); } }
        else if (v_kind(id) == 0) v_step(id, 1);
        else if (x > VX - 20 && x < VX + VW / 2 - 100) v_step(id, -1); else if (x > VX + VW / 2 + 100) v_step(id, 1); else v_set(id, s_v[id] < v_max(id) ? s_v[id] + 1 : v_min(id));
        return;
    }
    if (!press) return;
    if (y > 160 && y < 260) for (i = 0; i < 5; i++) if (x >= s_vtab[i] && x < s_vtab[i + 1] && s_vpage != i) { v_page(i); break; }
    if (y > PH - 120) { if (x < (s_vask ? 640 : 420)) v_push('R', 1); else if (x > PW - 320) v_push(27, 1); }
}
static void v_update(void)                  /* once a picture */
{
    static LONG at; static int dev = -1, hold = -1; LONG mx = InterlockedExchange(&s_vmx, 0), my = InterlockedExchange(&s_vmy, 0); int i, id; extern float lotd_mouse_speed(void);
    { static ULONGLONG t0; static uint32_t n; static int hz; ULONGLONG t = GetTickCount64(); n++; if (t - t0 >= 500) { if (t0) s_rate = n * 1000.f / (t - t0); t0 = t; n = 0; hz = 0; if (s_v[V_FPS]) { Cv c; wchar_t b[16]; if (cv_new(&c, 170, 72, s_ow && s_oh ? s_oh / 2160.f : 1)) { swprintf(b, 16, L"%.0f", s_rate); cv_rr(&c, -4, -4, 180, 80, 0, INK); cv_text(&c, b, 0, 0, 170, 70, 42, 1, ACC, DT_CENTER); REL(s_vfps); s_vfps = cv_done(&c, 16, 190); } } } (void)hz; }
    if (s_vsave && (!s_vopen || (GetTickCount64() > s_vsave && s_vdrag < 0))) { s_vsave = 0; v_save(); }
    if (!s_vopen) { at = s_evw; s_vdrag = -1; dev = -1; s_vcap = 0; s_vask = 0; return; }
    for (i = V_N; i < V_ALL; i++) if (s_v[i] != lotd_opt(i - V_N, 0, 0)) { s_v[i] = lotd_opt(i - V_N, 0, 0); s_vdirty = 1; }
    if (s_vcap && GetTickCount64() > s_vtill) { s_vcap = 0; s_vdirty = 1; } if (s_vask && GetTickCount64() > s_vaskt) { s_vask = 0; s_vdirty = 1; }
    if (dev != lotd_prompts()) { dev = lotd_prompts(); s_vdirty = 1; }
    if (mx || my) { float k = 1.8f * lotd_mouse_speed(); s_vpx += mx * k; s_vpy += my * k; if (s_vpx < 0) s_vpx = 0; if (s_vpx > 2880 * s_wide - 1) s_vpx = 2880 * s_wide - 1; if (s_vpy < 0) s_vpy = 0; if (s_vpy > 2159) s_vpy = 2159; v_mouse(0); }
    if (s_evw - at > 60) at = s_evw - 60;
    while (at != s_evw && s_vopen) {
        int e = s_evq[at++ & 63], vk = e & 255; if (!(e & 256)) { if (vk == 1) s_vdrag = -1; continue; }
        id = v_id(s_vsel);
        if (s_vcap) {
            if ((e >> 8) == 3) continue;                    /* the key that chose the box, still held */
            if ((e >> 8) == 5) { if (id >= PAD0) lotd_pad_set(k_pfn[id - PAD0], vk); }
            else if (vk == 27) ; else if (s_vcap != 1 || vk == VK_F9 || vk == VK_F11 || vk == 0x5B || vk == 0x5C) continue;
            else { lotd_bind_set(id - KEY0, s_vslot, vk); if (!lotd_bind_get(id - KEY0, s_vslot)) s_vslot = 0; }
            s_vcap = 0; hold = vk; s_vdirty = 1; s_vsave = GetTickCount64() + 300; continue;
        }
        if ((e >> 8) == 5 || ((e >> 8) == 3 && vk == hold)) continue; hold = -1; if (vk != 'R') { if (s_vask) s_vdirty = 1; if (vk != 1) s_vask = 0; }
        if (id >= KEY0) {
            if (vk == 37 || vk == 'A' || vk == 39 || vk == 'D') { if (id < PAD0) { s_vslot = vk == 39 || vk == 'D'; s_vdirty = 1; } continue; }
            if (vk == 13 || vk == 32) { if ((e >> 8) == 1) v_choose(id); continue; }
            if (vk == 8 || vk == 46) { if (id < PAD0) { lotd_bind_set(id - KEY0, s_vslot, 0); s_vdirty = 1; s_vsave = GetTickCount64() + 300; } continue; }
        }
        if ((vk == 0xE0 || vk == 0xE1) && v_rows() > NROW) { s_vtop += vk == 0xE0 ? -1 : 1; if (s_vtop > v_rows() - NROW) s_vtop = v_rows() - NROW; if (s_vtop < 0) s_vtop = 0; if (s_vsel < s_vtop) s_vsel = s_vtop; if (s_vsel >= s_vtop + NROW) s_vsel = s_vtop + NROW - 1; s_vdirty = 1; v_mouse(0); continue; }
        switch (vk) {
        case 1: v_mouse(1); break;
        case 2: case 27: v_toggle(0); break;
        case 38: case 'W': s_vsel = (s_vsel + v_rows() - 1) % v_rows(); v_see(); s_vdirty = 1; break;
        case 40: case 'S': s_vsel = (s_vsel + 1) % v_rows(); v_see(); s_vdirty = 1; break;
        case 37: case 'A': case 0xE1: v_step(id, -1); break;
        case 39: case 'D': case 0xE0: v_step(id, 1); break;
        case 13: case 32: if (v_kind(id) == 1) v_set(id, s_v[id] < v_max(id) ? s_v[id] + 1 : v_min(id)); else if (!v_kind(id)) v_step(id, 1); break;
        case 'Q': v_page((s_vpage + 4) % 5); break;
        case 'E': case 9: v_page((s_vpage + 1) % 5); break;
        case 8: v_set(id, k_def[id]); break;
        case 'R': if ((e >> 8) == 3) break; s_vdirty = 1; if (!s_vask) { s_vask = 1; s_vaskt = GetTickCount64() + 4000; break; } s_vask = 0; if (s_vpage == 3) for (i = 0; i < 18; i++) lotd_bind_reset(i); if (s_vpage == 4) lotd_pad_reset(); s_vsave = GetTickCount64() + 300;
            for (i = k_first[s_vpage]; i < k_first[s_vpage + 1]; i++) v_set(i, k_def[i]); break;
        }
    }
}
/* over the finished picture; p: where it goes */
static void v_show(const D3D11_VIEWPORT *p, ID3D11ShaderResourceView *ptr)
{
    float k = p->Height / 2160;
    if (s_v[V_FPS] && s_vfps) ov_draw(s_vfps, p->TopLeftX + p->Width - 210 * k, p->TopLeftY + 40 * k, 170 * k, 72 * k);
    if (!s_vopen) return;
    if (s_vdirty || fabsf(k - s_vk) > 1e-4f) v_draw(k);
    ov_draw(s_vtex, floorf(p->TopLeftX + PX * k), floorf(p->TopLeftY + PY * k), floorf(PW * k + .5f), floorf(PH * k + .5f));
    if (s_vptr) ov_draw(ptr, p->TopLeftX + (s_vpx - 4.5f) * k, p->TopLeftY + (s_vpy - 4.5f) * k, 144 * k, 144 * k);
}
