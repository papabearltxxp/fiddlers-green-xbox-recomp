/*
 * Modern controls for the translated game.
 *
 * Camera: the game's own script (XBoxPlayerInput.PlayerInput) ignores 40 % of
 * the stick, treats the two axes apart and speeds the turn up once per frame,
 * so its feel changes with the frame rate. lotd_look_begin runs just before
 * that script and hands over the finished turn instead: round dead zone, soft
 * curve, short inertia, everything by the clock. Mouse movement goes the same
 * way, one count = one fixed angle, no smoothing. The script's limits and
 * speed-up are switched off through its own variables; view limits, zoom,
 * cut-scenes and the game's inverted-look option keep working.
 *
 * Keyboard: keys are laid into the pad the game has just read (lotd_pad), so
 * every screen that knows the pad knows the keyboard.
 *
 * Settings: Controls.ini beside the exe, written with its defaults when missing.
 */
#include <windows.h>
#include <xinput.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp/gen/recomp_types.h"

extern uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
#undef ebx
#undef ecx
#undef edx
#undef esi
#undef edi
#undef esp

/* ---- settings ---------------------------------------------------------- */
enum { K_FWD, K_BACK, K_LEFT, K_RIGHT, K_FIRE, K_ALT, K_AIM, K_ACTION, K_RELOAD, K_JUMP, K_RUN, K_DUCK, K_MELEE, K_GRENADE, K_PGUN, K_NGUN, K_GOALS, K_PAUSE, K_N };
static const struct { const char *name, *def; } k_act[K_N] = {
    {"Forward", "W"}, {"Backward", "S"}, {"Left", "A"}, {"Right", "D"}, {"Fire", "MouseLeft"}, {"AltFire", "V, MouseMiddle"}, {"Aim", "MouseRight"},
    {"Action", "E, F"}, {"Reload", "R"}, {"Jump", "Space"}, {"Run", "Shift"}, {"Crouch", "Ctrl, C"}, {"NextMelee", "1"}, {"NextGrenade", "3, G"},
    {"PreviousGun", "Q, WheelUp"}, {"NextGun", "2, WheelDown"}, {"Objectives", "Tab"}, {"Pause", "Escape, P"} };
static uint16_t s_bind[K_N][4];
static float s_yaw = 190, s_pitch = 125, s_dead = 0.09f, s_ease = 0.045f, s_boost = 65, s_stick = 1, s_mouse = 1; static int s_minv, s_ready, s_hold = 1, s_guns;
static char s_ini[MAX_PATH];

static int key_code(const char *n)
{
    static const struct { const char *n; int k; } t[] = { {"MouseLeft", 1}, {"MouseRight", 2}, {"MouseMiddle", 4}, {"Mouse4", 5}, {"Mouse5", 6}, {"WheelUp", 0xE0}, {"WheelDown", 0xE1},
        {"Space", 32}, {"Shift", 16}, {"Ctrl", 17}, {"Alt", 18}, {"Tab", 9}, {"Escape", 27}, {"Enter", 13}, {"Backspace", 8}, {"Up", 38}, {"Down", 40}, {"Left", 37}, {"Right", 39},
        {"Insert", 45}, {"Delete", 46}, {"Home", 36}, {"End", 35}, {"CapsLock", 20} };
    int i;
    if (n[0] && !n[1]) return toupper((unsigned char)n[0]);
    for (i = 0; i < (int)(sizeof t / sizeof *t); i++) if (!_stricmp(n, t[i].n)) return t[i].k;
    if ((n[0] == 'F' || n[0] == 'f') && atoi(n + 1) >= 1 && atoi(n + 1) <= 12) return 0x6F + atoi(n + 1);
    if (!_strnicmp(n, "Key", 3) && atoi(n + 3) > 0 && atoi(n + 3) < 256) return atoi(n + 3);
    return 0;
}
static void key_name(int k, char *o, int n)             /* the same, the other way round */
{
    static const int t[] = { 1, 2, 4, 5, 6, 0xE0, 0xE1, 32, 16, 17, 18, 9, 27, 13, 8, 38, 40, 37, 39, 45, 46, 36, 35, 20 };
    static const char *const s[] = { "MouseLeft", "MouseRight", "MouseMiddle", "Mouse4", "Mouse5", "WheelUp", "WheelDown", "Space", "Shift", "Ctrl", "Alt", "Tab", "Escape", "Enter", "Backspace", "Up", "Down", "Left", "Right", "Insert", "Delete", "Home", "End", "CapsLock" }; int i;
    for (i = 0; i < 24; i++) if (t[i] == k) { snprintf(o, n, "%s", s[i]); return; }
    if ((k >= '0' && k <= '9') || (k >= 'A' && k <= 'Z')) snprintf(o, n, "%c", k); else if (k >= 0x70 && k <= 0x7B) snprintf(o, n, "F%d", k - 0x6F); else snprintf(o, n, "Key%d", k);
}
/* The pad's 16 buttons: 0-7 as the bits of wButtons (up down left right start back, left and right stick), 8-15 as the bytes after it
 * (A B X Y, right and left shoulder, triggers). s_pmap[what the game calls it] = the button the player presses for it. */
static const char *const k_btn[16] = { "Up", "Down", "Left", "Right", "Start", "Back", "LeftStick", "RightStick", "A", "B", "X", "Y", "RB", "LB", "LT", "RT" };
static const char *const k_pact[16] = { "NextMelee", "NextGrenade", "PreviousGun", "NextGun", "Pause", "Objectives", "Crouch", "Aim", "Jump", "AltFire", "Action", "Reload", "Unused1", "Unused2", "Run", "Fire" };
static uint8_t s_pmap[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }; static int s_swap;

static float num(const char *sec, const char *k, float d) { char b[64]; GetPrivateProfileStringA(sec, k, "", b, sizeof b, s_ini); return b[0] ? (float)atof(b) : d; }

void lotd_controls_load(void)
{
    char b[256], *p, *e; int i, n; FILE *f;
    if (s_ready) return; s_ready = 1;
    GetFullPathNameA("Controls.ini", sizeof s_ini, s_ini, NULL);
    if (GetFileAttributesA(s_ini) == INVALID_FILE_ATTRIBUTES && (f = fopen(s_ini, "w"))) {
        fprintf(f, "; Controls of Land of the Dead. Change with Notepad, then start the game again. Delete this file for the defaults.\n\n"
                   "[Mouse]\n; Page Up / Page Down change this in the game as well\nSensitivity=1.00\nInvertY=0\n; 1 = aim while the button is held, 0 = one click on, one click off\nHoldToAim=1\n\n"
                   "[Stick]\n; TurnSpeed and LookSpeed: degrees a second with the stick fully pushed\nSensitivity=1.00\nTurnSpeed=190\nLookSpeed=125\n"
                   "; extra turn speed while the stick is held at the edge\nEdgeBoost=65\n; part of the way that is ignored in the middle (0.09 = 9 %%)\nDeadZone=0.09\n; softness of starting and stopping in seconds, 0 = none\nSoftness=0.045\n\n"
                   "[Keys]\n; MouseLeft MouseRight MouseMiddle Mouse4 Mouse5 WheelUp WheelDown Space Shift Ctrl Alt Tab ... up to 4 each\n");
        for (i = 0; i < K_N; i++) fprintf(f, "%s=%s\n", k_act[i].name, k_act[i].def);
        fclose(f);
    }
    s_mouse = num("Mouse", "Sensitivity", 1); s_minv = num("Mouse", "InvertY", 0) != 0; s_hold = num("Mouse", "HoldToAim", 1) != 0; s_guns = getenv("LOTD_TEST_GUNS") != NULL; s_stick = num("Stick", "Sensitivity", 1); s_yaw = num("Stick", "TurnSpeed", 190); s_pitch = num("Stick", "LookSpeed", 125);
    s_swap = num("Stick", "SwapSticks", 0) != 0; s_boost = num("Stick", "EdgeBoost", 65); s_dead = num("Stick", "DeadZone", 0.09f); s_ease = num("Stick", "Softness", 0.045f);
    if (s_dead < 0) s_dead = 0; if (s_dead > 0.5f) s_dead = 0.5f; if (s_ease < 0) s_ease = 0; if (s_ease > 0.5f) s_ease = 0.5f;
    {   uint8_t m[16]; int j, used = 0;
        for (i = 0; i < 16; i++) { GetPrivateProfileStringA("Pad", k_pact[i], k_btn[i], b, sizeof b, s_ini); m[i] = (uint8_t)i; for (j = 0; j < 16; j++) if (!_stricmp(b, k_btn[j])) m[i] = (uint8_t)j; used |= 1 << m[i]; }
        if (used == 0xFFFF) memcpy(s_pmap, m, 16); else fprintf(stderr, "[INPUT] Controls.ini: a pad button is used twice, the usual ones stay\n");
    }
    for (i = 0; i < K_N; i++) {
        GetPrivateProfileStringA("Keys", k_act[i].name, k_act[i].def, b, sizeof b, s_ini);
        for (n = 0, p = strtok(b, ","); p && n < 4; p = strtok(NULL, ",")) {
            while (*p == ' ') p++; e = p + strlen(p); while (e > p && e[-1] == ' ') *--e = 0;
            if ((s_bind[i][n] = (uint16_t)key_code(p))) n++; else if (*p && _stricmp(p, "None")) fprintf(stderr, "[INPUT] Controls.ini: key \"%s\" for %s not known\n", p, k_act[i].name);
        }
    }
}

/* ---- the Controls pages of the F9 menu ------------------------------------ */
static volatile LONG s_kchg;
static int bound(int k) { int a, i; for (a = 0; a < K_N; a++) for (i = 0; i < 4; i++) if (s_bind[a][i] == k) return 1; return 0; }
int lotd_bind_get(int a, int slot) { return s_bind[a][slot]; }
/* a key belongs to one action only: whoever had it gets the one that was here */
void lotd_bind_set(int a, int slot, int k)
{
    int b, i, old = s_bind[a][slot]; if (k == old) return;
    if (k) for (b = 0; b < K_N; b++) for (i = 0; i < 4; i++) if (s_bind[b][i] == k) s_bind[b][i] = (uint16_t)(b == a ? 0 : old);
    s_bind[a][slot] = (uint16_t)k;
    for (b = 0; b < K_N; b++) if (!s_bind[b][0]) { s_bind[b][0] = s_bind[b][1]; s_bind[b][1] = s_bind[b][2]; s_bind[b][2] = s_bind[b][3]; s_bind[b][3] = 0; }
    s_kchg = 1;
}
void lotd_bind_reset(int a) { char b[64], *p; int n = 0; memset(s_bind[a], 0, sizeof s_bind[a]); snprintf(b, sizeof b, "%s", k_act[a].def); for (p = strtok(b, ", "); p && n < 4; p = strtok(NULL, ", ")) s_bind[a][n++] = (uint16_t)key_code(p); s_kchg = 1; }
int lotd_pad_get(int f) { return s_pmap[f]; }
void lotd_pad_set(int f, int btn) { int i; for (i = 0; i < 16; i++) if (s_pmap[i] == btn) { s_pmap[i] = s_pmap[f]; s_pmap[f] = (uint8_t)btn; s_kchg = 1; return; } }
void lotd_pad_reset(void) { int i; for (i = 0; i < 16; i++) s_pmap[i] = (uint8_t)i; s_kchg = 1; }
/* 0 mouse speed, 1 mouse up/down turned round, 2 hold to aim, 3 stick speed, 4 dead zone, 5 sticks swapped; whole numbers, speeds and zone in % */
int lotd_opt(int id, int set, int v)
{
    if (set) { switch (id) { case 0: s_mouse = v / 100.f; break; case 1: s_minv = v; break; case 2: s_hold = v; break; case 3: s_stick = v / 100.f; break; case 4: s_dead = v / 100.f; break; case 5: s_swap = v; } s_kchg = 1; }
    switch (id) { case 0: return (int)(s_mouse * 100 + .5f); case 1: return s_minv; case 2: return s_hold; case 3: return (int)(s_stick * 100 + .5f); case 4: return (int)(s_dead * 100 + .5f); default: return s_swap; }
}
void lotd_controls_save(void)
{
    char b[160]; int a, i, n; if (!s_ready || !s_kchg) return; s_kchg = 0;
#define PUTF(sec, key, f, v) (snprintf(b, sizeof b, f, v), WritePrivateProfileStringA(sec, key, b, s_ini))
    PUTF("Mouse", "Sensitivity", "%.2f", s_mouse); PUTF("Mouse", "InvertY", "%d", s_minv); PUTF("Mouse", "HoldToAim", "%d", s_hold); PUTF("Stick", "Sensitivity", "%.2f", s_stick); PUTF("Stick", "DeadZone", "%.2f", s_dead); PUTF("Stick", "SwapSticks", "%d", s_swap);
    for (a = 0; a < K_N; a++) { for (i = n = 0, b[0] = 0; i < 4; i++) if (s_bind[a][i]) { if (n) n += snprintf(b + n, sizeof b - n, ", "); key_name(s_bind[a][i], b + n, (int)sizeof b - n); n = (int)strlen(b); } WritePrivateProfileStringA("Keys", k_act[a].name, n ? b : "None", s_ini); }
    for (i = 0; i < 16; i++) WritePrivateProfileStringA("Pad", k_pact[i], k_btn[s_pmap[i]], s_ini);
}

/* ---- what the player is using ------------------------------------------- */
/* 0 keyboard and mouse, 1 Xbox pad, 2 PlayStation pad: whatever was touched last. The button prompts follow it. The game starts itself
 * anew for every level, so the answer goes along in the environment. */
extern volatile long xbox_pad_sony;         /* dualsense.c */
static volatile LONG s_use = -1;
static void use(int pad)
{
    static int ps = -1; int v; if (ps < 0) ps = getenv("LOTD_TEST_PS") != NULL; v = pad ? xbox_pad_sony || ps ? 2 : 1 : 0; if (v == s_use) return;
    s_use = v; SetEnvironmentVariableA("LOTD_PROMPTS", v == 2 ? "2" : v ? "1" : "0"); fprintf(stderr, "[INPUT] prompts: %s\n", v == 2 ? "PlayStation pad" : v ? "Xbox pad" : "keyboard and mouse"); fflush(stderr);
}
int lotd_prompts(void) { return s_use > 0 ? s_use : 0; }
void lotd_use(int pad) { use(pad); }
extern int lotd_vmenu(void); extern void lotd_vmenu_key(int vk, int down); extern void lotd_vmenu_mouse(int dx, int dy);
static volatile LONG s_ign[256];            /* pressed in the F9 menu: not the game's until let go */
static float s_dfov = 85; float lotd_base_fov(void) { return s_dfov; }
static void mouse_moved(int d)              /* a hand on the mouse, not a table being bumped */
{
    static DWORD t0; static int sum; DWORD t = GetTickCount(); if (t - t0 > 400) { t0 = t; sum = 0; } sum += d; if (sum > 60) use(0);
}

/* ---- from the window --------------------------------------------------- */
static volatile LONG s_mx, s_my, s_wheel, s_down[256], s_hit[256], s_wait[256], s_curx = -1, s_cury = -1, s_menu; static volatile int s_active, s_arrow = 1; static volatile int s_hint = -1; static double s_hint_until, s_own_until; static volatile int s_own;
void lotd_key(int vk, int down)
{
    if (vk < 0 || vk > 255) return; if (down) use(0);
    if (vk == VK_LSHIFT || vk == VK_RSHIFT) vk = VK_SHIFT; if (vk == VK_LCONTROL || vk == VK_RCONTROL) vk = VK_CONTROL;
    if (lotd_vmenu()) { s_ign[vk] = down; lotd_vmenu_key(vk, down); return; }
    if (s_ign[vk]) { if (!down) s_ign[vk] = 0; return; }
    if (!down || !s_down[vk]) s_wait[vk] = 0;               /* let go, or pressed anew: counts again */
    if (down && !s_down[vk]) s_hit[vk] = 1;                 /* a tap shorter than a frame still counts */
    s_down[vk] = down;
    if (down && (vk == VK_PRIOR || vk == VK_NEXT) && s_ready && !bound(vk)) {
        char b[32]; s_mouse *= vk == VK_PRIOR ? 1.1f : 1 / 1.1f; if (s_mouse < 0.05f) s_mouse = 0.05f; if (s_mouse > 20) s_mouse = 20;
        snprintf(b, sizeof b, "%.2f", s_mouse); WritePrivateProfileStringA("Mouse", "Sensitivity", b, s_ini);
    }
}
void lotd_input_clear(void) { int i; for (i = 0; i < 256; i++) s_down[i] = s_hit[i] = s_wait[i] = 0; s_mx = s_my = s_wheel = 0; }
void lotd_focus(int on) { int i; s_active = on; if (!on) { lotd_input_clear(); for (i = 0; i < 256; i++) s_ign[i] = 0; } s_mx = s_my = s_wheel = 0; }
/* Does a real controller count? Only while one of our windows is in front, so that playing something else does not steer us. Tests press their own. */
int lotd_pad_here(void)
{
    static int test = -1, here = 1; HWND f; DWORD pid = 0;
    if (test < 0) { const char *e = getenv("RECOMP_PAD_LIVE"); test = e && *e; }
    if (test) return 0;
    if ((f = GetForegroundWindow()) != NULL) { GetWindowThreadProcessId(f, &pid); here = pid == GetCurrentProcessId(); }
    return here;
}
float lotd_mouse_speed(void) { return s_mouse; }
static void mouse_add(long x, long y) { mouse_moved(labs(x) + labs(y)); if (lotd_vmenu()) lotd_vmenu_mouse(x, y); else { InterlockedExchangeAdd(&s_mx, x); InterlockedExchangeAdd(&s_my, y); } }
void lotd_cursor(int x, int y) { s_curx = x; s_cury = y; }     /* pointer in the game's 640x480 */
int lotd_in_menu(void) { return s_menu; }
void lotd_raw(HRAWINPUT h)
{
    RAWINPUT r; UINT n = sizeof r; USHORT b;
    if (GetRawInputData(h, RID_INPUT, &r, &n, sizeof(RAWINPUTHEADER)) == (UINT)-1 || r.header.dwType != RIM_TYPEMOUSE || !s_active) return;
    if (!(r.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) mouse_add(r.data.mouse.lLastX, r.data.mouse.lLastY);
    b = r.data.mouse.usButtonFlags;
    if (b & RI_MOUSE_LEFT_BUTTON_DOWN) lotd_key(1, 1); if (b & RI_MOUSE_LEFT_BUTTON_UP) lotd_key(1, 0);
    if (b & RI_MOUSE_RIGHT_BUTTON_DOWN) lotd_key(2, 1); if (b & RI_MOUSE_RIGHT_BUTTON_UP) lotd_key(2, 0);
    if (b & RI_MOUSE_MIDDLE_BUTTON_DOWN) lotd_key(4, 1); if (b & RI_MOUSE_MIDDLE_BUTTON_UP) lotd_key(4, 0);
    if (b & RI_MOUSE_BUTTON_4_DOWN) lotd_key(5, 1); if (b & RI_MOUSE_BUTTON_4_UP) lotd_key(5, 0);
    if (b & RI_MOUSE_BUTTON_5_DOWN) lotd_key(6, 1); if (b & RI_MOUSE_BUTTON_5_UP) lotd_key(6, 0);
    if ((b & RI_MOUSE_WHEEL) && lotd_vmenu()) { use(0); lotd_vmenu_key((SHORT)r.data.mouse.usButtonData > 0 ? 0xE0 : 0xE1, 1); return; }
    if (b & RI_MOUSE_WHEEL) use(0), InterlockedExchangeAdd(&s_wheel, (SHORT)r.data.mouse.usButtonData);
}

/* ---- the engine's objects: fields by name -------------------------------- */
static int name_is(uint32_t idx, const char *w)
{
    uint32_t t = MEM32(0x54F358), e = t ? MEM32(t + idx * 4) : 0; int i;
    if (!e) return 0;
    for (i = 0; w[i]; i++) if (tolower(MEM16(e + 12 + i * 2)) != tolower((unsigned char)w[i])) return 0;
    return MEM16(e + 12 + i * 2) == 0;
}
static uint32_t s_noff = 0x20;          /* where an object keeps its name's number; checked in field() */
static int field(uint32_t obj, const char *w)
{
    static struct { uint32_t cls; const char *w; int off; } c[256]; static int n; uint32_t cls, k, f; int i, g, r = -1;
    if (!obj || !(cls = MEM32(obj + 0x24))) return -1;
    for (i = 0; i < n; i++) if (c[i].cls == cls && c[i].w == w) return c[i].off;
    for (k = cls, g = 0; k && r < 0 && g < 64; k = MEM32(k + 0x28), g++)
        for (f = MEM32(k + 0x3C), i = 0; f && i < 4000; f = MEM32(f + 0x2C), i++) if (name_is(MEM32(f + s_noff), w)) { r = (int)MEM32(f + 0x48); break; }
    if (n < 256) { c[n].cls = cls; c[n].w = w; c[n++].off = r; }
    fprintf(stderr, "[INPUT] field %s: %s%X\n", w, r < 0 ? "not found " : "+", r); fflush(stderr);
    return r;
}
#define F_(o, w) ((o) >= 0 ? MEMF(w + (o)) : 0)

/* ---- pad --------------------------------------------------------------- */
static float s_rx, s_ry; static LARGE_INTEGER s_t0, s_fq; static double s_wheel_t; static int s_wheel_d;
static double now(void) { LARGE_INTEGER n; if (!s_fq.QuadPart) { QueryPerformanceFrequency(&s_fq); QueryPerformanceCounter(&s_t0); } QueryPerformanceCounter(&n); return (double)(n.QuadPart - s_t0.QuadPart) / s_fq.QuadPart; }
static int held(int a) { int i, r = 0; for (i = 0; i < 4; i++) if (s_bind[a][i]) { int k = s_bind[a][i]; if (k == 0xE0) r |= s_wheel_d > 0; else if (k == 0xE1) r |= s_wheel_d < 0; else r |= (s_down[k] || s_hit[k]) && !(s_wait[k] && a > K_RIGHT && a != K_RUN && a != K_DUCK); } return r; }
static int16_t s16(float v) { v *= 32767; return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }

static float s_px = 320, s_py = 240;         /* the pointer, in the game's 640x480 */
static int title_page(uint32_t pg) { return pg && name_is(MEM32(MEM32(pg + 0x24) + s_noff), "XDOTZInitialScreen"); }
/* LOTD_MOUSE_LIVE=file, tests only: lines "dx dy ms" (even movement) or "button n ms" appended while the game runs */
static void mouse_live(void)
{
    static int on = -1; static char f[MAX_PATH]; static long at; static double t0, t1, sx, sy; static float dx, dy; static int btn; FILE *h; char b[64], w[16]; float x, y, ms; double t = now();
    if (on < 0) { const char *e = getenv("LOTD_MOUSE_LIVE"); on = e && *e; if (on) { snprintf(f, sizeof f, "%s", e); if ((h = fopen(f, "r"))) { fseek(h, 0, SEEK_END); at = ftell(h); fclose(h); } } }
    if (!on) return;
    if (t1 > 0) {
        double k = t >= t1 ? 1 : (t - t0) / (t1 - t0); long ax = (long)(dx * k - sx), ay = (long)(dy * k - sy); sx += ax; sy += ay;
        mouse_add(ax, ay); if (t >= t1) { t1 = 0; if (btn) lotd_key(btn, 0); btn = 0; } return;
    }
    if (!(h = fopen(f, "r"))) return; fseek(h, at, SEEK_SET);
    if (fgets(b, sizeof b, h) && strchr(b, '\n')) {
        at = ftell(h); sx = sy = dx = dy = 0;
        if (sscanf(b, "%15s %f %f", w, &x, &ms) == 3 && !strcmp(w, "button")) { btn = (int)x; if (btn == VK_F9) lotd_vmenu_key(btn, 1), btn = 0; else lotd_key(btn, 1); t0 = t; t1 = t + ms / 1000; }
        else if (sscanf(b, "%f %f %f", &x, &y, &ms) == 3) { dx = x; dy = y; t0 = t; t1 = t + ms / 1000; }
        fprintf(stderr, "[INPUT] test mouse: %s", b);
    }
    fclose(h);
}

/* "Quit Game" below "Movie Trailer" in the main menu: a second copy of the game's own trailer button, one line lower, so that look, sound,
 * pointer and moving up and down are the game's own. Its page knows no job for the new button and does nothing; the port closes the game. */
static uint32_t s_quit, s_quit_page;
static void quit_button(uint32_t gui, uint32_t page, uint32_t pad, double t)
{
    static double at; static int was = 1; static const char k_t[] = "TrailerButton", k_c[] = "Controls", k_cap[] = "Caption", k_ms[] = "MenuState", k_top[] = "WinTop", k_ln[] = "Links", k_fo[] = "FocusedControl"; extern void lotd_quit(void); extern int lotd_film(void);
    uint32_t b, q, list, n, i, str; int oT, oC, oP, oM, oW, oL, oF, d; static const char txt[] = "Quit Game";
    if (at > 0 && t > at) { at = 0; lotd_quit(); return; }
    if (!page || !name_is(MEM32(MEM32(page + 0x24) + s_noff), "XDOTZMainMenu")) { was = 1; return; }
    if (page != s_quit_page) {
        if ((oT = field(page, k_t)) < 0 || (oC = field(page, k_c)) < 0 || !(b = MEM32(page + oT))) return;
        if ((oP = field(b, k_cap)) < 0 || (oM = field(b, k_ms)) < 0 || (oW = field(b, k_top)) < 0 || (oL = field(b, k_ln)) < 0 || MEM8(b + oM)) return;     /* not while it is the chosen one */
        n = MEM32(page + oC + 4); list = MEM32(page + oC); if (!n || n > 100 || MEMF(b + oW) < 0.7f) return;
        if (!(q = xbox_HeapAlloc(oP + 12, 16)) || !(str = xbox_HeapAlloc(32, 16))) return;
        for (i = 0; i < (uint32_t)oP + 12; i += 4) { uint32_t v = MEM32(b + i); MEM32(q + i) = v == b ? q : v; }      /* what pointed at itself points at the copy */
        for (i = 0; i < sizeof txt; i++) MEM16(str + 2 * i) = (uint8_t)txt[i];
        MEM32(q + oP) = str; MEM32(q + oP + 4) = MEM32(q + oP + 8) = sizeof txt; MEMF(q + oW) = MEMF(b + oW) + 0.06f;
        MEM32(q + oL) = b; MEM32(q + oL + 4) = MEM32(q + oL + 8) = MEM32(q + oL + 12) = 0; MEM32(b + oL + 4) = q;          /* up, down */
        if (n < MEM32(page + oC + 8)) MEM32(list + 4 * n) = q;
        else { uint32_t l2 = xbox_HeapAlloc(4 * (n + 8), 16); if (!l2) return; for (i = 0; i < n; i++) MEM32(l2 + 4 * i) = MEM32(list + 4 * i); MEM32(l2 + 4 * n) = q; MEM32(page + oC) = l2; MEM32(page + oC + 8) = n + 8; }
        MEM32(page + oC + 4) = n + 1; s_quit = q; s_quit_page = page; fprintf(stderr, "[INPUT] Quit Game is in the menu\n"); fflush(stderr);
    }
    d = MEM8(pad + 6) > 60 || (MEM16(pad + 4) & 16) || ((s_down[1] || s_hit[1]) && !s_wait[1]);
    if (d && !was && !at && !lotd_film() && (oF = field(gui, k_fo)) >= 0 && MEM32(gui + oF) == s_quit) {
        int oB = field(s_quit, "Bounds"), hit = !(s_down[1] || s_hit[1]) || (oB >= 0 && s_px >= MEMF(s_quit + oB) && s_px <= MEMF(s_quit + oB + 8) && s_py >= MEMF(s_quit + oB + 4) && s_py <= MEMF(s_quit + oB + 12));
        if (hit) { at = t + 0.35; fprintf(stderr, "[INPUT] Quit Game\n"); fflush(stderr); }               /* after its click has sounded */
    }
    was = d;
}

/* pad: the state the game has just read; vp: its viewport object */
/* The game starts a sprint only when the button goes down while already moving; held first and then walking off did nothing.
 * So the button reaches the game once the character moves, and goes up again when it stands still. */
static void sprint(uint32_t pc, uint32_t pad, double t)
{
    static double last; static int on; uint32_t pw; int o, want = MEM8(pad + 12) > 40 || held(K_RUN); float x, y;
    if (!want) { on = 0; return; }
    if ((o = field(pc, "Pawn")) < 0 || !(pw = MEM32(pc + o)) || (o = field(pw, "Velocity")) < 0) { MEM8(pad + 12) = 255; return; }
    x = MEMF(pw + o); y = MEMF(pw + o + 4); if (x * x + y * y > 900) { on = 1; last = t; } else if (t - last > 0.25) on = 0;
    MEM8(pad + 12) = on ? 255 : 0;
}
/* Aiming is a switch in the game. Hold to aim: press it once when the mouse button goes down, and until it is off when it goes up
 * (the sniper rifle steps through its zoom levels on the way). The wheel changes the scope's zoom. */
static uint32_t aim(uint32_t pc, double t)
{
    static double next, up; static int was, todo, tries; uint32_t w; int o, on, h = held(K_AIM);
    if (!s_hold || (o = field(pc, "Pawn")) < 0 || !(w = MEM32(pc + o)) || (o = field(w, "Weapon")) < 0 || !(w = MEM32(w + o)) || (o = field(w, "bAiming")) < 0) { was = h; todo = 0; return h ? 128 : 0; }
    on = MEM32(w + o) & 1;
    if (h != was) { was = h; todo = h ? 1 : 2; tries = 0; }
    if (on && s_wheel_d && name_is(MEM32(MEM32(w + 0x24) + s_noff), "SniperWeapon")) { if (s_wheel_d > 0 && !todo) { todo = 3; tries = 0; } s_wheel_d = 0; s_wheel_t = t + 0.045; }
    if (t < up) return 128;
    if (t < next) return 0;
    if (todo == 1) { todo = 0; if (on) return 0; } else if (todo == 3) todo = 0; else if (todo == 2) { if (!on || ++tries > 6) { todo = 0; return 0; } } else return 0;
    up = t + 0.05; next = t + 0.12; return 128;
}

static int pad_there(void) { XINPUT_STATE x; int i; for (i = 0; i < 4; i++) if (XInputGetState(i, &x) == ERROR_SUCCESS) return 1; return 0; }

/* ---- words in the button prompts ----------------------------------------- */
void lotd_key_label(int k, char *o, int n)
{
    static const struct { int k; const char *n; } t[] = { {1, "Left Mouse"}, {2, "Right Mouse"}, {4, "Middle Mouse"}, {5, "Mouse 4"}, {6, "Mouse 5"}, {0xE0, "Wheel Up"}, {0xE1, "Wheel Down"}, {32, "Space"}, {16, "Shift"}, {17, "Ctrl"}, {18, "Alt"},
        {9, "Tab"}, {27, "Esc"}, {13, "Enter"}, {8, "Backspace"}, {38, "Up"}, {40, "Down"}, {37, "Left"}, {39, "Right"}, {45, "Insert"}, {46, "Delete"}, {36, "Home"}, {35, "End"}, {20, "Caps Lock"} };
    int i;
    if (k >= 0x70 && k <= 0x7B) { snprintf(o, n, "F%d", k - 0x6F); return; }
    for (i = 0; i < (int)(sizeof t / sizeof *t); i++) if (t[i].k == k) { snprintf(o, n, "%s", t[i].n); return; }
    if (k >= 0x60 && k <= 0x69) { snprintf(o, n, "Num %d", k - 0x60); return; }
    if (k == 33 || k == 34) { snprintf(o, n, k == 33 ? "Page Up" : "Page Down"); return; }
    if (k >= 0x6A && k <= 0x6F) { snprintf(o, n, "Num %c", "*+,-./"[k - 0x6A]); return; }
    i = (k >= '0' && k <= '9') || (k >= 'A' && k <= 'Z') ? k : k ? (int)(MapVirtualKeyA(k, 2) & 0x7FFF) : '-';
    if (i > 32 && i < 127) snprintf(o, n, "%c", i); else snprintf(o, n, "Key %d", k);
}
static void key_label(int act, char *o, int n) { lotd_key_label(s_bind[act][0], o, n); }
const char *lotd_btn_label(int b, int sony)
{
    static const char *const x[16] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Start", "Back", "Left stick press", "Right stick press", "A", "B", "X", "Y", "RB", "LB", "LT", "RT" },
        *const p[16] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right", "OPTIONS", "SHARE", "L3", "R3", "Cross", "Circle", "Square", "Triangle", "R1", "L1", "L2", "R2" };
    return (sony ? p : x)[b & 15];
}
static int at(uint32_t p, const char *w, int exact)     /* length of w when the text goes on with it, 0 if not */
{
    int i; for (i = 0; w[i]; i++) { int c = MEM16(p + i * 2); if (exact ? c != (unsigned char)w[i] : c > 127 || tolower(c) != tolower((unsigned char)w[i])) return 0; } return i;
}
static int ends(uint32_t p) { int c = MEM16(p); return !c || c == ' ' || c == '.' || c == ',' || c == 10; }
/* "Press Action to open door" -> "Press E to open door", "Press X to ...", "Press Square to ...". The text itself stays as it is in the game;
 * every routine that measures, wraps or draws a text gets the changed copy, so a prompt on the screen changes at once. */
uint32_t lotd_text(uint32_t s)
{
    static const char *const nm[3][6] = { { 0, 0, "Enter", "Enter", "Esc", "" }, { "X", "RT", "START", "A", "B", "" }, { "Square", "R2", "OPTIONS", "Cross", "Circle", "" } };
    static const struct { const char *w; int exact, what; } tok[5] = { {"Action", 0, 0}, {"fire", 0, 1}, {"START", 1, 2}, {"A", 1, 3}, {"B", 1, 4} };
    static uint32_t ring; static int turn; uint32_t p, o; int n, m, i, hit = 0, c, use_ = lotd_prompts(); char lab[2][24]; const char *w;
    if (!s || !MEM16(s) || !s_ready) return s;
    for (n = 0; n < 480 && (c = MEM16(s + n * 2)); n++) if ((c == 'P' || c == 'p') && at(s + n * 2, "press ", 0)) hit = 1; else if (c == 'A' && at(s + n * 2, "Action button", 1)) hit = 1;
    if (!hit || n >= 480) return s;
    if (!ring && !(ring = xbox_HeapAlloc(8 * 2048, 16))) return s;
    key_label(K_ACTION, lab[0], sizeof lab[0]); key_label(K_FIRE, lab[1], sizeof lab[1]);
    o = ring + (uint32_t)(turn++ & 7) * 2048; m = 0; hit = 0;
#define NAME(k) ((k) > 1 ? nm[use_][k] : use_ ? lotd_btn_label(s_pmap[(k) ? 15 : 10], use_ == 2) : lab[k])
#define ADD(str) for (w = (str); *w && m < 1000; w++) MEM16(o + 2 * m++) = (unsigned char)*w
    for (p = s; (c = MEM16(p)) && m < 1000; ) {
        int l = at(p, "press ", 0), or_ = 0; if (!l && hit) l = or_ = at(p, " or ", 1);
        if (l) for (i = or_ ? 3 : 0; i < 5; i++) { int k = at(p + l * 2, tok[i].w, tok[i].exact); if (k && ends(p + (l + k) * 2)) {
            int j; for (j = 0; j < l; j++) MEM16(o + 2 * m++) = MEM16(p + j * 2);
            ADD(NAME(tok[i].what)); p += (l + k) * 2; hit = 1; break; } } else i = 5;
        if (l && i < 5) continue;
        if ((l = at(p, "Action button", 1))) { ADD(NAME(0)); ADD(use_ ? " button" : " key"); p += l * 2; hit = 1; continue; }
        MEM16(o + 2 * m++) = (uint16_t)c; p += 2;
    }
    MEM16(o + 2 * m) = 0; if (!hit) return s;
    { static uint32_t said[64]; static int ns, was = -1; if (was != use_) was = use_, ns = 0; for (i = 0; i < ns && said[i] != s; i++) ;
      if (i == ns && ns < 64 && getenv("LOTD_PROMPT_LOG")) { said[ns++] = s; fprintf(stderr, "[INPUT] text: "); for (i = 0; i < m; i++) fputc(MEM16(o + 2 * i), stderr); fputc('\n', stderr); fflush(stderr); } }
    return o;
}

void lotd_pad(uint32_t vp, uint32_t player, uint32_t pad)
{
    static int menu_was; float x, y, r, m; uint32_t gui = 0, b = 0; int page = 0, off, menu = 0, i; double t = now(); static const int stick2 = 1;
    (void)stick2;
    if (player) return;
    if (!s_ready) lotd_controls_load();
    mouse_live();
    if ((off = field(vp, "GUIController")) >= 0 && (gui = MEM32(vp + off)) && (page = field(gui, "ActivePage")) >= 0) menu = MEM32(gui + page) != 0;
    s_menu = menu;
    {   /* the game stands still while the F9 menu is open; its own menus stand still anyway */
        static uint32_t held_lv; int a = field(vp, "Actor"), o, q; uint32_t pc = a >= 0 ? MEM32(vp + a) : 0, lv, pri;
        if (pc && (o = field(pc, "Level")) >= 0 && (lv = MEM32(pc + o)) && (q = field(lv, "Pauser")) >= 0) {
            if (lotd_vmenu() && !menu && !MEM32(lv + q) && (o = field(pc, "PlayerReplicationInfo")) >= 0 && (pri = MEM32(pc + o))) { MEM32(lv + q) = pri; held_lv = lv; }
            else if (!lotd_vmenu() && held_lv) { if (held_lv == lv) MEM32(lv + q) = 0; held_lv = 0; }
        }
    }
    if (s_use < 0) { const char *e = getenv("LOTD_PROMPTS"); if (e && *e) s_use = *e - '0'; else use(pad_there()); }
    {
        int on = MEM16(pad + 4) != 0; for (i = 6; i < 14; i++) on |= MEM8(pad + i) > 60; for (i = 0x0E; i < 0x16; i += 2) on |= abs(SMEM16(pad + i)) > 12000;
        if (!on && t >= s_own_until) s_own = 0; if (on && !s_own) use(1);      /* our own Start press that ended a film is no use of the pad, however late it arrives */
    }
    { int keep = s_arrow;
    if (menu && MEM16(pad + 4)) s_arrow = 0;
    for (i = 6; menu && i < 14; i++) if (MEM8(pad + i) > 60) s_arrow = 0;
    for (i = 0x0E; menu && i < 0x16; i += 2) if (abs(SMEM16(pad + i)) > 12000) s_arrow = 0;
    if (s_own) s_arrow = keep; }
    if (menu != menu_was) { menu_was = menu; for (i = 0; i < 256; i++) { s_hit[i] = 0; s_wait[i] = s_down[i]; } }   /* Escape closes the menu: while still held it must not open it again, nor a click on "Continue" throw a punch */

    {   /* the player's own buttons, in play only: the menus keep A and B as they are drawn there */
        static uint16_t lock; static int was = 1; uint8_t v[16]; uint16_t w = MEM16(pad + 4), on = 0, o = 0;
        for (i = 0; i < 16; i++) { v[i] = i < 8 ? (w >> i & 1 ? 255 : 0) : MEM8(pad + 6 + i - 8); if (v[i] > 30) on |= 1 << i; }
        if (was && !menu) for (lock = 0, i = 0; i < 16; i++) if (s_pmap[i] != i) lock |= on & (1 << s_pmap[i]);     /* the press that closed a menu is not one for the game */
        was = menu; lock &= on;
        if (!menu) {
            for (i = 0; i < 16; i++) { int b_ = s_pmap[i], x_ = lock >> b_ & 1 ? 0 : v[b_]; if (i < 8) o |= (x_ > 60) << i; else MEM8(pad + 6 + i - 8) = (uint8_t)x_; }
            MEM16(pad + 4) = (uint16_t)((w & 0xFF00) | o);
            if (s_swap) { uint32_t q = MEM32(pad + 0x0E); MEM32(pad + 0x0E) = MEM32(pad + 0x12); MEM32(pad + 0x12) = q; }
        }
    }

    /* wheel notches become short presses */
    if (s_wheel_d && t > s_wheel_t) { s_wheel_d = 0; s_wheel_t = t + 0.03; }
    else if (!s_wheel_d && t > s_wheel_t && (s_wheel >= 120 || s_wheel <= -120)) { s_wheel_d = s_wheel > 0 ? 1 : -1; InterlockedExchangeAdd(&s_wheel, -120 * s_wheel_d); s_wheel_t = t + 0.045; }

    /* sticks: a round dead zone; the left one is then lifted over the game's own 40 % */
    x = SMEM16(pad + 0x12) / 32767.f; y = SMEM16(pad + 0x14) / 32767.f; r = sqrtf(x * x + y * y); m = r <= s_dead ? 0 : (r - s_dead) / (0.97f - s_dead); if (m > 1) m = 1;
    s_rx = r > 0 ? x / r * m : 0; s_ry = r > 0 ? y / r * m : 0;
    if (!menu) {
        x = SMEM16(pad + 0x0E) / 32767.f; y = SMEM16(pad + 0x10) / 32767.f; r = sqrtf(x * x + y * y); m = r <= 0.15f ? 0 : (r - 0.15f) / 0.82f; if (m > 1) m = 1;
        x = r > 0 ? x / r * m : 0; y = r > 0 ? y / r * m : 0;
        if (held(K_FWD) || held(K_BACK) || held(K_LEFT) || held(K_RIGHT)) { x = (float)(held(K_RIGHT) - held(K_LEFT)); y = (float)(held(K_FWD) - held(K_BACK)); }
#define LIFT(v) ((v) > 0.02f ? 0.41f + 0.59f * (v) : (v) < -0.02f ? -0.41f + 0.59f * (v) : 0)
        MEM16(pad + 0x0E) = (uint16_t)s16(LIFT(x)); MEM16(pad + 0x10) = (uint16_t)s16(LIFT(y));
        if (held(K_JUMP)) MEM8(pad + 6) = 255; if (held(K_ALT)) MEM8(pad + 7) = 255; if (held(K_ACTION)) MEM8(pad + 8) = 255; if (held(K_RELOAD)) MEM8(pad + 9) = 255;
        { int a = field(vp, "Actor"); uint32_t pc = a >= 0 ? MEM32(vp + a) : 0; if (pc) { sprint(pc, pad, t); b |= aim(pc, t); } }
        if (s_guns && s_down['0']) MEM8(pad + 10) = 255;                      /* tests only */
        if (held(K_FIRE)) MEM8(pad + 13) = 255;
        if (held(K_MELEE)) b |= 1; if (held(K_GRENADE)) b |= 2; if (held(K_PGUN)) b |= 4; if (held(K_NGUN)) b |= 8; if (held(K_PAUSE)) b |= 16; if (held(K_GOALS)) b |= 32; if (held(K_DUCK)) b |= 64;
#define KD(k) ((s_down[k] || s_hit[k]) && !s_wait[k])
#define KF(k) (KD(k) && !bound(k))
        if (KF(38)) b |= 1; if (KF(40)) b |= 2; if (KF(37)) b |= 4; if (KF(39)) b |= 8; if (KF(13)) b |= 16;     /* unless they were given another job */
    } else {
        if (KD(38) || KD('W') || s_wheel_d > 0) b |= 1; if (KD(40) || KD('S') || s_wheel_d < 0) b |= 2; if (KD(37) || KD('A')) b |= 4; if (KD(39) || KD('D')) b |= 8;
        if (KD(13) || KD(32) || KD('E')) MEM8(pad + 6) = 255; if (KD(27) || KD(8) || KD(2)) MEM8(pad + 7) = 255; if (KD('X')) MEM8(pad + 8) = 255; if (KD('Y')) MEM8(pad + 9) = 255; if (KD('P')) b |= 16;
    }
    {   /* a click is START on the title page */
        static int was; static double until; extern int lotd_film(void); int d = (s_down[1] || s_hit[1]) && !s_wait[1]; int title = menu && !lotd_film() && title_page(MEM32(gui + page));
        if (d && !was && title) until = t + 0.12;
        was = d; if (t < until && title) b |= 16;               /* not a moment longer: the next page would take it as well */
    }
    if (s_hint >= 0) { if (t < s_hint_until && menu) MEM8(pad + 6 + s_hint) = 255; else s_hint = -1; }
    if (b) MEM16(pad + 4) |= (uint16_t)b;
    quit_button(gui, menu ? MEM32(gui + page) : 0, pad, t);
    for (i = 0; i < 256; i++) s_hit[i] = 0;
}

/* Films: the game then reads nothing but the pad. Enter or Escape skips any of them; Space or a click only the 4:3 ones (logos, trailer),
 * because someone still fighting when a story film starts would skip it by accident. Only a new press counts. */
int lotd_film_skip(void)
{
    extern int lotd_film(void); static int film_was, was; static double t0, until; static const int k[4] = { 13, 27, 32, 1 }; int film = lotd_film(), i, d = 0; double t;
    { static int said; if (!!film != said) { said = !!film; fprintf(stderr, "[INPUT] film %s\n", said ? "on" : "off"); fflush(stderr); } }
    if (!film) { film_was = 0; until = 0; return 0; }
    mouse_live(); t = now();
    for (i = 0; i < (film == 1 ? 4 : 2); i++) d |= s_down[k[i]] || s_hit[k[i]];
    if (!film_was) { film_was = 1; t0 = t; was = 1; }
    if (d && !was && t - t0 > 0.4) s_arrow = 1, until = t + 0.15, s_own_until = t + 0.6, s_own = 1;
    was = d;
    for (i = 0; i < 256; i++) { s_hit[i] = 0; s_wait[i] = s_down[i]; }       /* nothing pressed here may reach the game or menu behind the film */
    return t < until;
}

/* ---- mouse in the menus -------------------------------------------------
 * The engine's menus know a mouse from their PC side; the console version is just never told about one. */
static uint32_t s_menu_at;
/* "B Back", "A Select", "A Save" and so on, on the menu pages and in the question boxes, are pictures of the pad's buttons with a word beside
 * them, not buttons: a click on one presses that button. The pictures are called A, B, X and Y everywhere. */
static int hint_at(uint32_t page)
{
    static const char *const nm[4] = { "A", "B", "X", "Y" }; static const char k_b[] = "Bounds", k_v[] = "bVisible", k_c[] = "Controls", k_i[] = "Image"; int i, o, b, v, m, n, c = field(page, k_c); uint32_t p, img, list; float x;
    if (c < 0 || !(list = MEM32(page + c)) || (n = (int)MEM32(page + c + 4)) <= 0 || n > 200) return -1;
    for (i = 0; i < n; i++) {
        if (!(p = MEM32(list + i * 4)) || (o = field(p, k_i)) < 0 || !(img = MEM32(p + o)) || (b = field(p, k_b)) < 0 || (v = field(p, k_v)) < 0 || !(MEM32(p + v) & 8)) continue;
        x = MEMF(p + b); if (s_px < x - 4 || s_px >= x + 110 || s_py < MEMF(p + b + 4) - 6 || s_py >= MEMF(p + b + 12) + 8) continue;
        for (m = 0; m < 4; m++) if (name_is(MEM32(img + s_noff), nm[m])) return m;
    }
    return -1;
}
#define eax g_eax
static void send(uint32_t vp, uint32_t client, uint32_t key, uint32_t action, float d)
{
    uint32_t eng = MEM32(client + 0x28), save = g_esp, bits; if (!eng) return;
    memcpy(&bits, &d, 4); PUSH32(g_esp, bits); PUSH32(g_esp, action); PUSH32(g_esp, key); PUSH32(g_esp, vp);
    g_ecx = eng; PUSH32(g_esp, 0x000132EDu); RECOMP_ICALL_SAFE(MEM32(MEM32(eng) + 0x84), save); g_esp = save;
}
#undef eax
/* the arrow is there in every menu, as on a PC, until the pad is used; the mouse brings it back */
int lotd_pointer(float *x, float *y) { *x = s_px; *y = s_py; return s_menu && s_arrow; }
void lotd_menu_mouse(uint32_t vp, uint32_t client, uint32_t pad)
{
    static int was[3], menu_was, skip; int h; static const int vk[3] = { 1, 2, 4 }; uint32_t gui; int off, page, x, y, i; long mx, my;
    if (pad || !client) return;
    if ((off = field(vp, "GUIController")) < 0 || !(gui = MEM32(vp + off)) || (page = field(gui, "ActivePage")) < 0 || !MEM32(gui + page)) {
        for (i = 0; i < 3; i++) if (was[i]) { was[i] = 0; send(vp, client, i + 1, 3, 0); }
        menu_was = 0; return;
    }
    if (!menu_was) { menu_was = 1; InterlockedExchange(&s_mx, 0); InterlockedExchange(&s_my, 0); }
    { static uint32_t vw; if (vw != vp) { vw = vp; fprintf(stderr, "[INPUT] viewport %08X\n", vp); fflush(stderr); } }
    x = field(gui, "MouseX"); y = field(gui, "MouseY"); if (x < 0 || y < 0) return;
    mx = InterlockedExchange(&s_mx, 0); my = InterlockedExchange(&s_my, 0);
    if (mx || my) {
        s_px += mx * 0.4f * s_mouse; s_py += my * 0.4f * s_mouse; 
        { extern float lotd_wide(void); float half = 320 * lotd_wide(); if (s_px < 320 - half) s_px = 320 - half; if (s_px > 319.5f + half) s_px = 319.5f + half; if (s_py < 0) s_py = 0; if (s_py > 479.5f) s_py = 479.5f; }     /* the whole screen, not just the menu's 4:3 middle */
        s_arrow = 1; MEMF(gui + x) = s_px; MEMF(gui + y) = s_py; send(vp, client, 0xE4, 4, 0.001f); MEMF(gui + x) = s_px; MEMF(gui + y) = s_py; s_menu_at = 1;
    }
    { extern int lotd_film(void); if (lotd_film()) return; }           /* the menu behind a film gets no clicks */
    { static int title; int d = s_down[1] || s_hit[1]; if (title_page(MEM32(gui + page))) { title = 1; return; } if (title && d) return; title = 0; }     /* nor the page after the title, from the same click */
    for (i = 0; i < 2; i++) { int d = (s_down[vk[i]] || s_hit[vk[i]]) && !s_wait[vk[i]]; if (d != was[i]) { was[i] = d; if (d) { s_arrow = 1; MEMF(gui + x) = s_px; MEMF(gui + y) = s_py; }
        if (!i && d && (h = hint_at(MEM32(gui + page))) >= 0) { s_hint = h; s_hint_until = now() + 0.12; skip = 1; continue; } if (!i && !d && skip) { skip = 0; continue; }
        send(vp, client, i + 1, d ? 1 : 3, 0); } }
}

/* ---- camera -------------------------------------------------------------- */
#define DEG 182.0444f                                   /* engine angle units in one degree */
static float s_vx, s_vy, s_edge, s_want, s_gain = 0.3f; static double s_ax, s_ay; static int s_ran;

void lotd_look_begin(uint32_t pc, float dt)
{
    uint32_t in = MEM32(pc + 0x78C); int oT = field(pc, "aTurn"), oL = field(pc, "aLookUp"), oB = field(pc, "aBaseX"), oF = field(pc, "FOVAngle"), oD = field(pc, "DefaultFOV"), o, sens = 4;
    float m, c, tx, ty, z = 1, fov, dfov, k, sgn; long mx, my; double wx, wy, ux, uy;
    s_ran = 0;
    { static FILE *lf; static int lo = -1; if (lo < 0) { const char *e = getenv("LOTD_LOOK_LOG"); lo = e && *e; if (lo) lf = fopen(e, "w"); }     /* tests: the view once a frame */
      if (lf && (o = field(pc, "Rotation")) >= 0) { fprintf(lf, "%.5f %.5f %d %d\n", now(), dt, (int)MEM32(pc + o + 4), (int)MEM32(pc + o)); fflush(lf); } }
    { static uint32_t was; if (pc != was) { was = pc; fprintf(stderr, "[INPUT] player %08X\n", pc); fflush(stderr); } }
    if (!in || oT < 0 || oL < 0 || oB < 0 || dt <= 0 || dt > 1) return;
    if (s_menu) { s_vx = s_vy = s_edge = 0; s_ax = s_ay = 0; return; }            /* the game ticks on behind a menu: the mouse belongs to the menu then */
    mx = InterlockedExchange(&s_mx, 0); my = InterlockedExchange(&s_my, 0);
    /* the script's per-frame speed-up and its caps off */
    if ((o = field(in, "XThreshold")) >= 0) MEMF(in + o) = 1e9f; if ((o = field(in, "YThreshold")) >= 0) MEMF(in + o) = 1e9f;
    if ((o = field(in, "XLookRateMax")) >= 0) MEMF(in + o) = 1e9f; if ((o = field(in, "YLookRateMax")) >= 0) MEMF(in + o) = 1e9f;
    if ((o = field(in, "Sensitivity")) >= 0) { sens = (int)MEM32(in + o); if (sens < 0) sens = 0; if (sens > 10) sens = 10; }
    /* zoomed in: the same stick or hand movement crosses the same part of the picture */
    fov = oF >= 0 ? MEMF(pc + oF) : 0; dfov = oD >= 0 ? MEMF(pc + oD) : 0; if (dfov > 30 && dfov < 150) s_dfov = dfov;
    if (fov > 1 && fov < 170 && dfov > 1 && dfov < 170) z = tanf(fov * 0.0087266f) / tanf(dfov * 0.0087266f); if (z > 1.5f) z = 1.5f;

    m = sqrtf(s_rx * s_rx + s_ry * s_ry); if (m > 1) m = 1;
    c = m > 0 ? (0.32f * m + 0.68f * m * m * m) / m : 0;                       /* fine near the middle, fast at the edge */
    k = s_stick * powf(1.12f, (float)(sens - 4)) * z;                          /* 4 is the game's own default in its menu */
    s_edge += ((m > 0.95f ? 1.f : 0.f) - s_edge) * (1 - expf(-dt / (m > 0.95f ? 0.30f : 0.06f)));
    tx = s_rx * c * (s_yaw + s_boost * s_edge * fabsf(s_rx)) * k; ty = s_ry * c * s_pitch * k;
    if (s_ease > 0) {                                                          /* a short, even run-up; stops twice as fast */
        float a = 1 - expf(-dt / (fabsf(tx) >= fabsf(s_vx) ? s_ease : s_ease * 0.5f)), e = 1 - expf(-dt / (fabsf(ty) >= fabsf(s_vy) ? s_ease : s_ease * 0.5f));
        s_vx += (tx - s_vx) * a; s_vy += (ty - s_vy) * e; if (fabsf(s_vx) < 0.02f && !tx) s_vx = 0; if (fabsf(s_vy) < 0.02f && !ty) s_vy = 0;
    } else s_vx = tx, s_vy = ty;

    sgn = s_gain < 0 ? -1.f : 1.f;                                             /* the game's inverted look is for the stick, not the mouse */
    wx = s_vx * dt * DEG + mx * 0.044 * s_mouse * z * DEG + s_ax;
    wy = (s_vy * sgn) * dt * DEG + (s_minv ? my : -my) * 0.044 * s_mouse * z * DEG + s_ay;
    ux = floor(wx + 0.5); uy = floor(wy + 0.5); s_ax = wx - ux; s_ay = wy - uy; /* the engine cuts to whole units: carry the rest over */
    MEMF(pc + oT) = (float)(ux / (32.0 * dt)); s_want = (float)(uy / (32.0 * dt));
    MEMF(pc + oL) = s_want / s_gain; MEMF(pc + oB) = 1e-7f; s_ran = 1;
}

/* What the script made of the value tells its factor (field of view, scale, inverted look). */
void lotd_look_end(uint32_t pc)
{
    int oL, oB; float g, put;
    if (!s_ran) return;
    oL = field(pc, "aLookUp"); oB = field(pc, "aBaseX"); put = s_want / s_gain;
    if (MEMF(pc + oB) == 0 && fabsf(put) > 1) { g = MEMF(pc + oL) / put; if (fabsf(g) > 0.001f && fabsf(g) < 100) { if (g * s_gain < 0) s_vy = 0; s_gain = g; } }
}

/* 4:3 view widened to the screen: factor for the picture's width */
extern float lotd_wide(void);
double lotd_view_x(float w, float h) { return fabsf(w / h - 4.f / 3) < 0.01f && h >= 400 ? 1.0 / lotd_wide() : 1.0; }
