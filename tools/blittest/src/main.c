/* Blit every case of ../hosttest/blit_vectors.h onto a 0x5A background
 * and compare the FNV-1a hash of the 320 x 192 viewport with the one the
 * Python reference computed. Results on the debug console and the LCD. */
#include <debug.h>
#include <graphx.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <ti/getcsc.h>

#include "../../hosttest/blit_vectors.h"

void sprite_blit(const uint8_t *data, uint8_t h, int x, int y, uint8_t shift,
                 uint8_t *dst, uint8_t clip_h);

static uint32_t fnv(const uint8_t *p, unsigned n)
{
    uint32_t h = 0x811C9DC5u;
    while (n--)
        h = (h ^ *p++) * 0x01000193u;
    return h;
}

int main(void)
{
    unsigned i, pass = 0;
    char line[40];
    uint8_t *buf;

    gfx_Begin();
    gfx_SetDrawBuffer();
    buf = &gfx_vbuffer[0][0];
    for (i = 0; i < BLIT_VECTORS; i++) {
        uint32_t h;
        memset(buf, 0x5A, 320u * 192u);
        sprite_blit(blit_vectors[i].data, blit_vectors[i].h, blit_vectors[i].x,
                    blit_vectors[i].y, blit_vectors[i].shift, buf, 192);
        h = fnv(buf, 320u * 192u);
        if (h == blit_vectors[i].hash)
            pass++;
        dbg_printf("case %u: %ux%u shift %u at %d,%d: %s (%08lx)\n", i,
                   blit_vectors[i].w, blit_vectors[i].h, blit_vectors[i].shift,
                   blit_vectors[i].x, blit_vectors[i].y,
                   h == blit_vectors[i].hash ? "ok" : "MISMATCH", (unsigned long)h);
    }
    dbg_printf("blittest: %u/%u passed\n", pass, (unsigned)BLIT_VECTORS);
    for (i = 0; i < BLIT_BENCH; i++) {
        unsigned k, s = 1u << blit_bench[i].shift;
        unsigned side = blit_bench[i].h * s;
        clock_t t0 = clock();
        for (k = 0; k < 10; k++)
            sprite_blit(blit_bench[i].data, blit_bench[i].h, (int)(160 - side / 2),
                        (int)(96 - side / 2), blit_bench[i].shift, buf, 192);
        dbg_printf("bench %u: %ux%u at scale %u (%u px square): %lu ms per blit\n", i,
                   blit_bench[i].h, blit_bench[i].h, s, side,
                   (unsigned long)((clock() - t0) * 100u / CLOCKS_PER_SEC));
    }
    gfx_SetColor(0);
    gfx_FillRectangle(0, 192, 320, 48);
    sprintf(line, "blittest %u/%u", pass, (unsigned)BLIT_VECTORS);
    gfx_SetTextTransparentColor(0x5A);   /* the default (255) would hide FG 255 */
    gfx_SetTextFGColor(255);
    gfx_PrintStringXY(line, 4, 200);
    gfx_SwapDraw();
    while (!os_GetCSC())
        ;
    gfx_End();
    return 0;
}
