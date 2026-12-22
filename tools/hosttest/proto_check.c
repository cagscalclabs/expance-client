/* Host-side check of the client's protocol decoder: reads a stream of
 * frames (u16 len, u8 type, payload) on stdin, decodes each with the real
 * src/proto.c and prints the result. Build: see tools/hosttest/run.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/proto.h"
#include "../../src/sprites.h"

uint8_t host_vbuffer[240][320];
static unsigned long blits;

/* the real blitter is eZ80 assembly; the host only counts calls */
void sprite_blit(const uint8_t *data, uint8_t h, int x, int y, uint8_t shift,
                 uint8_t *dst, uint8_t clip_h)
{
    (void)data; (void)h; (void)x; (void)y; (void)shift; (void)dst; (void)clip_h;
    blits++;
}

/* --enc: write one frame from every client encoder to stdout (binary) so
 * check_enc.py can decode them with the server's protocol module. */
static int encode_all(void)
{
    static uint8_t out[PROTO_ENC_MAX];
    static const uint8_t manifest[6] = {
        TAG_SHIP, ASSET_FMT_MODEL, TAG_PALETTE, ASSET_FMT_PALETTE, TAG_SHIP, ASSET_FMT_TEXTURE,
    };
    /* format, 3 verts, 2 edges, verts (fwd, right, up), edges (a, b, sec, col) */
    static const uint8_t model[3 + 9 + 8] = {
        ASSET_FMT_MODEL, 3, 2,
        60, 0, 0,   0xE2, 40, 0,   0xE2, 0xD8, 0,
        0, 1, SEC_FORE, 0,   0, 2, 255, 8,
    };
    design_t d;
    uint8_t s, i, n;

    memset(&d, 0, sizeof d);
    d.frame = 1;
    for (s = 0; s < NSECT; s++) {
        d.n[s] = (uint8_t)(s < 4 ? 2 : 1);
        for (i = 0; i < d.n[s]; i++)
            d.slot[s][i] = (uint8_t)(s * 2 + i + 1);
    }
    fwrite(out, 1, proto_enc_hello(out, "Kai", NULL, 0), stdout);
    {                                    /* with tokens: the refresh token follows */
        uint8_t sess[SESSION_TOKEN_LEN];
        for (i = 0; i < SESSION_TOKEN_LEN; i++)
            sess[i] = i;
        fwrite(out, 1, proto_enc_hello(out, "Kai", sess, 4), stdout);
        fwrite("rt-1", 1, 4, stdout);
    }
    fwrite(out, 1, proto_enc_ping(out, 0xBEEF), stdout);
    fwrite(out, 1, proto_enc_input(out, 7, 0x0121, 0xBEEF), stdout);
    fwrite(out, 1, proto_enc_scan(out), stdout);
    fwrite(out, 1, proto_enc_action(out, 3), stdout);
    fwrite(out, 1, proto_enc_view_ack(out, 0x1234), stdout);
    fwrite(out, 1, proto_enc_design(out, 1, &d), stdout);
    fwrite(out, 1, proto_enc_power_set(out, SYS_SHIELDS, 4), stdout);
    fwrite(out, 1, proto_enc_course(out, 129, 127, COURSE_CENTRE), stdout);
    fwrite(out, 1, proto_enc_course(out, 3, 250, 2), stdout);
    fwrite(out, 1, proto_enc_trade(out, 1, 12), stdout);
    fwrite(out, 1, proto_enc_trade(out, 1, -300), stdout);
    fwrite(out, 1, proto_enc_target(out, 0x1234, TARGET_INTERCEPT), stdout);
    fwrite(out, 1, proto_enc_target(out, 0, 0), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_BUILD, 3, 1, ALLOY_DURASTEEL), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_REPAIR, SYS_HULL, 0, 0), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_BUILD, SYS_HULL, 0, ALLOY_TITANIUM), stdout);
    fwrite(out, 1, proto_enc_manifest(out, manifest, 3), stdout);
    n = proto_enc_asset_header(out, TAG_SHIP, sizeof model, 0, sizeof model);
    fwrite(out, 1, n, stdout);
    fwrite(model, 1, sizeof model, stdout);
    /* a middle chunk of a 64 x 64 texture */
    n = proto_enc_asset_header(out, TAG_SHIP, ASSET_MAX_LEN, PROTO_ASSET_CHUNK, 3);
    fwrite(out, 1, n, stdout);
    fwrite("\x05\x06\xff", 1, 3, stdout);
    fwrite(out, 1, proto_enc_bye(out), stdout);
    return 0;
}

int main(int argc, char **argv)
{
    static uint8_t buf[PROTO_MAX_FRAME];
    static proto_msg_t m;
    unsigned long n = 0, bad = 0, sprites = 0, unloaded = 0, refs = 0, dangling = 0;
    unsigned long palettes = 0, notices = 0, markets = 0, tokens = 0, systems = 0;
    if (argc > 1 && strcmp(argv[1], "--enc") == 0)
        return encode_all();
    if (!sprites_open()) { printf("sprite pool AppVar not created\n"); return 2; }
    for (;;) {
        int lo = getchar(), hi;
        uint16_t len;
        proto_result_t r;
        if (lo == EOF) break;
        hi = getchar();
        len = (uint16_t)(lo | (hi << 8));
        if (len == 0 || len > PROTO_MAX_LEN) { printf("bad length %u\n", len); return 2; }
        if (fread(buf, 1, len, stdin) != len) { printf("truncated\n"); return 2; }
        r = proto_decode(buf[0], buf + 1, (uint16_t)(len - 1), &m);
        n++;
        if (r != PROTO_OK) {
            bad++;
            printf("frame %lu type 0x%02x len %u -> %s\n", n, buf[0], len,
                   r == PROTO_UNKNOWN ? "UNKNOWN" : "MALFORMED");
            continue;
        }
        if (m.type == MSG_SECTOR) {
            /* every body decodes; a named sector (the alpha world) prints them */
            body_t b;
            uint8_t i, named = 0;
            for (i = 0; i < m.u.sector.count; i++) {
                proto_sector_body(&m.u.sector, i, &b);
                if (strlen(b.name) > BODY_NAME_MAX) { printf("body name too long\n"); return 1; }
                named += b.name[0] != '\0';
            }
            if (named) {
                printf("SECTOR %u,%u: %u bodies, %u named:", m.u.sector.sx, m.u.sector.sy,
                       m.u.sector.count, named);
                for (i = 0; i < m.u.sector.count; i++) {
                    proto_sector_body(&m.u.sector, i, &b);
                    printf(" %s", b.name[0] ? b.name : "-");
                }
                printf("\n");
            }
        } else if (m.type == MSG_MARKET) {
            if (!markets++ || m.u.market.station != STATION_NONE)
                printf("MARKET station %u: %u item(s), hold %lu/%lu kg, \"%s\"\n",
                       m.u.market.station, m.u.market.count,
                       (unsigned long)m.u.market.cargo_kg, (unsigned long)m.u.market.hold_kg,
                       m.u.market.text);
        } else if (m.type == MSG_SYSTEMS) {
            systems++;
            printf("SYSTEMS flags 0x%02x: %u row(s), plates %u/%u/%u, hull alloy %u "
                   "(rebuild %u plates, %u s), job %u/0x%02x (%u s), \"%s\"\n",
                   m.u.systems.flags, m.u.systems.count, m.u.systems.plates[0],
                   m.u.systems.plates[1], m.u.systems.plates[2], m.u.systems.hull_alloy,
                   m.u.systems.hull_plates, m.u.systems.hull_build_s, m.u.systems.job,
                   m.u.systems.job_section, m.u.systems.job_left, m.u.systems.text);
        } else if (m.type == MSG_PALETTE) {
            palettes++;
        } else if (m.type == MSG_TOKENS) {
            tokens++;
            printf("TOKENS: session %u bytes, refresh %u bytes\n", SESSION_TOKEN_LEN,
                   m.u.tokens.rlen);
        } else if (m.type == MSG_NOTICE) {
            notices++;
            printf("NOTICE \"%s\": %u chars\n", m.u.notice.title, m.u.notice.len);
        } else if (m.type == MSG_SPRITE) {
            /* the client's own pool + RLE check must accept every sprite */
            sprites_receive(&m.u.sprite);
            if ((uint32_t)m.u.sprite.at + m.u.sprite.n == m.u.sprite.len) {
                sprites++;
                if (!sprites_slot_loaded(m.u.sprite.slot)) {
                    unloaded++;
                    printf("frame %lu: sprite slot %u rejected\n", n, m.u.sprite.slot);
                }
            }
        } else if (m.type == MSG_VIEW) {
            /* every SPRITE op must name a loaded slot */
            const uint8_t *p = m.u.view.prims;
            uint8_t k;
            for (k = 0; k < m.u.view.count; k++) {
                if (p[0] == OP_SPRITE) {
                    refs++;
                    if (!sprites_slot_loaded(p[1])) {
                        dangling++;
                        printf("frame %lu: VIEW uses unloaded slot %u\n", n, p[1]);
                    }
                    sprites_draw(p[1], (int16_t)(p[2] | p[3] << 8), (int16_t)(p[4] | p[5] << 8));
                }
                p += 1 + proto_op_size(p[0]);
            }
        }
    }
    printf("%lu frames, %lu not OK; %lu sprites (%lu rejected), %lu sprite ops "
           "(%lu unloaded), %lu blits, %lu palettes, %lu notices\n", n, bad, sprites,
           unloaded, refs, dangling, blits, palettes, notices);
    return bad || unloaded || dangling || !palettes || !markets || !tokens || !systems ? 1 : 0;
}
