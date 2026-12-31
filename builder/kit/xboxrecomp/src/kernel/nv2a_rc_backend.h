/* Render back end that receives everything a batch needs to be drawn on a real
 * GPU: transformed vertices with an index list, all four texture stages and
 * the register combiners. (nv2a_backend.h passes stage 0 and the diffuse
 * colour only.) Added for the Land of the Dead port; called on the executor
 * thread. */
#ifndef NV2A_RC_BACKEND_H
#define NV2A_RC_BACKEND_H
#include <stdint.h>
#include "nv2a_backend.h"
#include "nv2a_combiner.h"
#include "nv2a_vsh_interp.h"

typedef struct {
    uint32_t offset, width, height, pitch, color, addr_u, addr_v, palette, levels, filter, border;
    int border_color, cube, valid;
} Nv2aRcTex;

typedef struct {
    Nv2aSurface s;                      /* color_va, clip size, pitch ... */
    uint32_t clip_x, clip_y, format;    /* format: SET_SURFACE_FORMAT */
    Nv2aRenderState rs;
    Nv2aCombiner rc;
    int rc_seen;                        /* 0: stage 0 texel * diffuse */
    uint32_t clip_plane_mode, fog_color;/* fog_color: R in bits 0-7 */
    Nv2aRcTex tex[4];
    const uint32_t *reg;                /* last value of every method, by method/4 */
    /* pos: surface pixels already divided by w, w kept; fog[0]: fog factor */
    const Nv2aVshOutput *v;
    uint32_t nv;
    const uint32_t *idx;                /* triangle list */
    uint32_t ni;
} Nv2aRcDraw;

typedef struct {
    void (*draw)(const Nv2aRcDraw *d);
    /* x0..y1: the rectangle to clear, real pixels, end exclusive */
    void (*clear)(const Nv2aRcDraw *d, uint32_t flags, uint32_t argb, uint32_t zstencil,
                  uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1);
    void (*flip)(uint32_t color_va, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
} Nv2aRcBackend;

void nv2a_rc_backend_register(const Nv2aRcBackend *b);
#endif
