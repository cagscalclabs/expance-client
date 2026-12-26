#include "sprites.h"
#include "util.h"

#include <string.h>

#include <fileioc.h>
#include <graphx.h>
#ifdef EXPANCE_PROBE
#include <debug.h>
#include <ti/vars.h>
#endif

typedef struct {
    uint16_t base, len;
    uint8_t  w, h, flags;
    uint8_t  next;  /* zero = unloaded, 1..64 = slot + 1, END = last */
} slot_t;

/* The pool lives in a temporary RAM AppVar (SPRITE_APPVAR), not in .bss:
 * the toolchain's .bss/heap window is shared with lwIP's 24 KB heap. The OS
 * moves RAM variables when any is created, resized, deleted or archived
 * (EXPSAVE is archived mid-session), and lwIP can do so whenever it is
 * serviced. So a draw batch borrows the pool only between two pumps: a stale
 * pointer would feed sprite_blit, which trusts its data, any bytes at all. */
#define SLOT_END (SPRITE_SLOTS + 1)
static uint8_t loaded_head = SLOT_END;
static slot_t  slots[SPRITE_SLOTS];
static bool    pool_ready;
uint8_t        sprites_changed[2][SPRITE_MASK];

static void changed(uint8_t slot)
{
    uint8_t bit = (uint8_t)(1u << (slot & 7));
    sprites_changed[0][slot >> 3] |= bit;
    sprites_changed[1][slot >> 3] |= bit;
}

void sprites_reset(void)
{
    loaded_head = SLOT_END;
    memset(slots, 0, sizeof slots);
    memset(sprites_changed, 0xFF, sizeof sprites_changed);
}

bool sprites_open(void)
{
    uint8_t h;
    sprites_reset();
    pool_ready = false;
    h = ti_Open(SPRITE_APPVAR, "w");            /* replaces a stale one */
    if (!h)
        return false;
    pool_ready = ti_Resize(SPRITE_POOL, h) == (int)SPRITE_POOL;
#ifdef EXPANCE_PROBE
    {
        void *f;
        (void)f;
        dbg_printf("sprites_open: h=%u ready=%u size=%u free=%lu\n", h, pool_ready,
                   ti_GetSize(h), (unsigned long)os_MemChk(&f));
    }
#endif
    ti_Close(h);
    if (!pool_ready)
        ti_Delete(SPRITE_APPVAR);
    return pool_ready;
}

void sprites_close(void)
{
    sprites_reset();
    if (pool_ready)
        ti_Delete(SPRITE_APPVAR);
    pool_ready = false;
}

/* Is data[0..len) a colour table and exactly h well-formed rows no wider
 * than w, every pixel value inside the table? Run once per sprite so the
 * assembly blitter can trust the bytes. */
static bool rle_ok(const uint8_t *p, uint16_t len, uint8_t w, uint8_t h)
{
    const uint8_t *end = p + len;
    uint8_t ncol, y;

    if (len < 1)
        return false;
    ncol = *p++;
    if (ncol < 1 || ncol > SPRITE_COLORS || (unsigned)(end - p) < ncol)
        return false;
    p += ncol;
    for (y = 0; y < h; y++) {
        uint8_t nseg;
        unsigned x = 0;
        if (p >= end)
            return false;
        nseg = *p++;
        while (nseg--) {
            uint8_t code, n;
            if (end - p < 2)
                return false;
            x += p[0];
            code = p[1];
            p += 2;
            n = code & 0x7F;
            if (!n)
                return false;
            x += n;
            if (x > w)
                return false;
            if (code & 0x80) {
                if (p >= end || *p >= ncol)
                    return false;
                p++;
            } else {
                uint8_t nb = (uint8_t)((n + 1) >> 1), i;
                if ((unsigned)(end - p) < nb)
                    return false;
                for (i = 0; i < nb; i++) {
                    uint8_t b = p[i];
                    if ((b >> 4) >= ncol)
                        return false;
                    /* an odd count's last low nibble is padding (0) */
                    if ((i + 1 < nb || !(n & 1)) && (b & 15) >= ncol)
                        return false;
                    if (i + 1 == nb && (n & 1) && (b & 15))
                        return false;
                }
                p += nb;
            }
        }
    }
    return p == end;
}

void sprites_receive(const msg_sprite_t *m)
{
    uint16_t lo = (uint16_t)(m->base + m->at);
    uint16_t hi = (uint16_t)(lo + m->n);       /* <= SPRITE_POOL (checked) */
    uint8_t h, *link;
    slot_t *s = &slots[m->slot];

    if (!pool_ready)
        return;
    h = ti_Open(SPRITE_APPVAR, "r+");
    if (!h) {                                   /* deleted under us: start over */
        sprites_reset();
        return;
    }

    /* Walk only loaded slots. Remove the destination even if its old
     * bytes are elsewhere, and invalidate every overlapping range. */
    link = &loaded_head;
    while (*link != SLOT_END) {
        slot_t *o = &slots[*link - 1];
        if (o == s || (o->base < hi && lo < (uint16_t)(o->base + o->len))) {
            *link = o->next;
            o->next = 0;
            changed((uint8_t)(o - slots));
        } else {
            link = &o->next;
        }
    }
    changed(m->slot);
    s->base = m->base;
    s->len = m->len;
    s->w = m->w;
    s->h = m->h;
    s->flags = m->flags;
    /* the data pointer is at the handle's offset: seek to the sprite first */
    if (ti_Seek(lo, SEEK_SET, h) != EOF && ti_Write(m->data, m->n, 1, h) == 1 &&
        (uint32_t)m->at + m->n == m->len && ti_Seek(m->base, SEEK_SET, h) != EOF &&
        rle_ok((const uint8_t *)ti_GetDataPtr(h), m->len, m->w, m->h)) {
        s->next = loaded_head;
        loaded_head = m->slot + 1;
    }
    ti_Close(h);
}

void sprites_end_draw(sprite_batch_t *batch)
{
    if (batch->handle) {
        ti_Close(batch->handle);
        batch->handle = 0;
        batch->base = NULL;
    }
}

void sprites_draw(sprite_batch_t *batch, uint8_t slot, int x, int y)
{
    const slot_t *s;
    uint8_t shift;
    int size;

    if (slot >= SPRITE_SLOTS)
        return;
    s = &slots[slot];
    if (!s->next)
        return;
    shift = (uint8_t)((s->flags >> SPRITE_SCALE_SHIFT) & 3u);
    /* wholly off the viewport: nothing to do */
    size = (int)s->w << shift;
    if (x >= VIEW_W || y >= VIEW_H || x + size <= 0 || y + ((int)s->h << shift) <= 0)
        return;
    {
        if (!batch->handle) {
            PROBE_T0();
            batch->handle = ti_Open(SPRITE_APPVAR, "r");
            if (!batch->handle)
                return;
            batch->base = ti_GetDataPtr(batch->handle);
            PROBE_LAP(PR_OPEN);
        }
#ifdef EXPANCE_PROBE
        probe_ms[PR_PX] += ((uint32_t)s->w * s->h) << (2 * shift);
#endif
        sprite_blit(batch->base + s->base, s->h, x, y, shift,
                    &gfx_vbuffer[0][0], VIEW_H);
    }
}

bool sprites_size(uint8_t slot, int *w, int *h)
{
    const slot_t *s;
    uint8_t shift;
    if (slot >= SPRITE_SLOTS || !slots[slot].next)
        return false;
    s = &slots[slot];
    shift = (uint8_t)((s->flags >> SPRITE_SCALE_SHIFT) & 3u);
    *w = (int)s->w << shift;
    *h = (int)s->h << shift;
    return true;
}

bool sprites_slot_loaded(uint8_t slot)
{
    return slot < SPRITE_SLOTS && slots[slot].next;
}

uint8_t sprites_loaded(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < SPRITE_SLOTS; i++)
        n += (slots[i].next != 0);
    return n;
}
