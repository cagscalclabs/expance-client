#include "proto.h"

#include <string.h>

/* ---- byte reader ---------------------------------------------------- */

typedef struct {
    const uint8_t *p;
    uint16_t       left;
    bool           bad;
} reader_t;

static void rd_init(reader_t *r, const uint8_t *p, uint16_t len)
{
    r->p = p;
    r->left = len;
    r->bad = false;
}

static uint8_t rd_u8(reader_t *r)
{
    if (r->left < 1) {
        r->bad = true;
        return 0;
    }
    r->left--;
    return *r->p++;
}

static uint16_t rd_u16(reader_t *r)
{
    uint16_t v;
    if (r->left < 2) {
        r->bad = true;
        r->left = 0;
        return 0;
    }
    v = (uint16_t)(r->p[0] | ((uint16_t)r->p[1] << 8));
    r->p += 2;
    r->left -= 2;
    return v;
}

static uint32_t rd_u32(reader_t *r)
{
    uint32_t v;
    if (r->left < 4) {
        r->bad = true;
        r->left = 0;
        return 0;
    }
    v = proto_u32(r->p);
    r->p += 4;
    r->left -= 4;
    return v;
}

static bool rd_skip(reader_t *r, uint16_t n)
{
    if (r->left < n) {
        r->bad = true;
        r->left = 0;
        return false;
    }
    r->p += n;
    r->left -= n;
    return true;
}

/* u8 length + bytes. Stores at most cap chars (NUL-terminated), replaces
 * any byte outside 0x20-0x7E with '?', and always consumes the full
 * string from the wire. dst may be NULL to just skip it. */
static void rd_str(reader_t *r, char *dst, uint8_t cap)
{
    uint8_t n = rd_u8(r);
    uint8_t i, kept = 0;

    if (r->bad || r->left < n) {
        r->bad = true;
        r->left = 0;
        if (dst)
            dst[0] = '\0';
        return;
    }
    if (dst) {
        for (i = 0; i < n; i++) {
            char c = (char)r->p[i];
            if (kept < cap)
                dst[kept++] = proto_char_ok(c) ? c : '?';
        }
        dst[kept] = '\0';
    }
    r->p += n;
    r->left -= n;
}

/* design blob; d may be NULL to validate only */
static void rd_design(reader_t *r, design_t *d)
{
    uint8_t s, i, frame = rd_u8(r);
    if (d)
        d->frame = frame;
    for (s = 0; s < NSECT; s++) {
        uint8_t n = rd_u8(r);
        if (n > MAX_SLOTS) {
            r->bad = true;
            return;
        }
        if (d)
            d->n[s] = n;
        for (i = 0; i < n; i++) {
            uint8_t p = rd_u8(r);
            if (d)
                d->slot[s][i] = p;
        }
        if (d)
            for (; i < MAX_SLOTS; i++)
                d->slot[s][i] = 0;
    }
}

int16_t proto_i16(const uint8_t *p)
{
    return (int16_t)(p[0] | ((uint16_t)p[1] << 8));
}

uint32_t proto_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint8_t clamp100(uint8_t v)
{
    return v > 100 ? 100 : v;
}

/* ---- decoders ------------------------------------------------------- */

/* The decoders stay functions of their own: inlined into proto_decode()
 * (each has one caller) they make one 13 KB function whose frame is past
 * ix+-128, and the program 5 KB bigger. It must leave 16 KB of RAM free
 * for the sprite pool. */
#define DECODER static __attribute__((noinline)) proto_result_t

DECODER dec_sector(reader_t *r, msg_sector_t *m)
{
    uint8_t i;
    m->sx = rd_u8(r);
    m->sy = rd_u8(r);
    m->seed = rd_u16(r);
    m->count = rd_u8(r);
    m->stations = m->stars = 0;
    if (r->bad || m->count > PROTO_MAX_BODIES)
        return PROTO_MALFORMED;
    m->bodies = r->p;
    for (i = 0; i < m->count; i++) {        /* variable length: walk them */
        uint8_t kind, n;
        if (r->left < BODY_BYTES + 1)
            return PROTO_MALFORMED;
        kind = r->p[0];
        n = r->p[BODY_BYTES];
        if (n > BODY_NAME_MAX || !rd_skip(r, BODY_BYTES + 1 + n))
            return PROTO_MALFORMED;
        if (kind == BODY_STATION) m->stations++;
        if (kind == BODY_STAR) m->stars++;
    }
    return PROTO_OK;
}

void proto_sector_body(const msg_sector_t *s, uint8_t i, body_t *b)
{
    const uint8_t *p = s->bodies;
    uint8_t j, n;
    while (i--)                             /* validated by dec_sector */
        p += BODY_BYTES + 1 + p[BODY_BYTES];
    b->kind = p[0];
    b->x = (int32_t)proto_u32(p + 1);
    b->y = (int32_t)proto_u32(p + 5);
    b->z = (int32_t)proto_u32(p + 9);
    b->radius_km = proto_u32(p + 13);
    n = p[BODY_BYTES];
    for (j = 0; j < n; j++) {
        char c = (char)p[BODY_BYTES + 1 + j];
        b->name[j] = proto_char_ok(c) ? c : '?';
    }
    b->name[n] = '\0';
}

DECODER dec_status(reader_t *r, msg_status_t *m)
{
    uint8_t i;
    m->id = rd_u16(r);
    m->sx = rd_u8(r);
    m->sy = rd_u8(r);
    m->x = (int32_t)rd_u32(r);
    m->y = (int32_t)rd_u32(r);
    m->z = (int32_t)rd_u32(r);
    m->heading = rd_u8(r);
    m->flags = rd_u8(r);
    m->speed = rd_u32(r);
    m->set_speed = rd_u32(r);
    m->max_speed = rd_u32(r);
    m->warp_set = rd_u8(r);
    m->warp_max = rd_u8(r);
    m->warp_now = rd_u8(r);
    m->capacitor = clamp100(rd_u8(r));
    m->shields = rd_u8(r);
    m->hull = clamp100(rd_u8(r));
    if (m->shields != SHIELDS_NONE)
        m->shields = clamp100(m->shields);
    for (i = 0; i < NSECT; i++) {
        m->sec[i].structure = clamp100(rd_u8(r));
        m->sec[i].armor = clamp100(rd_u8(r));
        m->sec[i].heat = rd_u8(r);
        if (m->sec[i].heat > 250) m->sec[i].heat = 250;
    }
    m->weapon_sel = rd_u8(r);
    m->nweapons = rd_u8(r);
    if (r->bad || m->nweapons > MAX_WEAPONS)
        return PROTO_MALFORMED;
    for (i = 0; i < m->nweapons; i++) {
        wire_weapon_t *w = &m->weapons[i];
        w->part = rd_u8(r);
        w->section = rd_u8(r);
        w->state = rd_u8(r);
        w->ammo = rd_u8(r);
        w->ready = clamp100(rd_u8(r));
        w->reserve = rd_u16(r);
        if (w->section >= NSECT || w->state > WS_SCRAMBLED)
            return PROTO_MALFORMED;
    }
    m->target_id = rd_u16(r);
    m->target_range = rd_u32(r);
    m->target_hull = rd_u8(r);
    if (m->target_hull != READ_ERR)
        m->target_hull = clamp100(m->target_hull);
    m->credits = rd_u32(r);
    m->flags2 = rd_u8(r);
    m->grav = rd_u8(r);
    m->grav_dir = rd_u8(r);
    m->grav_flat = clamp100(rd_u8(r));
    m->patrol_sx = rd_u8(r);
    m->patrol_sy = rd_u8(r);
    m->patrol_body = rd_u8(r);
    m->patrol_done = rd_u8(r);
    m->patrol_need = rd_u8(r);
    for (i = 0; i < NSECT; i++) {
        m->shield[i] = rd_u8(r);
        if (m->shield[i] != SHIELDS_NONE)
            m->shield[i] = m->shield[i] > 200 ? 200 : m->shield[i];   /* over 100: overcharged */
    }
    m->gas = rd_u8(r);
    m->multi = rd_u8(r);
    for (i = 0; i < EXTRA_MAX; i++)
        m->extra[i] = rd_u16(r);
    m->orders = rd_u8(r);
    if (r->bad)
        return PROTO_MALFORMED;
    if (m->weapon_sel != 0xFF && m->weapon_sel >= m->nweapons)
        m->weapon_sel = 0xFF;
    return PROTO_OK;
}

DECODER dec_longscan(reader_t *r, msg_longscan_t *m)
{
    m->count = rd_u8(r);
    if (r->bad || m->count > MAX_SCAN || r->left < (uint16_t)m->count * 5u)
        return PROTO_MALFORMED;
    m->entries = r->p;
    return PROTO_OK;
}

uint8_t proto_op_size(uint8_t op)
{
    switch (op) {
    case OP_LINE:    return 9;
    case OP_DOT:     return 6;
    case OP_DISC:    return 7;
    case OP_RING:    return 7;
    case OP_BRACKET: return 6;
    case OP_ARROW:   return 2;
    case OP_CROSS:   return 6;
    case OP_SPRITE:  return 5;
    default:         return 0;
    }
}

DECODER dec_view(reader_t *r, msg_view_t *m)
{
    uint8_t i;
    uint16_t slid = 0;
    const uint8_t *start;

    m->tick = rd_u16(r);
    m->flags = rd_u8(r);
    m->turn = rd_u8(r);
    m->in_seq = rd_u8(r);
    m->in_age = rd_u16(r);
    m->nslides = rd_u8(r);
    m->count = rd_u8(r);
    if (m->flags & VIEWF_GLOW) {
        glow_t *g = &m->glow;
        g->x = (int16_t)rd_u16(r);
        g->y = (int16_t)rd_u16(r);
        g->r0 = rd_u16(r);
        g->r = rd_u16(r);
        for (i = 0; i < 3; i++)
            g->core[i] = rd_u8(r);
        for (i = 0; i < 3; i++)
            g->ambient[i] = rd_u8(r);
        if (r->bad || g->r > GLOW_R_MAX || g->r0 > g->r || g->x > 2 * GLOW_R_MAX ||
            g->x < -2 * GLOW_R_MAX || g->y > 2 * GLOW_R_MAX || g->y < -2 * GLOW_R_MAX)
            return PROTO_MALFORMED;
    }
    m->slides = r->p;
    if (r->bad || m->count > MAX_PRIMS || m->nslides > MAX_SLIDES ||
        r->left < 2u * m->nslides)
        return PROTO_MALFORMED;
    for (i = 0; i < m->nslides; i++)
        slid = (uint16_t)(slid + m->slides[2 * i]);
    if (slid > m->count)
        return PROTO_MALFORMED;
    rd_skip(r, (uint16_t)(2u * m->nslides));
    start = r->p;
    for (i = 0; i < m->count; i++) {
        uint8_t op = rd_u8(r);
        uint8_t n = proto_op_size(op);
        if (r->bad || !n || r->left < n)
            return PROTO_MALFORMED;
        /* first field: a colour, or for SPRITE a slot */
        if (op == OP_SPRITE ? r->p[0] >= SPRITE_SLOTS : r->p[0] >= NUM_COLORS)
            return PROTO_MALFORMED;
        rd_skip(r, n);
    }
    m->prims = start;
    m->len = (uint16_t)(r->p - start);
    return PROTO_OK;
}

DECODER dec_contacts(reader_t *r, msg_contacts_t *m)
{
    m->count = rd_u8(r);
    if (r->bad || m->count > MAX_CONTACTS ||
        r->left < (uint16_t)m->count * CONTACT_BYTES)
        return PROTO_MALFORMED;
    m->entries = r->p;
    return PROTO_OK;
}

DECODER dec_power(reader_t *r, msg_power_t *m)
{
    uint8_t i;
    m->gen = rd_u16(r);
    m->gen_max = rd_u16(r);
    m->demand = rd_u16(r);
    m->cap = rd_u16(r);
    m->cap_max = rd_u16(r);
    m->n = rd_u8(r);
    if (r->bad || m->n > MAX_SYSTEMS)
        return PROTO_MALFORMED;
    for (i = 0; i < m->n; i++) {
        wire_system_t *s = &m->sys[i];
        s->system = rd_u8(r);
        s->level = rd_u8(r);
        s->draw = rd_u16(r);
        s->supplied = clamp100(rd_u8(r));
        if (s->level > LEVEL_MAX)
            s->level = LEVEL_MAX;
    }
    m->gas = rd_u16(r);
    m->gas_min = rd_u16(r);
    return r->bad ? PROTO_MALFORMED : PROTO_OK;
}

/* Walk a catalog list once to check it is well formed. */
DECODER dec_list(reader_t *r, uint8_t type, msg_list_t *m)
{
    uint8_t i;
    m->credits = 0;
    m->total = m->first = 0;
    if (type == MSG_FRAMES)
        m->credits = rd_u32(r);
    if (type == MSG_PARTS) {          /* one frame of the catalog: first.. of total */
        m->total = rd_u8(r);
        m->first = rd_u8(r);
    }
    m->count = rd_u8(r);
    if (r->bad || (type == MSG_PARTS && (unsigned)m->first + m->count > m->total))
        return PROTO_MALFORMED;
    m->p = r->p;
    for (i = 0; i < m->count && !r->bad; i++) {
        switch (type) {
        case MSG_PARTS:
            rd_skip(r, 1);
            rd_str(r, NULL, 0);
            rd_str(r, NULL, 0);
            rd_skip(r, 7);          /* cat, u16 cost, mass, i16 power, mask */
            rd_str(r, NULL, 0);
            break;
        case MSG_FRAMES:
            rd_skip(r, 1);
            rd_str(r, NULL, 0);
            rd_skip(r, NSECT + 8);  /* slots, structure, keel, mass, cost */
            break;
        default: /* TEMPLATES */
            rd_str(r, NULL, 0);
            rd_str(r, NULL, 0);
            rd_design(r, NULL);
            break;
        }
    }
    if (type == MSG_TEMPLATES && !r->bad && rd_u8(r))
        rd_design(r, NULL);
    m->len = (uint16_t)(r->p - m->p);
    return r->bad ? PROTO_MALFORMED : PROTO_OK;
}

static void dec_design_result(reader_t *r, msg_design_result_t *m)
{
    uint8_t i;
    m->mode = rd_u8(r);
    m->ok = rd_u8(r);
    m->price = rd_u32(r);
    m->charge = (int32_t)rd_u32(r);
    m->credits = rd_u32(r);
    m->mass = rd_u16(r);
    m->gen = rd_u16(r);
    m->draw = rd_u16(r);
    m->max_speed = rd_u32(r);
    m->warp_max = rd_u8(r);
    m->accel = rd_u8(r);
    m->turn = rd_u8(r);
    m->rockets = rd_u8(r);
    m->shields = rd_u8(r);
    m->capacitor = rd_u16(r);
    m->hold_kg = rd_u32(r);
    for (i = 0; i < NSECT; i++)
        m->armor[i] = rd_u8(r);
    rd_str(r, m->text, PROTO_TEXT_MAX);
}

DECODER dec_ui(reader_t *r, msg_ui_t *m)
{
    uint8_t i, n;
    m->class_ = rd_u8(r);
    m->sub = rd_u8(r);
    m->tab = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PANEL_TABS_MAX)
        return PROTO_MALFORMED;
    m->ntabs = n;
    for (i = 0; i < n; i++)
        rd_str(r, m->tabs[i], PANEL_TAB_LEN);
    m->sel = rd_u8(r);
    m->flags = rd_u8(r);
    m->keymask = rd_u8(r);
    rd_str(r, m->title, sizeof m->title - 1);
    rd_str(r, m->corner, sizeof m->corner - 1);
    rd_str(r, m->info, sizeof m->info - 1);
    n = rd_u8(r);
    if (r->bad || n > PANEL_COLS_MAX)
        return PROTO_MALFORMED;
    m->ncols = n;
    for (i = 0; i < n; i++)
        m->cols[i] = rd_u8(r);
    rd_str(r, m->heads, sizeof m->heads - 1);
    m->total = rd_u8(r);
    m->first = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PANEL_ROWS_MAX)
        return PROTO_MALFORMED;
    m->nrows = n;
    for (i = 0; i < n; i++) {
        m->rows[i].flags = rd_u8(r);
        rd_str(r, m->rows[i].cells, PANEL_CELL_MAX);
    }
    rd_str(r, m->detail, sizeof m->detail - 1);
    rd_str(r, m->note, sizeof m->note - 1);
    rd_str(r, m->keys, sizeof m->keys - 1);
    return r->bad ? PROTO_MALFORMED : PROTO_OK;
}

DECODER dec_panel(reader_t *r, msg_panel_t *m)
{
    uint8_t i, n;
    m->panel = rd_u8(r);
    m->tab = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PANEL_TABS_MAX)
        return PROTO_MALFORMED;
    m->ntabs = n;
    for (i = 0; i < n; i++)
        rd_str(r, m->tabs[i], PANEL_TAB_LEN);
    m->sel = rd_u8(r);
    m->flags = rd_u8(r);
    rd_str(r, m->title, sizeof m->title - 1);
    rd_str(r, m->corner, sizeof m->corner - 1);
    rd_str(r, m->info, sizeof m->info - 1);
    n = rd_u8(r);
    if (r->bad || n > PANEL_COLS_MAX)
        return PROTO_MALFORMED;
    m->ncols = n;
    for (i = 0; i < n; i++)
        m->cols[i] = rd_u8(r);
    rd_str(r, m->heads, sizeof m->heads - 1);
    m->total = rd_u8(r);
    m->first = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PANEL_ROWS_MAX)
        return PROTO_MALFORMED;
    m->nrows = n;
    for (i = 0; i < n; i++) {
        m->rows[i].flags = rd_u8(r);
        rd_str(r, m->rows[i].cells, PANEL_CELL_MAX);
    }
    rd_str(r, m->detail, sizeof m->detail - 1);
    rd_str(r, m->note, sizeof m->note - 1);
    rd_str(r, m->keys, sizeof m->keys - 1);
    return r->bad ? PROTO_MALFORMED : PROTO_OK;
}

DECODER dec_systems(reader_t *r, msg_systems_t *m)
{
    uint8_t i, n;
    m->flags = rd_u8(r);
    for (i = 0; i < ALLOY_COUNT; i++)
        m->plates[i] = rd_u16(r);
    m->job = rd_u8(r);
    m->job_section = rd_u8(r);
    m->job_slot = rd_u8(r);
    m->job_alloy = rd_u8(r);
    m->job_left = rd_u16(r);
    m->hull = rd_u8(r);
    m->hull_alloy = rd_u8(r);
    m->hull_plates = rd_u16(r);
    m->hull_build_s = rd_u16(r);
    m->queued = rd_u8(r);
    m->kits = rd_u16(r);
    m->slot_plates = rd_u16(r);
    m->slot_mask = (uint8_t)(rd_u8(r) & ((1u << NSECT) - 1u));
    m->slot_jobs = rd_u8(r);
    m->slot_section = rd_u8(r);
    m->slot_left = rd_u16(r);
    n = rd_u8(r);
    if (r->bad || n > SYSTEMS_MAX || m->hull > 100 || m->hull_alloy >= ALLOY_COUNT ||
        m->slot_section >= NSECT)
        return PROTO_MALFORMED;
    m->count = 0;
    for (i = 0; i < n; i++) {
        systems_row_t *x = &m->rows[m->count];
        x->section = rd_u8(r);
        x->slot = rd_u8(r);
        x->part = rd_u8(r);
        x->alloy = rd_u8(r);
        x->health = rd_u8(r);
        x->plates = rd_u8(r);
        x->build_s = rd_u16(r);
        if (r->bad)
            return PROTO_MALFORMED;
        if (x->section < NSECT && x->alloy < ALLOY_COUNT && x->health <= 100)
            m->count++;           /* rows out of range are dropped */
    }
    rd_str(r, m->text, SYSTEMS_TEXT_MAX);
    return r->bad ? PROTO_MALFORMED : PROTO_OK;
}

DECODER dec_part(reader_t *r, msg_part_t *m)
{
    uint8_t i, n;
    m->section = rd_u8(r);
    m->slot = rd_u8(r);
    m->part = rd_u8(r);
    m->alloy = rd_u8(r);
    m->health = clamp100(rd_u8(r));
    m->hp = rd_u16(r);
    m->max_hp = rd_u16(r);
    for (i = 0; i < 3; i++)
        m->resist[i] = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PART_LINES_MAX)
        return PROTO_MALFORMED;
    m->nlines = n;
    for (i = 0; i < n; i++) {
        rd_str(r, m->lines[i].label, PART_LABEL_MAX);
        rd_str(r, m->lines[i].value, PART_VALUE_MAX);
    }
    n = rd_u8(r);
    if (r->bad || n > PART_UPS_MAX)
        return PROTO_MALFORMED;
    m->nups = 0;
    for (i = 0; i < n; i++) {
        part_up_t *u = &m->ups[m->nups];
        u->stat = rd_u8(r);
        rd_str(r, u->name, PART_LABEL_MAX);
        u->level = rd_u8(r);
        u->max_level = rd_u8(r);
        u->cost = rd_u32(r);
        u->seconds = rd_u16(r);
        if (r->bad)
            return PROTO_MALFORMED;
        if (u->stat && u->max_level && u->max_level <= STAT_LEVEL_MAX &&
            u->level <= u->max_level)
            m->nups++;                /* out-of-range rows are dropped */
    }
    m->munition = rd_u8(r);
    n = rd_u8(r);
    if (r->bad || n > PART_MUNS_MAX)
        return PROTO_MALFORMED;
    m->nmuns = 0;
    for (i = 0; i < n; i++) {
        part_mun_t *x = &m->muns[m->nmuns];
        x->item = rd_u8(r);
        rd_str(r, x->name, PART_NAME_MAX);
        x->have = rd_u16(r);
        if (r->bad)
            return PROTO_MALFORMED;
        if (x->item)
            m->nmuns++;
    }
    rd_str(r, m->text, SYSTEMS_TEXT_MAX);
    if (r->bad)
        return PROTO_MALFORMED;
    if (m->section >= NSECT || m->alloy >= ALLOY_COUNT)
        m->part = 0;                  /* nothing to show but the text */
    return PROTO_OK;
}

proto_result_t proto_decode(uint8_t type, const uint8_t *payload,
                            uint16_t len, proto_msg_t *out)
{
    reader_t r;

    rd_init(&r, payload, len);
    out->type = type;

    switch (type) {
    case MSG_WELCOME:
        out->u.welcome.major = rd_u8(&r);
        out->u.welcome.minor = rd_u8(&r);
        out->u.welcome.player_id = rd_u16(&r);
        out->u.welcome.tick_rate = rd_u8(&r);
        out->u.welcome.flags = rd_u8(&r);
        rd_str(&r, out->u.welcome.motd, PROTO_TEXT_MAX);
        break;
    case MSG_REJECT:
        out->u.reject.reason = rd_u8(&r);
        rd_str(&r, out->u.reject.text, PROTO_TEXT_MAX);
        break;
    case MSG_PONG:
        out->u.pong_token = rd_u16(&r);
        break;
    case MSG_LOGIN:
        out->u.login.expires = rd_u16(&r);
        rd_str(&r, out->u.login.url, PROTO_TEXT_MAX);
        rd_str(&r, out->u.login.code, LOGIN_CODE_MAX);
        break;
    case MSG_TOKENS:
        if (r.left < SESSION_ID_LEN + SESSION_KEY_LEN)
            return PROTO_MALFORMED;
        out->u.tokens.id = r.p;
        out->u.tokens.key = r.p + SESSION_ID_LEN;
        rd_skip(&r, SESSION_ID_LEN + SESSION_KEY_LEN);
        break;
    case MSG_CHALLENGE:
        if (r.left < NONCE_LEN)
            return PROTO_MALFORMED;
        memcpy(out->u.challenge.nonce, r.p, NONCE_LEN);
        rd_skip(&r, NONCE_LEN);
        break;
    case MSG_SECTOR:
        return dec_sector(&r, &out->u.sector);
    case MSG_STATUS:
        return dec_status(&r, &out->u.status);
    case MSG_EVENT:
        out->u.event.kind = rd_u8(&r);
        out->u.event.a = rd_u16(&r);
        out->u.event.b = rd_u16(&r);
        break;
    case MSG_MESSAGE:
        out->u.message.channel = rd_u8(&r);
        rd_str(&r, out->u.message.text, PROTO_TEXT_MAX);
        break;
    case MSG_CHAT:                       /* longer fields are cut, not refused */
        out->u.chat.flags = rd_u8(&r);
        rd_str(&r, out->u.chat.from, PROTO_NAME_MAX);
        rd_str(&r, out->u.chat.text, CHAT_MAX);
        break;
    case MSG_LONGSCAN:
        return dec_longscan(&r, &out->u.longscan);
    case MSG_VIEW:
        return dec_view(&r, &out->u.view);
    case MSG_CONTACTS:
        return dec_contacts(&r, &out->u.contacts);
    case MSG_POWER:
        return dec_power(&r, &out->u.power);
    case MSG_PARTS:
    case MSG_FRAMES:
    case MSG_TEMPLATES:
        return dec_list(&r, type, &out->u.list);
    case MSG_DESIGN_RESULT:
        dec_design_result(&r, &out->u.result);
        break;
    case MSG_SPRITE: {
        msg_sprite_t *m = &out->u.sprite;
        m->slot = rd_u8(&r);
        m->flags = rd_u8(&r);
        m->w = rd_u8(&r);
        m->h = rd_u8(&r);
        m->base = rd_u16(&r);
        m->len = rd_u16(&r);
        m->at = rd_u16(&r);
        if (r.bad || !r.left)
            return PROTO_MALFORMED;
        m->data = r.p;
        m->n = r.left;
        /* 32-bit sums: base + len can exceed 16 bits */
        if (m->slot >= SPRITE_SLOTS || !m->w || !m->h ||
            (m->flags & ~(SPRITE_CACHE | (3u << SPRITE_SCALE_SHIFT))) ||
            (uint32_t)m->base + m->len > SPRITE_POOL ||
            (uint32_t)m->at + m->n > m->len)
            return PROTO_MALFORMED;
        return PROTO_OK;
    }
    case MSG_PALETTE: {
        msg_palette_t *m = &out->u.palette;
        m->first = rd_u8(&r);
        m->count = rd_u8(&r);
        m->rgb = r.p;
        if (r.bad || !m->count || m->first < ART_BASE ||
            (unsigned)m->first + m->count > 256u ||
            !rd_skip(&r, (uint16_t)(3u * m->count)))
            return PROTO_MALFORMED;
        return PROTO_OK;
    }
    case MSG_NOTICE: {
        msg_notice_t *m = &out->u.notice;
        uint16_t i;
        m->flags = rd_u8(&r);
        rd_str(&r, m->title, PROTO_TEXT_MAX);
        m->len = rd_u16(&r);
        m->text = r.p;
        if (r.bad || m->len > NOTICE_MAX || !rd_skip(&r, m->len))
            return PROTO_MALFORMED;
        for (i = 0; i < m->len; i++)
            if (m->text[i] != '\n' && !proto_char_ok((char)m->text[i]))
                return PROTO_MALFORMED;
        return PROTO_OK;
    }
    case MSG_PANEL:
        return dec_panel(&r, &out->u.panel);
    case MSG_UI:
        return dec_ui(&r, &out->u.ui);
    case MSG_HINT:
        out->u.hint.color = rd_u8(&r);
        out->u.hint.sx = rd_u8(&r);
        out->u.hint.sy = rd_u8(&r);
        out->u.hint.body = rd_u8(&r);
        out->u.hint.ship = rd_u16(&r);
        rd_str(&r, out->u.hint.text, HINT_TEXT_MAX);
        break;
    case MSG_SYSTEMS:
        return dec_systems(&r, &out->u.systems);
    case MSG_PART:
        return dec_part(&r, &out->u.part);
    case MSG_ASSET_RESULT:
        out->u.asset.tag = rd_u8(&r);
        out->u.asset.ok = rd_u8(&r);
        rd_str(&r, out->u.asset.text, PROTO_TEXT_MAX);
        break;
    default:
        return PROTO_UNKNOWN;
    }
    return r.bad ? PROTO_MALFORMED : PROTO_OK;
}

void proto_longscan_entry(const msg_longscan_t *ls, uint8_t i, wire_scan_t *e)
{
    const uint8_t *p = ls->entries + (unsigned)i * 5u;
    e->sx = p[0];
    e->sy = p[1];
    e->hostiles = p[2];
    e->stations = p[3];
    e->stars = p[4];
}

/* ---- catalog readers (input already validated by dec_list) ---------- */

uint8_t proto_read_parts(const msg_list_t *l, part_t *out, uint8_t max)
{
    reader_t r;
    uint8_t i, n = 0;
    rd_init(&r, l->p, l->len);
    for (i = 0; i < l->count; i++) {
        part_t tmp, *p = n < max ? &out[n] : &tmp;
        p->id = rd_u8(&r);
        rd_str(&r, p->name, PART_NAME_MAX);
        rd_str(&r, p->abbr, PART_ABBR_MAX);
        p->cat = rd_u8(&r);
        p->cost = rd_u16(&r);
        p->mass = rd_u8(&r);
        p->power = (int16_t)rd_u16(&r);
        p->mask = rd_u8(&r);
        rd_str(&r, p->blurb, BLURB_MAX);
        if (r.bad)
            break;
        if (n < max && p->id)
            n++;
    }
    return n;
}

uint8_t proto_read_frames(const msg_list_t *l, frame_t *out, uint8_t max)
{
    reader_t r;
    uint8_t i, s, n = 0;
    rd_init(&r, l->p, l->len);
    for (i = 0; i < l->count; i++) {
        frame_t tmp, *f = n < max ? &out[n] : &tmp;
        bool ok = true;
        f->id = rd_u8(&r);
        rd_str(&r, f->name, PART_NAME_MAX);
        for (s = 0; s < NSECT; s++) {
            f->slots[s] = rd_u8(&r);
            if (f->slots[s] > MAX_SLOTS)
                ok = false;
        }
        f->structure = rd_u16(&r);
        f->keel = rd_u16(&r);
        f->mass = rd_u16(&r);
        f->cost = rd_u16(&r);
        if (r.bad)
            break;
        if (n < max && ok)
            n++;
    }
    return n;
}

uint8_t proto_read_templates(const msg_list_t *l, template_t *out, uint8_t max,
                             design_t *current, bool *has_current)
{
    reader_t r;
    uint8_t i, n = 0;
    rd_init(&r, l->p, l->len);
    *has_current = false;
    for (i = 0; i < l->count; i++) {
        template_t tmp, *t = n < max ? &out[n] : &tmp;
        rd_str(&r, t->name, PART_NAME_MAX);
        rd_str(&r, t->blurb, BLURB_MAX);
        rd_design(&r, &t->design);
        if (r.bad)
            return n;
        if (n < max)
            n++;
    }
    if (rd_u8(&r)) {
        rd_design(&r, current);
        *has_current = !r.bad;
    }
    return n;
}

/* ---- assets --------------------------------------------------------- */

bool proto_model_ok(const uint8_t *v, uint16_t len)
{
    uint8_t nv, ne;
    uint16_t i;
    const uint8_t *e;

    if (len < 3 || v[0] != ASSET_FMT_MODEL)
        return false;
    nv = v[1];
    ne = v[2];
    if (!nv || nv > ASSET_MAX_VERTS || !ne || ne > ASSET_MAX_EDGES)
        return false;
    if (len < 3u + 3u * nv + 4u * ne)
        return false;
    e = v + 3 + 3u * nv;
    for (i = 0; i < ne; i++, e += 4)
        if (e[0] >= nv || e[1] >= nv || (e[2] > 5 && e[2] != 255) ||
            e[3] >= NUM_COLORS)
            return false;
    return true;
}

bool proto_mesh_ok(const uint8_t *v, uint16_t len)
{
    uint8_t nv, nf, ne;
    uint16_t i;
    const uint8_t *e;

    if (len < 4 || v[0] != ASSET_FMT_MESH)
        return false;
    nv = v[1];
    nf = v[2];
    ne = v[3];
    if (!nv || nv > ASSET_MAX_VERTS || !nf || nf > ASSET_MAX_FACES ||
        ne > ASSET_MAX_MESH_EDGES)
        return false;
    if (len < 4u + 3u * nv + 5u * nf + 4u * ne)
        return false;
    e = v + 4 + 3u * nv;
    for (i = 0; i < nf; i++, e += 5)
        if (e[0] >= nv || e[1] >= nv || e[2] >= nv ||
            (e[3] > 5 && e[3] != 255) ||
            (e[4] & 0x60) || (e[4] & FACE_COLOR_MASK) >= NUM_COLORS)
            return false;
    for (i = 0; i < ne; i++, e += 4)
        if (e[0] >= nv || e[1] >= nv || (e[2] > 5 && e[2] != 255) ||
            e[3] >= NUM_COLORS)
            return false;
    return true;
}

bool proto_texture_ok(const uint8_t *v, uint16_t len)
{
    uint8_t w, h;
    if (len < 3 || v[0] != ASSET_FMT_TEXTURE)
        return false;
    w = v[1];
    h = v[2];
    if (!w || w > ASSET_MAX_TEX || !h || h > ASSET_MAX_TEX)
        return false;
    return len == 3u + (uint16_t)w * h;
}

bool proto_palette_ok(const uint8_t *v, uint16_t len)
{
    if (len < 2 || v[0] != ASSET_FMT_PALETTE)
        return false;
    if (!v[1] || v[1] > ART_COLORS)
        return false;
    return len == 2u + 3u * v[1];
}

/* ---- encoders ------------------------------------------------------- */

/* Writes the u16 length header + type byte; returns the payload pointer. */
static uint8_t *frame_begin(uint8_t *out, uint8_t type, uint16_t payload_len)
{
    uint16_t len = (uint16_t)(1u + payload_len);
    out[0] = (uint8_t)(len & 0xFF);
    out[1] = (uint8_t)(len >> 8);
    out[2] = type;
    return out + 3;
}

static bool name_ok(const char *name, size_t n)
{
    size_t i;
    if (n < PROTO_NAME_MIN || n > PROTO_NAME_MAX)
        return false;
    for (i = 0; i < n; i++)
        if (!proto_char_ok(name[i]))
            return false;
    return true;
}

uint8_t proto_enc_hello(uint8_t *out, const char *name, const uint8_t *session_id)
{
    size_t n = strlen(name);
    uint8_t s = session_id ? SESSION_ID_LEN : 0;
    uint8_t *p;

    if (!name_ok(name, n))
        return 0;
    p = frame_begin(out, MSG_HELLO, (uint16_t)(3u + n + 1u + s));
    p[0] = PROTO_MAJOR;
    p[1] = PROTO_MINOR;
    p[2] = (uint8_t)n;
    memcpy(p + 3, name, n);
    p += 3 + n;
    *p++ = s;
    if (s)
        memcpy(p, session_id, s);
    return (uint8_t)(p + s - out);
}

uint8_t proto_enc_proof(uint8_t *out, const uint8_t *mac)
{
    memcpy(frame_begin(out, MSG_PROOF, PROOF_LEN), mac, PROOF_LEN);
    return PROTO_HDR_LEN + 1 + PROOF_LEN;
}

uint8_t proto_proof_msg(uint8_t *out, const uint8_t *nonce, const uint8_t *session_id,
                        const char *name)
{
    size_t n = strlen(name);
    uint8_t *p = out;

    if (!name_ok(name, n))
        return 0;
    memcpy(p, PROOF_LABEL, PROOF_LABEL_LEN);
    p += PROOF_LABEL_LEN;
    memcpy(p, nonce, NONCE_LEN);
    p += NONCE_LEN;
    memcpy(p, session_id, SESSION_ID_LEN);
    p += SESSION_ID_LEN;
    *p++ = (uint8_t)n;
    memcpy(p, name, n);
    return (uint8_t)(p + n - out);
}

uint8_t proto_enc_ping(uint8_t *out, uint16_t token)
{
    uint8_t *p = frame_begin(out, MSG_PING, 2);
    p[0] = (uint8_t)(token & 0xFF);
    p[1] = (uint8_t)(token >> 8);
    return 5;
}

uint8_t proto_enc_bye(uint8_t *out)
{
    frame_begin(out, MSG_BYE, 0);
    return 3;
}

uint8_t proto_enc_input(uint8_t *out, uint8_t seq, uint16_t controls, uint16_t t)
{
    uint8_t *p = frame_begin(out, MSG_INPUT, 5);
    p[0] = seq;
    p[1] = (uint8_t)(controls & 0xFF);
    p[2] = (uint8_t)(controls >> 8);
    p[3] = (uint8_t)(t & 0xFF);
    p[4] = (uint8_t)(t >> 8);
    return 8;
}

uint8_t proto_enc_scan(uint8_t *out)
{
    frame_begin(out, MSG_SCAN, 0);
    return 3;
}

uint8_t proto_enc_action(uint8_t *out, uint8_t action)
{
    uint8_t *p = frame_begin(out, MSG_ACTION, 1);
    p[0] = action;
    return 4;
}

uint8_t proto_enc_chat(uint8_t *out, const char *text)
{
    size_t n = strlen(text), i;
    uint8_t *p;

    if (!n || n > CHAT_MAX)
        return 0;
    for (i = 0; i < n; i++)
        if (!proto_char_ok(text[i]))
            return 0;
    p = frame_begin(out, MSG_CHAT_SEND, (uint16_t)(1u + n));
    p[0] = (uint8_t)n;
    memcpy(p + 1, text, n);
    return (uint8_t)(PROTO_HDR_LEN + 2u + n);    /* length, type, u8 n, text */
}
_Static_assert(PROTO_HDR_LEN + 2u + CHAT_MAX <= PROTO_ENC_MAX, "CHAT fits PROTO_ENC_MAX");

uint8_t proto_enc_view_ack(uint8_t *out, uint16_t tick)
{
    uint8_t *p = frame_begin(out, MSG_VIEW_ACK, 2);
    p[0] = (uint8_t)tick;
    p[1] = (uint8_t)(tick >> 8);
    return 5;
}

uint8_t proto_enc_power_set(uint8_t *out, uint8_t system, uint8_t level)
{
    uint8_t *p;
    if (system >= NSYSTEMS || level > LEVEL_MAX)
        return 0;
    p = frame_begin(out, MSG_POWER_SET, 2);
    p[0] = system;
    p[1] = level;
    return 5;
}

uint8_t proto_enc_course(uint8_t *out, uint8_t sx, uint8_t sy, uint8_t body)
{
    uint8_t *p = frame_begin(out, MSG_COURSE, 3);
    p[0] = sx;
    p[1] = sy;
    p[2] = body;
    return 6;
}

uint8_t proto_enc_panel_op(uint8_t *out, uint8_t panel, uint8_t tab, uint8_t row, uint8_t key,
                           const char *text)
{
    size_t n = text ? strlen(text) : 0, i;
    uint8_t *p;
    if (n > PANEL_TEXT_MAX)
        return 0;
    for (i = 0; i < n; i++)
        if (!proto_char_ok(text[i]))
            return 0;
    p = frame_begin(out, MSG_PANEL_OP, (uint16_t)(5u + n));
    p[0] = panel;
    p[1] = tab;
    p[2] = row;
    p[3] = key;
    p[4] = (uint8_t)n;
    if (n)
        memcpy(p + 5, text, n);
    return (uint8_t)(PROTO_HDR_LEN + 6u + n);
}
_Static_assert(PROTO_HDR_LEN + 6u + PANEL_TEXT_MAX <= PROTO_ENC_MAX, "PANEL_OP fits PROTO_ENC_MAX");

uint8_t proto_enc_ui_ack(uint8_t *out, uint8_t class_, uint8_t sub, uint8_t tab, uint8_t row,
                         uint8_t key, const char *text)
{
    size_t n = text ? strlen(text) : 0, i;
    uint8_t *p;
    if (n > UI_TEXT_MAX)
        return 0;
    for (i = 0; i < n; i++)
        if (!proto_char_ok(text[i]))
            return 0;
    p = frame_begin(out, MSG_UI_ACK, (uint16_t)(6u + n));
    p[0] = class_;
    p[1] = sub;
    p[2] = tab;
    p[3] = row;
    p[4] = key;
    p[5] = (uint8_t)n;
    if (n)
        memcpy(p + 6, text, n);
    return (uint8_t)(PROTO_HDR_LEN + 7u + n);
}
_Static_assert(PROTO_HDR_LEN + 7u + UI_TEXT_MAX <= PROTO_ENC_MAX, "UI_ACK fits PROTO_ENC_MAX");

uint8_t proto_enc_target(uint8_t *out, uint16_t id, uint8_t flags)
{
    uint8_t *p = frame_begin(out, MSG_TARGET, 3);
    p[0] = (uint8_t)(id & 0xFF);
    p[1] = (uint8_t)(id >> 8);
    p[2] = flags;
    return 6;
}

uint8_t proto_enc_systems_op(uint8_t *out, uint8_t op, uint8_t section, uint8_t slot,
                             uint8_t alloy)
{
    uint8_t *p = frame_begin(out, MSG_SYSTEMS_OP, 4);
    p[0] = op;
    p[1] = section;
    p[2] = slot;
    p[3] = alloy;
    return 7;
}

uint8_t proto_enc_design(uint8_t *out, uint8_t mode, const design_t *d)
{
    uint8_t s, i, n = 2;
    uint8_t *p;

    for (s = 0; s < NSECT; s++) {
        if (d->n[s] > MAX_SLOTS)
            return 0;
        n = (uint8_t)(n + 1 + d->n[s]);
    }
    p = frame_begin(out, MSG_DESIGN, n);
    *p++ = mode;
    *p++ = d->frame;
    for (s = 0; s < NSECT; s++) {
        *p++ = d->n[s];
        for (i = 0; i < d->n[s]; i++)
            *p++ = d->slot[s][i];
    }
    return (uint8_t)(3 + n);
}

uint8_t proto_enc_manifest(uint8_t *out, const uint8_t *entries, uint8_t n)
{
    uint8_t *p;
    if (n > ASSET_MAX_TAG + 1)
        return 0;
    p = frame_begin(out, MSG_ASSET_MANIFEST, (uint16_t)(1u + 2u * n));
    p[0] = n;
    memcpy(p + 1, entries, 2u * n);
    return (uint8_t)(4 + 2 * n);
}

uint8_t proto_enc_asset_header(uint8_t *out, uint8_t tag, uint16_t total,
                               uint16_t at, uint16_t n)
{
    uint8_t *p;
    if (tag > ASSET_MAX_TAG || !n || n > PROTO_ASSET_CHUNK || !total ||
        total > ASSET_MAX_LEN || (uint32_t)at + n > total)
        return 0;
    p = frame_begin(out, MSG_ASSET, (uint16_t)(5u + n));
    p[0] = tag;
    p[1] = (uint8_t)(total & 0xFF);
    p[2] = (uint8_t)(total >> 8);
    p[3] = (uint8_t)(at & 0xFF);
    p[4] = (uint8_t)(at >> 8);
    return PROTO_ASSET_HDR;
}

const char *proto_reject_reason(uint8_t reason)
{
    switch (reason) {
    case REJECT_BAD_VERSION: return "Protocol version mismatch";
    case REJECT_BAD_NAME:    return "Callsign not accepted";
    case REJECT_FULL:        return "Server is full";
    case REJECT_NAME_IN_USE: return "Callsign already in use";
    case REJECT_LOGIN_FAILED: return "Sign-in failed";
    case REJECT_NAME_OWNED:  return "Callsign belongs to another account";
    case REJECT_RESTARTING:  return "Server restarting";
    default:                 return "Rejected by server";
    }
}
