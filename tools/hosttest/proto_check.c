/* Host-side check of the client's protocol decoder: reads a stream of
 * frames (u16 len, u8 type, payload) on stdin, decodes each with the real
 * src/proto.c and prints the result. Build: see tools/hosttest/run.sh */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/proto.h"
#include "../../src/sprites.h"

uint8_t host_vbuffer[240][320];
static unsigned long blits;

/* Touch the borrowed data so ASan catches stale pool pointers. */
void sprite_blit(const uint8_t *data, uint8_t h, int x, int y, uint8_t shift,
                 uint8_t *dst, uint8_t clip_h)
{
    assert(data[0] >= 1 && data[0] <= SPRITE_COLORS);
    (void)h; (void)x; (void)y; (void)shift; (void)dst; (void)clip_h;
    blits++;
}

static void check_sprite_pool(void)
{
    static const uint8_t pixel[] = {1, 20, 1, 0, 0x81, 0};
    msg_sprite_t m = {.w = 1, .h = 1, .len = sizeof pixel, .data = pixel, .n = sizeof pixel};
    sprite_batch_t batch = {0};
    for (unsigned i = 0; i < SPRITE_SLOTS; i++) {
        m.slot = i;
        m.base = i * sizeof pixel;
        sprites_receive(&m);
    }
    assert(sprites_loaded() == SPRITE_SLOTS);
    sprites_draw(&batch, 0, -1, 0);
    assert(!batch.handle);
    sprites_draw(&batch, 0, 0, 0);
    sprites_draw(&batch, SPRITE_SLOTS - 1, 1, 0);
    assert(batch.handle && blits == 2);
    sprites_end_draw(&batch);
    assert(!batch.handle && !batch.base);

    /* Relocate the last slot across the boundary between slots 0 and 1. */
    m.base = sizeof pixel - 1;
    sprites_receive(&m);
    assert(!sprites_slot_loaded(0) && !sprites_slot_loaded(1));
    assert(sprites_loaded() == SPRITE_SLOTS - 2);
    sprites_draw(&batch, m.slot, 0, 0);
    sprites_end_draw(&batch);
    assert(blits == 3);
    blits = 0;
    sprites_reset();
    assert(!sprites_loaded());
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
    fwrite(out, 1, proto_enc_hello(out, "Kai", NULL), stdout);
    {                                    /* naming a saved sign-in, then its proof */
        uint8_t sid[SESSION_ID_LEN], mac[PROOF_LEN];
        for (i = 0; i < SESSION_ID_LEN; i++)
            sid[i] = (uint8_t)(0xC0 + i);
        for (i = 0; i < PROOF_LEN; i++)
            mac[i] = i;
        fwrite(out, 1, proto_enc_hello(out, "Kai", sid), stdout);
        fwrite(out, 1, proto_enc_proof(out, mac), stdout);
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
    fwrite(out, 1, proto_enc_panel_op(out, PANEL_STATION, 1, 3, PK_ADD, NULL), stdout);
    fwrite(out, 1, proto_enc_panel_op(out, PANEL_STATION, 2, 5, PK_TEXT, "Kestrel"), stdout);
    if (proto_enc_panel_op(out, PANEL_STATION, 2, 5, PK_TEXT, "seventeen chars!!") ||
        proto_enc_panel_op(out, PANEL_STATION, 2, 5, PK_TEXT, "tab\there"))
        return 1;                                /* too long, unprintable: refused */
    fwrite(out, 1, proto_enc_target(out, 0x1234, TARGET_INTERCEPT), stdout);
    fwrite(out, 1, proto_enc_target(out, 0, 0), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_BUILD, 3, 1, ALLOY_DURASTEEL), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_REPAIR, SYS_HULL, 0, 0), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_BUILD, SYS_HULL, 0, ALLOY_TITANIUM), stdout);
    fwrite(out, 1, proto_enc_action(out, ACT_FIRE_AT_WILL), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_PART, SEC_FORE, 1, 0), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_UPGRADE, SEC_FORE, 0, 2), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_LOAD, SEC_FORE, 1, 8), stdout);
    fwrite(out, 1, proto_enc_systems_op(out, SYS_OP_HARDPOINT, SEC_PORT, 0, 0), stdout);
    fwrite(out, 1, proto_enc_manifest(out, manifest, 3), stdout);
    n = proto_enc_asset_header(out, TAG_SHIP, sizeof model, 0, sizeof model);
    fwrite(out, 1, n, stdout);
    fwrite(model, 1, sizeof model, stdout);
    /* a middle chunk of a 64 x 64 texture */
    n = proto_enc_asset_header(out, TAG_SHIP, ASSET_MAX_LEN, PROTO_ASSET_CHUNK, 3);
    fwrite(out, 1, n, stdout);
    fwrite("\x05\x06\xff", 1, 3, stdout);
    {
        static char longest[CHAT_MAX + 2];
        fwrite(out, 1, proto_enc_chat(out, "Hi all, o7!"), stdout);
        memset(longest, 'x', CHAT_MAX);
        fwrite(out, 1, proto_enc_chat(out, longest), stdout);
        longest[CHAT_MAX] = 'x';                 /* one too many: refused */
        if (proto_enc_chat(out, longest) || proto_enc_chat(out, "") ||
            proto_enc_chat(out, "tab\there"))
            return 1;
    }
    fwrite(out, 1, proto_enc_bye(out), stdout);
    return 0;
}

int main(int argc, char **argv)
{
    static uint8_t buf[PROTO_MAX_FRAME];
    static proto_msg_t m;
    unsigned long n = 0, bad = 0, sprites = 0, unloaded = 0, refs = 0, dangling = 0;
    unsigned long chats = 0, palettes = 0, notices = 0, panels = 0, tokens = 0, systems = 0;
    unsigned long parts = 0, parts_frames = 0, blackouts = 0, salvos = 0, gravs = 0, reds = 0, patrols = 0;
    unsigned parts_seen = 0;
    if (argc > 1 && strcmp(argv[1], "--enc") == 0)
        return encode_all();
    if (!sprites_open()) { printf("sprite pool AppVar not created\n"); return 2; }
    check_sprite_pool();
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
        } else if (m.type == MSG_PARTS) {
            /* the catalog in frames: in order, complete at total */
            const msg_list_t *l = &m.u.list;
            static part_t tmp[MAX_PARTS];
            if (l->first == 0)
                parts_seen = 0;
            if (l->first != parts_seen || !l->count) {
                printf("PARTS frame out of order (first %u, seen %u)\n", l->first, parts_seen);
                return 1;
            }
            if (proto_read_parts(l, tmp, MAX_PARTS) != l->count) {
                printf("PARTS: a row did not decode\n");
                return 1;
            }
            parts_seen += l->count;
            parts_frames++;
            if (parts_seen == l->total)
                printf("PARTS: %u parts in %lu frame(s)\n", parts_seen, parts_frames);
        } else if (m.type == MSG_STATUS) {
            blackouts += (m.u.status.flags2 & STF2_BLACKOUT) != 0;
            salvos += (m.u.status.flags2 & STF2_SALVO) != 0;
            gravs += m.u.status.grav != 0;
            reds += m.u.status.grav >= GRAV_RED;
            patrols += m.u.status.patrol_body != PATROL_NONE &&
                       m.u.status.patrol_done < m.u.status.patrol_need;
            if (m.u.status.grav_flat > 100) {
                printf("STATUS: grav_flat %u\n", m.u.status.grav_flat);
                return 1;
            }
        } else if (m.type == MSG_PART) {
            const msg_part_t *pt = &m.u.part;
            uint8_t i;
            parts++;
            printf("PART %u/%u part %u alloy %u: %u%% hp %u/%u takes %u/%u/%u%%, %u line(s), "
                   "%u upgrade(s), round %u of %u, \"%s\"\n",
                   pt->section, pt->slot, pt->part, pt->alloy, pt->health, pt->hp, pt->max_hp,
                   pt->resist[0], pt->resist[1], pt->resist[2], pt->nlines, pt->nups,
                   pt->munition, pt->nmuns, pt->text);
            for (i = 0; i < pt->nups; i++)
                if (pt->ups[i].level > pt->ups[i].max_level) {
                    printf("PART: upgrade level past its top\n");
                    return 1;
                }
        } else if (m.type == MSG_UI) {
            const msg_ui_t *pn = &m.u.ui;
            panels++;
            printf("UI %u/%u tab %u/%u flags 0x%02x: \"%s\" [%s] rows %u+%u of %u, sel %u, "
                   "\"%s\"\n", pn->class_, pn->sub, pn->tab, pn->ntabs, pn->flags, pn->title, pn->corner,
                   pn->first, pn->nrows, pn->total, pn->sel, pn->note);
            if (pn->nrows && (pn->flags & UI_F_SEL) &&
                (pn->sel < pn->first || pn->sel >= pn->first + pn->nrows)) {
                printf("UI: the selected row is outside the rows sent\n");
                return 1;
            }
            if (pn->first + pn->nrows > pn->total || (pn->ntabs && pn->tab >= pn->ntabs)) {
                printf("UI: window or tab out of range\n");
                return 1;
            }
        } else if (m.type == MSG_SYSTEMS) {
            systems++;
            printf("SYSTEMS flags 0x%02x: %u row(s), plates %u/%u/%u/%u/%u/%u, hull alloy %u "
                   "(rebuild %u plates, %u s), job %u/0x%02x (%u s) +%u queued, "
                   "kits %u (%u plates, mask 0x%02x), slots %u (first %u, %u s), \"%s\"\n",
                   m.u.systems.flags, m.u.systems.count, m.u.systems.plates[0],
                   m.u.systems.plates[1], m.u.systems.plates[2], m.u.systems.plates[3],
                   m.u.systems.plates[4], m.u.systems.plates[5],
                   m.u.systems.hull_alloy,
                   m.u.systems.hull_plates, m.u.systems.hull_build_s, m.u.systems.job,
                   m.u.systems.job_section, m.u.systems.job_left, m.u.systems.queued,
                   m.u.systems.kits, m.u.systems.slot_plates, m.u.systems.slot_mask,
                   m.u.systems.slot_jobs, m.u.systems.slot_section, m.u.systems.slot_left,
                   m.u.systems.text);
        } else if (m.type == MSG_PALETTE) {
            palettes++;
        } else if (m.type == MSG_CHALLENGE) {
            printf("CHALLENGE: nonce %02x..%02x\n", m.u.challenge.nonce[0],
                   m.u.challenge.nonce[NONCE_LEN - 1]);
        } else if (m.type == MSG_TOKENS) {
            tokens++;
            printf("TOKENS: id %02x.., key %u bytes\n", m.u.tokens.id[0], SESSION_KEY_LEN);
        } else if (m.type == MSG_CHAT) {
            chats++;
            printf("CHAT %02x %s: %s\n", m.u.chat.flags, m.u.chat.from, m.u.chat.text);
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
            sprite_batch_t batch = {0};
            const uint8_t *p = m.u.view.prims;
            uint8_t k;
            for (k = 0; k < m.u.view.count; k++) {
                if (p[0] == OP_SPRITE) {
                    refs++;
                    if (!sprites_slot_loaded(p[1])) {
                        dangling++;
                        printf("frame %lu: VIEW uses unloaded slot %u\n", n, p[1]);
                    }
                    sprites_draw(&batch, p[1], (int16_t)(p[2] | p[3] << 8), (int16_t)(p[4] | p[5] << 8));
                }
                p += 1 + proto_op_size(p[0]);
            }
            sprites_end_draw(&batch);
        }
    }
    sprites_close();
    printf("%lu frames, %lu not OK; %lu sprites (%lu rejected), %lu sprite ops "
           "(%lu unloaded), %lu blits, %lu palettes, %lu notices; STATUS: %lu blacked out, "
           "%lu firing at will, %lu with gravity (%lu red), %lu on patrol\n", n, bad, sprites,
           unloaded, refs, dangling, blits, palettes, notices, blackouts, salvos, gravs, reds,
           patrols);
    return bad || unloaded || dangling || chats != 3 || !palettes || !panels || !tokens || !systems ||
           !parts || !parts_frames || !blackouts || !salvos || !gravs || !reds || !patrols ? 1 : 0;
}
