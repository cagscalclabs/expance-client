#include "assets.h"
#include "game.h"
#include "net.h"
#include "proto.h"

#include <string.h>

#include <fileioc.h>

#define MAGIC_LEN 13

/* Where each is in the AppVar, not a pointer to it: the OS moves its RAM
 * variables, and lwIP can make it do so whenever it is serviced. */
typedef struct {
    uint16_t at, len;       /* at the format byte; at 0 = none */
    uint8_t  format;
} asset_t;

static asset_t table[ASSET_MAX_TAG + 1];
static uint8_t count, rejected;

uint8_t assets_load(void)
{
    uint8_t h;
    const uint8_t *p;
    uint16_t size, pos;

    memset(table, 0, sizeof table);
    count = rejected = 0;
    h = ti_Open(ASSETS_APPVAR, "r");
    if (!h)
        return 0;
    size = ti_GetSize(h);
    p = (const uint8_t *)ti_GetDataPtr(h);
    ti_Close(h);            /* (nothing below moves it) */
    if (!p || size < MAGIC_LEN || memcmp(p, ASSETS_MAGIC, MAGIC_LEN) != 0)
        return 0;

    pos = MAGIC_LEN;
    while ((uint16_t)(size - pos) >= 3u) {
        uint8_t tag = p[pos];
        uint16_t len = (uint16_t)(p[pos + 1] | ((uint16_t)p[pos + 2] << 8));
        const uint8_t *v = p + pos + 3;
        bool ok;

        pos += 3;
        if (len > (uint16_t)(size - pos)) {
            rejected++;          /* truncated: stop here */
            break;
        }
        pos += len;
        /* only the ship (model, mesh or texture) and the palette: the
         * server draws everything else with its default art */
        ok = len && len <= ASSET_MAX_LEN &&
             (tag == TAG_SHIP ? (v[0] == ASSET_FMT_MODEL ? proto_model_ok(v, len)
                                 : v[0] == ASSET_FMT_MESH ? proto_mesh_ok(v, len)
                                 : proto_texture_ok(v, len))
              : tag == TAG_PALETTE && proto_palette_ok(v, len));
        if (!ok) {
            rejected++;
            continue;
        }
        if (!table[tag].at)
            count++;
        table[tag].at = (uint16_t)(v - p);   /* a later entry for a tag wins */
        table[tag].len = len;
        table[tag].format = v[0];
    }
    return count;
}

uint8_t assets_count(void)
{
    return count;
}

uint8_t assets_rejected(void)
{
    return rejected;
}

/* Copy n bytes at `at` of the AppVar, wherever it is now. */
static bool read_at(uint8_t *to, uint16_t at, uint16_t n)
{
    uint8_t h = ti_Open(ASSETS_APPVAR, "r");
    bool ok = h && ti_Seek(at, SEEK_SET, h) != EOF && ti_Read(to, n, 1, h) == 1;
    if (h)
        ti_Close(h);
    if (!ok)
        net_fail("EXPASSET could not be read");
    return ok;
}

bool assets_send(void)
{
    /* A chunk is sent from a copy, as sending it services lwIP. The VIEW
     * buffer is free: the session has only begun. */
    uint8_t *const chunk = world.view;
    _Static_assert(VIEW_BUF >= PROTO_ASSET_CHUNK, "a chunk fits the VIEW buffer");
    uint8_t entries[2 * (ASSET_MAX_TAG + 1)];
    uint8_t buf[PROTO_ENC_MAX];
    uint8_t tag, n = 0;

    if (!count)
        return true;
    for (tag = 0; tag <= ASSET_MAX_TAG; tag++) {
        if (!table[tag].at)
            continue;
        entries[2 * n] = tag;
        entries[2 * n + 1] = table[tag].format;
        n++;
    }
    if (!net_send_big(buf, proto_enc_manifest(buf, entries, n), NULL, 0))
        return false;
    /* every asset goes up, in chunks: the server renders models, meshes
     * and textures alike into sprites */
    for (tag = 0; tag <= ASSET_MAX_TAG; tag++) {
        const asset_t *a = &table[tag];
        uint16_t at;
        if (!a->at)
            continue;
        for (at = 0; at < a->len; at = (uint16_t)(at + PROTO_ASSET_CHUNK)) {
            uint16_t n = (uint16_t)(a->len - at);
            uint8_t hl;
            if (n > PROTO_ASSET_CHUNK)
                n = PROTO_ASSET_CHUNK;
            hl = proto_enc_asset_header(buf, tag, a->len, at, n);
            if (!hl || !read_at(chunk, (uint16_t)(a->at + at), n) ||
                !net_send_big(buf, hl, chunk, n))
                return false;
        }
    }
    return true;
}
