#include "game.h"
#include "util.h"

#include <string.h>

world_t world;

const char *const section_names[NSECT] = {
    "Fore", "Aft", "Port", "Starboard", "Top", "Bottom",
};
/* <= 4 chars: shipyard boxes and list rows */
const char *const section_short[NSECT] = {
    "Fore", "Aft", "Port", "Stbd", "Top", "Bot",
};
const char *const system_names[NSYSTEMS] = {
    "Engines", "Shields", "Sensors", "Weapons", "Cooling", "RCS", "Life",
};

void game_reset(void)
{
    memset(&world, 0, sizeof world);
    world.tick_rate = PROTO_TICK_RATE;
}

/* ---- message log ---------------------------------------------------- */

static void log_push(uint8_t channel, const char *text, uint8_t n)
{
    memmove(&world.log[1], &world.log[0], sizeof(log_line_t) * (LOG_LINES - 1));
    memcpy(world.log[0].text, text, n);
    world.log[0].text[n] = '\0';
    world.log[0].channel = channel;
    world.log[0].msg = world.log_msg;
    world.log_ms = now_ms();
}

/* Word-wraps text into LOG_LINE_LEN columns (at most LOG_LINES lines). */
void game_log(uint8_t channel, const char *text)
{
    uint8_t lines = 0;
    size_t len = strlen(text);

    world.log_msg++;
    while (len && lines < LOG_LINES) {
        uint8_t n = len > LOG_LINE_LEN ? LOG_LINE_LEN : (uint8_t)len;
        if (len > LOG_LINE_LEN) {
            uint8_t cut = n;
            while (cut > LOG_LINE_LEN / 2 && text[cut] != ' ')
                cut--;
            if (text[cut] == ' ')
                n = cut;
        }
        log_push(channel, text, n);
        text += n;
        len -= n;
        while (len && *text == ' ') {
            text++;
            len--;
        }
        lines++;
    }
}

/* ---- lookups -------------------------------------------------------- */

bool game_catalog_ready(void)
{
    return world.catalog_have == 7 && world.nparts && world.nframes;
}

const part_t *game_part(uint8_t id)
{
    uint8_t i;
    for (i = 0; i < world.nparts; i++)
        if (world.parts[i].id == id)
            return &world.parts[i];
    return NULL;
}

const frame_t *game_frame(uint8_t id)
{
    uint8_t i;
    for (i = 0; i < world.nframes; i++)
        if (world.frames[i].id == id)
            return &world.frames[i];
    return NULL;
}

static scan_cell_t *scan_find(uint8_t sx, uint8_t sy)
{
    uint8_t i;
    for (i = 0; i < SCAN_CACHE; i++) {
        scan_cell_t *c = &world.scan[i];
        if (c->flags && c->sx == sx && c->sy == sy)
            return c;
    }
    return NULL;
}

const scan_cell_t *game_scan(uint8_t sx, uint8_t sy)
{
    return scan_find(sx, sy);
}

/* Existing cell, or a recycled one (never the current sector's). */
static scan_cell_t *scan_slot(uint8_t sx, uint8_t sy)
{
    scan_cell_t *c = scan_find(sx, sy);
    uint8_t tries;
    if (c)
        return c;
    for (tries = 0; tries < SCAN_CACHE; tries++) {
        c = &world.scan[world.scan_next];
        world.scan_next = (uint8_t)((world.scan_next + 1) % SCAN_CACHE);
        if (!c->flags || !(c->sx == world.sx && c->sy == world.sy))
            break;
    }
    memset(c, 0, sizeof *c);
    c->sx = sx;
    c->sy = sy;
    return c;
}

char *game_body_name(char *dst, uint8_t i, bool short_name)
{
    static const char *const names[6] = {"?", "Star", "Planet", "Station",
                                         "Asteroids", "Nebula"};
    uint8_t kind, n = 0, j;
    const char *s;
    char *p = dst;

    if (i >= world.nbodies) {
        strcpy(dst, "?");
        return dst;
    }
    kind = world.bodies[i].kind;
    for (j = 0; j <= i; j++)
        if (world.bodies[j].kind == kind)
            n++;
    s = kind <= BODY_NEBULA ? names[kind] : names[0];
    if (short_name && kind == BODY_ASTEROIDS)
        s = "Rocks";
    strcpy(p, s);
    p += strlen(p);
    *p++ = ' ';
    p = fmt_uint(p, n, 1);
    *p = '\0';
    return dst;
}

void game_age_effects(void)
{
    uint8_t i;
    for (i = 0; i < NSECT; i++)
        if (world.hit_flash[i])
            world.hit_flash[i]--;
}

void game_set_course(uint8_t sx, uint8_t sy, uint8_t body)
{
    world.course_set = true;
    world.course_sx = sx;
    world.course_sy = sy;
    world.course_body = body;
}

static char *sector_text(char *p, uint8_t sx, uint8_t sy)
{
    p = fmt_uint(p, sx, 1);
    *p++ = ',';
    p = fmt_uint(p, sy, 1);
    *p = '\0';
    return p;
}

/* ---- applying server messages -------------------------------------- */

static void apply_sector(const msg_sector_t *s)
{
    scan_cell_t *c;
    uint8_t i;

    world.sx = s->sx;
    world.sy = s->sy;
    world.seed = s->seed;
    world.nbodies = s->count;
    for (i = 0; i < s->count; i++)
        proto_sector_body(s, i, &world.bodies[i]);
    world.have_sector = true;
    c = scan_slot(s->sx, s->sy);
    c->flags |= SCAN_KNOWN | SCAN_VISITED;
    c->stations = s->stations;
    c->stars = s->stars;
}

static void apply_hit(const msg_event_t *ev, uint32_t now)
{
    /* Sustained fire would flood the log: fold hits that arrive within 3 s
     * into one line with a count. */
    static uint8_t hit_count, hit_msg;
    char buf[LOG_LINE_LEN + 1];
    char *p;
    uint8_t sec = (uint8_t)(ev->b & 0xFF), dk = (uint8_t)(ev->b >> 8);
    bool merge;

    if (sec >= NSECT)
        return;
    if (!(dk & DK_SHIELDED) || (dk & (DK_THERMAL | DK_KINETIC | DK_EXPLOSIVE)))
        world.hit_flash[sec] = HIT_FLASH;
    merge = hit_count && world.log[0].msg == hit_msg && world.log_msg == hit_msg &&
            (uint32_t)(now - world.log_ms) < 3000u;
    if (!merge)
        hit_count = 0;
    if (hit_count < 99)
        hit_count++;
    /* "Laser hit, fore", "Rocket hit, port", "Shield hit, top" */
    p = buf;
    {
        const char *what = (dk & DK_SHIELDED) ? "Shield hit, "
                         : (dk & DK_EXPLOSIVE) ? "Rocket hit, "
                         : (dk & DK_THERMAL) ? "Laser hit, " : "Hit, ";
        size_t n = strlen(what), m = strlen(section_names[sec]);
        memcpy(p, what, n);
        p += n;
        memcpy(p, section_names[sec], m);
        *p = (char)(*p | 0x20); /* lower-case the section */
        p += m;
    }
    if (hit_count > 1) {
        memcpy(p, " x", 2);
        p = fmt_uint(p + 2, hit_count, 1);
    }
    *p = '\0';
    if (merge) {
        strcpy(world.log[0].text, buf);
        world.log[0].channel = CHAN_SYSTEM;
        world.log_ms = now;
    } else {
        game_log(CHAN_SYSTEM, buf);
        hit_msg = world.log_msg;
    }
}

static void apply_event(const msg_event_t *ev, uint32_t now)
{
    char buf[40];
    char *p;
    uint16_t self = world.have_status ? world.st.id : world.player_id;

    switch (ev->kind) {
    case EV_HIT:
        if (ev->a == self)
            apply_hit(ev, now);
        break;
    case EV_DESTROYED:
        if (ev->a == self)
            game_log(CHAN_SYSTEM, "Ship destroyed!");
        else if (ev->b == self)
            game_log(CHAN_MISSION, "Target destroyed");
        break;
    case EV_WARP_ENGAGED:
        p = buf;
        strcpy(p, "Warp engaged: warp ");
        p = fmt_tenths(p + 19, ev->a);
        *p = '\0';
        game_log(CHAN_SYSTEM, buf);
        break;
    case EV_SECTOR:
        strcpy(buf, "Entered sector ");
        sector_text(buf + 15, (uint8_t)(ev->a >> 8), (uint8_t)(ev->a & 0xFF));
        game_log(CHAN_SYSTEM, buf);
        break;
    case EV_WARP_DROPPED:
        switch (ev->a) {
        case WD_POWER:     game_log(CHAN_SYSTEM, "Dropped out of warp: no power!"); break;
        case WD_ENGINE:    game_log(CHAN_SYSTEM, "Dropped out of warp: engine damage!"); break;
        case WD_AUTOPILOT: game_log(CHAN_SYSTEM, "Autopilot: leaving warp"); break;
        case WD_RIM:       game_log(CHAN_SYSTEM, "Dropped out of warp at the rim"); break;
        default:           game_log(CHAN_SYSTEM, "Warp disengaged"); break;
        }
        break;
    case EV_COURSE_DONE:
        world.course_set = false;    /* the server also says "arrived" */
        break;
    case EV_CREDITS:
        world.credit_flash_ms = now; /* the server explains it in a MESSAGE */
        break;
    case EV_DOCKED:
        game_log(CHAN_SYSTEM, "Docked: repairing. [y=] supplies");
        break;
    case EV_RESPAWN:
        memset(world.hit_flash, 0, sizeof world.hit_flash);
        world.course_set = false;
        game_log(CHAN_SYSTEM, "New ship commissioned");
        break;
    case EV_LAUNCHED:
        world.launched = true;
        game_log(CHAN_SYSTEM, "Launch! Clear of the dock.");
        break;
    default:
        break;
    }
}

static void apply_longscan(const msg_longscan_t *ls)
{
    wire_scan_t e;
    uint8_t i;
    for (i = 0; i < ls->count; i++) {
        scan_cell_t *c;
        proto_longscan_entry(ls, i, &e);
        c = scan_slot(e.sx, e.sy);
        c->flags |= SCAN_KNOWN;
        c->hostiles = e.hostiles;
        c->stations = e.stations;
        c->stars = e.stars;
    }
}

static void apply_view(const msg_view_t *v, uint32_t now)
{
    if (v->len > VIEW_BUF)
        return; /* cannot happen: a frame is at most 1024 bytes */
    memcpy(world.view, v->prims, v->len);
    world.view_len = v->len;
    world.view_count = v->count;
    world.view_flags = v->flags;
    world.view_ms = now;
    world.view_frames++;
    world.view_tick = v->tick;
    world.view_ack_due = true;
    world.have_view = true;
}

static void apply_contacts(const msg_contacts_t *c)
{
    world.ncontacts = c->count;
    memcpy(world.contacts, c->entries, (size_t)c->count * CONTACT_BYTES);
}

static void apply_status(const msg_status_t *s)
{
    world.st = *s;
    world.have_status = true;
    world.credits = s->credits;
    if (!(s->flags & STF_COURSE))
        world.course_set = false;
}

void game_apply(const proto_msg_t *m, uint32_t now)
{
    switch (m->type) {
    case MSG_WELCOME:
        world.player_id = m->u.welcome.player_id;
        world.tick_rate = m->u.welcome.tick_rate ? m->u.welcome.tick_rate
                                                 : PROTO_TICK_RATE;
        world.welcome_flags = m->u.welcome.flags;
        strcpy(world.motd, m->u.welcome.motd);
        if (world.motd[0])
            game_log(CHAN_SYSTEM, world.motd);
        break;
    case MSG_PARTS:
        world.nparts = proto_read_parts(&m->u.list, world.parts, MAX_PARTS);
        world.catalog_have |= 1;
        break;
    case MSG_FRAMES:
        world.credits = m->u.list.credits;
        world.nframes = proto_read_frames(&m->u.list, world.frames, MAX_FRAMES);
        world.catalog_have |= 2;
        break;
    case MSG_TEMPLATES:
        world.ntemplates = proto_read_templates(&m->u.list, world.templates,
                                                MAX_TEMPLATES, &world.saved,
                                                &world.has_saved);
        world.catalog_have |= 4;
        break;
    case MSG_DESIGN_RESULT:
        world.result = m->u.result;
        world.have_result = true;
        world.credits = m->u.result.credits;
        break;
    case MSG_ASSET_RESULT:
        if (!m->u.asset.ok)
            game_log(CHAN_SYSTEM, m->u.asset.text);
        break;
    case MSG_SECTOR:
        apply_sector(&m->u.sector);
        break;
    case MSG_STATUS:
        apply_status(&m->u.status);
        break;
    case MSG_POWER:
        world.power = m->u.power;
        world.have_power = true;
        break;
    case MSG_MARKET:
        world.market = m->u.market;
        world.have_market = true;
        world.credits = m->u.market.credits;
        break;
    case MSG_VIEW:
        apply_view(&m->u.view, now);
        break;
    case MSG_CONTACTS:
        apply_contacts(&m->u.contacts);
        break;
    case MSG_EVENT:
        apply_event(&m->u.event, now);
        break;
    case MSG_MESSAGE:
        game_log(m->u.message.channel, m->u.message.text);
        break;
    case MSG_LONGSCAN:
        apply_longscan(&m->u.longscan);
        break;
    default:
        break;
    }
}
