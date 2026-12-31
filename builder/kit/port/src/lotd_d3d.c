/*
 * Land of the Dead (Xbox) -- replacement for the XDK Direct3D fence wait.
 * XBE title id 47560004, built 2005-09-01.
 *   0x00386758  D3D device pointer
 *   0x00379AD0  D3D_BlockOnTime(time, flags)   stdcall, ret 8
 *   0x003797E0  D3D_KickOff(flags)             stdcall, ret 4
 * device+0x2C = newest fence, device+0x30 -> fence the GPU has completed.
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include "recomp/gen/recomp_types.h"

#define LOTD_D3D_DEVICE_PTR 0x00386758u

extern void sub_003797E0(void);                 /* D3D_KickOff, generated */
extern void nv2a_pb_set_semaphore_target(uint32_t guest_va);

static int fence_passed(uint32_t dev, uint32_t sem_va, uint32_t time)
{
    uint32_t cur = MEM32(dev + 0x2C), done = MEM32(sem_va);
    return (uint32_t)(cur - time) >= (uint32_t)(cur - done);
}

/* Give the pushbuffer executor the address D3D polls for completed fences. */
void lotd_register_semaphore(void)
{
    static uint32_t registered;
    uint32_t dev = MEM32(LOTD_D3D_DEVICE_PTR);
    uint32_t sem_va = dev ? MEM32(dev + 0x30) : 0;
    if (sem_va && sem_va != registered) {
        registered = sem_va;
        nv2a_pb_set_semaphore_target(sem_va);
        fprintf(stderr, "[D3D] GPU semaphore at 0x%08X (device 0x%08X)\n", sem_va, dev);
    }
}

void sub_00379AD0(void)
{
    uint32_t time = MEM32(g_esp + 4);
    uint32_t dev = MEM32(LOTD_D3D_DEVICE_PTR);

    if (dev) {
        uint32_t sem_va = MEM32(dev + 0x30);
        lotd_register_semaphore();
        if (sem_va && !fence_passed(dev, sem_va, time)) {
            if (time == MEM32(dev + 0x2C)) {      /* still in the unsubmitted part */
                PUSH32(g_esp, 0);
                PUSH32(g_esp, 0x00379AFFu);
                sub_003797E0();
            }
            ULONGLONG deadline = GetTickCount64() + 1000;
            unsigned spins = 0;
            while (!fence_passed(dev, sem_va, time)) {
                if (GetTickCount64() >= deadline) {
                    static unsigned timeouts;
                    if (timeouts++ < 16)
                        fprintf(stderr, "[D3D] BlockOnTime(0x%08X) timed out; semaphore 0x%08X, newest 0x%08X\n",
                                time, MEM32(sem_va), MEM32(dev + 0x2C));
                    break;
                }
                if (++spins < 64) YieldProcessor(); else SwitchToThread();
            }
        }
    }
    g_esp += 12;                                  /* ret 8 */
}

/* 0x12000: the engine's memory copy (dst, src, bytes; caller cleans up). The
 * original jumps into runs of MOVS instructions through a computed address,
 * which the translator cannot follow. */
void sub_00012000(void)
{
    uint8_t *base = (uint8_t *)g_xbox_mem_offset; const uint32_t *a = (const uint32_t *)(base + g_esp);
    uint32_t dst = a[1], src = a[2], n = a[3];
    if (n) memmove(base + dst, base + src, n);
    g_eax = 1; g_ecx = 0; g_esp += 4;
}
