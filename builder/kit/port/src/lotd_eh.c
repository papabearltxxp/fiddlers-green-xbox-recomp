/*
 * C++ exceptions for the translated game.
 *
 * The game throws `const TCHAR *` (Unreal's appThrowf) in normal operation.
 * On x86 the runtime walks fs:[0], finds a matching catch, destroys the frames
 * in between and resumes inside the catching routine. Translated routines are
 * C functions, so the host stack has to be unwound as well:
 *
 *  - the routines whose catch block recovers run through lotd_eh_call(), which
 *    takes a host setjmp;
 *  - _CxxThrowException (0x00288B43) is replaced by the walk below; it runs
 *    the unwind actions and the catch block, then longjmps to that point;
 *  - the routine's body is entered again with lotd_eh_resume set, and jumps
 *    straight to the address the catch block returned (scripts/eh_patch.py).
 *
 * Every other catch block in the game only rethrows (it adds a line to the
 * crash trail), checked for all 4,937 by scripts/eh_flow.py, so passing over
 * those is equivalent. An exception nothing recovers from is fatal in the
 * original too; its message is printed.
 */
#include <windows.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include "recomp/gen/recomp_types.h"
#include "lotd_eh.h"

typedef void (*recomp_func_t)(void);
extern recomp_func_t recomp_lookup(uint32_t xbox_va);

#define CXX_FRAME_HANDLER 0x0028870Au
#define FUNCINFO_MAGIC    0x19930520u

typedef struct EhPoint { struct EhPoint *prev; uint32_t esp; jmp_buf jb; } EhPoint;
static __declspec(thread) EhPoint *s_top;
__declspec(thread) uint32_t lotd_eh_resume;

void lotd_eh_call(void (*body)(void))
{
    EhPoint p;
    p.prev = s_top;
    p.esp = g_esp;
    s_top = &p;
    (void)setjmp(p.jb);         /* a throw lands here with lotd_eh_resume set */
    body();
    s_top = p.prev;
}

/* FuncInfo of a frame's handler stub (mov eax, info; jmp __CxxFrameHandler), or 0. */
static uint32_t funcinfo_of(uint32_t h)
{
    if (h < 0x12000u || h >= 0x2AD054u || MEM8(h) != 0xB8 || MEM8(h + 5) != 0xE9 ||
        h + 10 + MEM32(h + 6) != CXX_FRAME_HANDLER)
        return 0;
    h = MEM32(h + 1);
    return MEM32(h) == FUNCINFO_MAGIC ? h : 0;
}

static uint32_t call_guest(uint32_t va, uint32_t ebp)
{
    recomp_func_t fn = recomp_lookup(va);
    if (!fn) {
        fprintf(stderr, "[EH] no translated code at 0x%08X\n", va);
        return 0;
    }
    g_ebp = g_seh_ebp = ebp;
    PUSH32(g_esp, 0xDEAD0E11u);
    fn();
    return g_eax;
}

static void unwind_to(uint32_t reg, uint32_t info, int32_t target)
{
    int32_t st = (int32_t)MEM32(reg + 8), max = (int32_t)MEM32(info + 4);
    uint32_t map = MEM32(info + 8);
    while (st != target && st >= 0 && st < max) {
        uint32_t act = MEM32(map + 8 * (uint32_t)st + 4);
        st = (int32_t)MEM32(map + 8 * (uint32_t)st);
        MEM32(reg + 8) = (uint32_t)st;          /* before, so a nested throw moves on */
        if (act) call_guest(act, reg + 12);
    }
    MEM32(reg + 8) = (uint32_t)target;
}

static int type_matches(uint32_t want, uint32_t throwinfo)
{
    uint32_t arr, n, i;
    if (!want || !MEM8(want + 8)) return 1;      /* catch (...) */
    if (!throwinfo || !(arr = MEM32(throwinfo + 12))) return 0;
    n = MEM32(arr);
    for (i = 0; i < n && i < 16; i++) {
        uint32_t ct = MEM32(MEM32(arr + 4 + 4 * i) + 4);
        if (ct == want || !strcmp((char *)XBOX_PTR(ct + 8), (char *)XBOX_PTR(want + 8)))
            return 1;
    }
    return 0;
}

/* A catch block that recovers sits in a routine run through lotd_eh_call:
 * its return point is the innermost one entered above the frame. */
extern int lotd_eh_recovers(uint32_t catch_va);

static void print_message(const char *tag, uint32_t obj)
{
    uint32_t s = obj ? MEM32(obj) : 0;
    fprintf(stderr, "%s \"", tag);
    if (s >= 0x10000u && s < 0x08000000u) {
        const uint16_t *w = (const uint16_t *)XBOX_PTR(s);
        int i;
        for (i = 0; i < 1000 && w[i]; i++) fputc(w[i] < 128 ? w[i] : '?', stderr);
    }
    fprintf(stderr, "\"\n");
}

static void print_guest_stack(void)
{
    int i, n = 0;
    fprintf(stderr, "  guest stack:");
    for (i = 0; i < 1500 && n < 48; i++) {
        uint32_t v = MEM32(g_esp + 4 * i);
        /* a return address follows a call instruction */
        if (v > 0x12005u && v < 0x390860u && (MEM8(v - 5) == 0xE8 || MEM8(v - 2) == 0xFF ||
            MEM8(v - 3) == 0xFF || MEM8(v - 6) == 0xFF)) { fprintf(stderr, " %08X", v); n++; }
    }
    fprintf(stderr, "\n");
}

/* _CxxThrowException(object, throwinfo), stdcall, does not return */
void sub_00288B43(void)
{
    static LONG count;
    uint32_t obj = MEM32(g_esp + 4), ti = MEM32(g_esp + 8);
    uint32_t value = obj ? MEM32(obj) : 0, reg, r, prev = 0;
    LONG n = InterlockedIncrement(&count);

    if (n <= 200) print_message("[EH] throw", obj);

    for (reg = MEM32(XBOX_FS_BASE); reg && reg != 0xFFFFFFFFu && !(reg & 3) && reg > prev;
         prev = reg, reg = MEM32(reg)) {
        uint32_t info = funcinfo_of(MEM32(reg + 4)), t, k;
        int32_t st;
        if (!info) continue;
        st = (int32_t)MEM32(reg + 8);
        for (t = 0; t < MEM32(info + 12); t++) {
            uint32_t tb = MEM32(info + 16) + 20 * t;
            if (st < (int32_t)MEM32(tb) || st > (int32_t)MEM32(tb + 4)) continue;
            for (k = 0; k < MEM32(tb + 12); k++) {
                uint32_t h = MEM32(tb + 16) + 16 * k, disp, cont, ebp = reg + 12;
                EhPoint *p;
                if (!type_matches(MEM32(h + 4), ti)) continue;
                if (!lotd_eh_recovers(MEM32(h + 12))) break;    /* rethrows: next try block out */
                for (p = s_top; p && p->esp <= reg; p = p->prev) ;
                if (!p) { fprintf(stderr, "[EH] no return point for frame 0x%08X\n", reg); break; }

                for (r = MEM32(XBOX_FS_BASE); r != reg; r = MEM32(r)) {   /* inner frames */
                    uint32_t ri = funcinfo_of(MEM32(r + 4));
                    if (ri) unwind_to(r, ri, -1);
                    else fprintf(stderr, "[EH] passing over a non-C++ frame, handler 0x%08X\n", MEM32(r + 4));
                }
                MEM32(XBOX_FS_BASE) = reg;
                unwind_to(reg, info, (int32_t)MEM32(tb));
                MEM32(reg + 8) = MEM32(tb + 4) + 1;
                disp = MEM32(h + 8);
                if (disp) MEM32(ebp + disp) = value;
                cont = call_guest(MEM32(h + 12), ebp);
                if (n <= 200) fprintf(stderr, "[EH] caught at 0x%08X, continuing at 0x%08X\n", MEM32(h + 12), cont);
                MEM32(XBOX_FS_BASE) = reg;
                g_esp = MEM32(reg - 4);
                g_ebp = g_seh_ebp = ebp;
                lotd_eh_resume = cont;
                s_top = p;
                longjmp(p->jb, 1);
            }
        }
    }
    print_message("[FATAL] the game stopped with", obj);
    print_guest_stack();
    fflush(stderr);
    ExitProcess(0xE1);
}
