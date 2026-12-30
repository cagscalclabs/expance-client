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

static void pred_reset(void);

void game_reset(void)
{
    memset(&world, 0, sizeof world);
    pred_reset();
    world.tick_rate = PROTO_TICK_RATE;
}

/* ---- message log ---------------------------------------------------- */

static void log_push(uint8_t channel, const char *text, uint8_t n, uint8_t name_len)
{
    log_line_t *line;
    world.log_head = world.log_head ? world.log_head - 1 : LOG_LINES - 1;
    line = &world.log[world.log_head];
    memcpy(line->text, text, n);
    line->text[n] = '\0';
    line->channel = channel;
    line->msg = world.log_msg;
    line->name_len = name_len < n ? name_len : n;
    world.log_ms = now_ms();
    if (channel == LOG_DMG_IN || channel == LOG_DMG_OUT)
        return;                      /* a fight would push all else out */
    world.hist_head = world.hist_head ? world.hist_head - 1 : HIST_LINES - 1;
    world.hist[world.hist_head] = *line;
    if (world.hist_n < HIST_LINES)
        world.hist_n++;
    if (world.hist_at)               /* reading back: what is shown stays put */
        game_hist_scroll(1);
}

void game_hist_scroll(int8_t by)
{
    int most = world.hist_n > HIST_SHOWN ? world.hist_n - HIST_SHOWN : 0;
    int at = world.hist_at + by;
    world.hist_at = (uint8_t)(at < 0 ? 0 : at > most ? most : at);
}

/* How many chars of text go on one line: LOG_LINE_LEN, cut at a space. */
static uint8_t line_cut(const char *text)
{
    size_t len = strlen(text);
    uint8_t cut = LOG_LINE_LEN;

    if (len <= LOG_LINE_LEN)
        return (uint8_t)len;
    while (cut > LOG_LINE_LEN / 2 && text[cut] != ' ')
        cut--;
    return text[cut] == ' ' ? cut : LOG_LINE_LEN;
}

/* Word-wraps text into LOG_LINE_LEN columns (at most LOG_LINES lines); the
 * first name_len chars of the first line are a chat sender. */
static void log_text(uint8_t channel, const char *text, uint8_t name_len)
{
    uint8_t lines = 0;
    size_t len = strlen(text);

    world.log_msg++;
    while (len && lines < LOG_LINES) {
        uint8_t n = line_cut(text);
        log_push(channel, text, n, lines ? 0 : name_len);
        text += n;
        len -= n;
        while (len && *text == ' ') {
            text++;
            len--;
        }
        lines++;
    }
}

void game_log(uint8_t channel, const char *text)
{
    log_text(channel, text, 0);
}

void game_log_chat(const char *from, const char *text, uint8_t flags)
{
    static char line[PROTO_NAME_MAX + 2 + CHAT_MAX + 1];
    size_t n = strlen(from), t = strlen(text);

    if (n > PROTO_NAME_MAX)
        n = PROTO_NAME_MAX;
    if (t > CHAT_MAX)
        t = CHAT_MAX;
    memcpy(line, from, n);
    if (!(flags & CHAT_F_NOTE))          /* "KAI: hello", but "KAI signed in" */
        line[n++] = ':';
    line[n] = ' ';
    memcpy(line + n + 1, text, t);
    line[n + 1 + t] = '\0';
    log_text((flags & CHAT_F_OWN) ? LOG_CHAT_OWN : (flags & CHAT_F_WEB) ? LOG_CHAT_WEB : LOG_CHAT,
             line, (uint8_t)n);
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
    static const char *const names[7] = {"?", "Star", "Planet", "Station",
                                         "Asteroids", "Nebula", "Black hole"};
    uint8_t kind, n = 0, j;
    const char *s;
    char *p = dst;

    if (i >= world.nbodies) {
        strcpy(dst, "?");
        return dst;
    }
    if (world.bodies[i].name[0]) {          /* the server's name ("Earth") */
        strcpy(dst, world.bodies[i].name);
        return dst;
    }
    kind = world.bodies[i].kind;
    for (j = 0; j <= i; j++)
        if (world.bodies[j].kind == kind)
            n++;
    s = kind <= BODY_BLACKHOLE ? names[kind] : names[0];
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

bool game_fitted(uint8_t part)
{
    uint8_t s, i;
    if (world.has_saved)
        for (s = 0; s < NSECT; s++)
            for (i = 0; i < world.saved.n[s] && i < MAX_SLOTS; i++)
                if (world.saved.slot[s][i] == part)
                    return true;
    return false;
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
    world.chart_valid = false;
    world.have_sector = true;
    c = scan_slot(s->sx, s->sy);
    c->flags |= SCAN_KNOWN | SCAN_VISITED;
    c->stations = s->stations;
    c->stars = s->stars;
}

/* A hit on this ship (EV_HIT, taken) or by it (EV_HIT_DEALT, dealt).
 * Sustained fire would flood the log: hits in the same direction that
 * arrive within 3 s fold into one line with a count. */
static void apply_hit(const msg_event_t *ev, bool dealt, uint32_t now)
{
    static uint8_t hit_count[2], hit_msg[2];
    char buf[LOG_LINE_LEN + 1];
    char *p;
    uint8_t sec = (uint8_t)(ev->b & 0xFF), dk = (uint8_t)(ev->b >> 8);
    uint8_t d = dealt ? 1 : 0;
    uint8_t chan = dealt ? LOG_DMG_OUT : LOG_DMG_IN;
    bool merge;
    log_line_t *latest = game_log_line(0);
    const char *what;
    size_t n, m;

    if (sec >= NSECT)
        return;
    if (!dealt && (!(dk & DK_SHIELDED) || (dk & (DK_THERMAL | DK_KINETIC | DK_EXPLOSIVE))))
        world.hit_flash[sec] = HIT_FLASH;
    merge = hit_count[d] && latest->msg == hit_msg[d] && world.log_msg == hit_msg[d] &&
            (uint32_t)(now - world.log_ms) < 3000u;
    if (!merge)
        hit_count[d] = 0;
    if (hit_count[d] < 99)
        hit_count[d]++;
    /* taken: "Laser hit, fore", "Shield hit, top"
     * dealt: "You hit: laser, port", "You hit: shields, aft" */
    if (dealt)
        what = (dk & DK_SHIELDED) ? "You hit: shields, " : (dk & DK_EXPLOSIVE) ? "You hit: rocket, "
             : (dk & DK_THERMAL) ? "You hit: laser, " : "You hit: ";
    else
        what = (dk & DK_SHIELDED) ? "Shield hit, " : (dk & DK_EXPLOSIVE) ? "Rocket hit, "
             : (dk & DK_THERMAL) ? "Laser hit, " : "Hit, ";
    p = buf;
    n = strlen(what);
    m = strlen(section_names[sec]);
    memcpy(p, what, n);
    p += n;
    memcpy(p, section_names[sec], m);
    *p = (char)(*p | 0x20); /* lower-case the section */
    p += m;
    if (hit_count[d] > 1) {
        memcpy(p, " x", 2);
        p = fmt_uint(p + 2, hit_count[d], 1);
    }
    *p = '\0';
    if (merge) {
        strcpy(latest->text, buf);
        latest->channel = chan;
        world.log_ms = now;
    } else {
        game_log(chan, buf);
        hit_msg[d] = world.log_msg;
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
            apply_hit(ev, false, now);
        break;
    case EV_HIT_DEALT:
        if (ev->a != self)
            apply_hit(ev, true, now);
        break;
    case EV_DESTROYED:
        if (ev->a == self)
            game_log(LOG_DMG_IN, "Ship destroyed!");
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
        case WD_GRAVITY:   game_log(CHAN_SYSTEM, "Dropped out of warp: gravity well"); break;
        case WD_HEAT:      game_log(CHAN_SYSTEM, "Dropped out of warp: star heat"); break;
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
        game_log(CHAN_SYSTEM, "Docked: repairing. [y=] station");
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

/* ---- turn prediction -------------------------------------------------
 * The steering's turn, integrated as screen pan (1/16 px; a far point
 * moves FOCAL px per radian, FOCAL ~277 as on the server), following the
 * controls as sent in INPUT. The server replays that timeline exactly (each
 * INPUT's controls last as long as they did here), so a VIEW's orientation
 * is ours when we sent INPUT in_seq, turned on by its controls for in_age
 * ms. The stored VIEW is panned by where our steering has the ship beyond
 * that. An INPUT we have no record of: no pan (no guessing). */
#define PRED_SENT   16
#define PRED_MAX_PX 160                 /* never pan further than this (half the screen) */
static struct {
    int32_t  ax, ay;                    /* the pan when it was sent */
    uint16_t ctl;
    uint8_t  seq;
} pred_sent[PRED_SENT];                 /* INPUTs sent, newest at head - 1 */
static uint8_t  pred_sent_head, pred_sent_fill;
static int32_t  pred_ax, pred_ay;       /* integrated pan, 1/16 px */
static uint32_t pred_last;
static bool     pred_started;           /* pred_last is set */
static uint16_t pred_ctl;               /* the controls last sent */
static int      pred_dx, pred_dy;       /* px panned into world.view now */

static void pred_reset(void)
{
    pred_sent_head = pred_sent_fill = 0;
    pred_ax = pred_ay = 0;
    pred_last = 0;
    pred_started = false;
    pred_ctl = 0;
    pred_dx = pred_dy = 0;
}

static void pan16(uint8_t *p, int d)
{
    int32_t v = (int16_t)(p[0] | (p[1] << 8)) + (int32_t)d;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)((uint32_t)v >> 8);
}

/* d px of a star's pan, for a primitive that moves share / SLIDE_ONE as far */
static int slide_px(int8_t share, int d)
{
    int v = d * share;                  /* (at most 160 x 64) */
    return (v + (v < 0 ? -SLIDE_ONE / 2 : SLIDE_ONE / 2)) / SLIDE_ONE;
}

/* Move the stored VIEW from the pan (x0, y0) to (x1, y1): the stars that
 * far, things near the ship less. The camera swings round the ship, so a
 * shot at its muzzle stays by it, and the ship itself (share 0) stays put. */
static void pan_view(int x0, int y0, int x1, int y1)
{
    uint16_t pos = 0;
    uint8_t i, sz, run = 0, left = 0;
    int dx = x1 - x0, dy = y1 - y0;
    for (i = 0; i < world.view_count && pos < world.view_len; i++, pos += 1u + sz) {
        uint8_t *p = &world.view[pos];
        while (!left && run <= world.view_nslides) {
            if (run < world.view_nslides) {
                int8_t share = (int8_t)world.view_slides[2 * run + 1];
                left = world.view_slides[2 * run];
                dx = slide_px(share, x1) - slide_px(share, x0);
                dy = slide_px(share, y1) - slide_px(share, y0);
            } else {                   /* past the last run: with the stars */
                left = 255;
                dx = x1 - x0;
                dy = y1 - y0;
            }
            run++;
        }
        left--;
        sz = proto_op_size(p[0]);
        if (!sz)
            break;
        if (p[0] == OP_CROSS || p[0] == OP_ARROW)
            continue;                  /* camera-fixed: aim point, edge arrow */
        pan16(p + 2, dx);
        pan16(p + 4, dy);
        if (p[0] == OP_LINE) {
            pan16(p + 6, dx);
            pan16(p + 8, dy);
        }
    }
}

/* Pan (1/16 px) that controls `ctl` turn in `ms` at the VIEW's turn rate. */
static void pred_turn(uint16_t ctl, uint32_t ms, int32_t *ax, int32_t *ay)
{
    /* deg/s x ms x (277 px/rad x pi/180 / 1000 x 16) = x 0.0773 */
    int yaw = ((ctl & CTL_YAW_RIGHT) ? 1 : 0) - ((ctl & CTL_YAW_LEFT) ? 1 : 0);
    int pitch = ((ctl & CTL_PITCH_UP) ? 1 : 0) - ((ctl & CTL_PITCH_DOWN) ? 1 : 0);
    if (!yaw && !pitch)
        return;
    int32_t step = (int32_t)world.view_turn * (int32_t)ms * 79 / 1024;
    *ax -= yaw * step;                  /* nose right: the world slides left */
    *ay += pitch * step;                /* nose up: the world slides down */
}

/* Integrate the sent controls' turn up to now. */
static void pred_advance(uint32_t now)
{
    uint32_t dt = pred_started ? now - pred_last : 0;
    if (dt > 500u)
        dt = 500u;                     /* a long stall: the pan is capped anyway */
    pred_last = now;
    pred_started = true;
    pred_turn(pred_ctl, dt, &pred_ax, &pred_ay);
}

void game_input_sent(uint8_t seq, uint16_t ctl, uint32_t now)
{
    pred_advance(now);                 /* the old controls turned until now */
    pred_ctl = ctl;
    pred_sent[pred_sent_head].ax = pred_ax;
    pred_sent[pred_sent_head].ay = pred_ay;
    pred_sent[pred_sent_head].ctl = ctl;
    pred_sent[pred_sent_head].seq = seq;
    pred_sent_head = (uint8_t)((pred_sent_head + 1) % PRED_SENT);
    if (pred_sent_fill < PRED_SENT)
        pred_sent_fill++;
}

void game_predict(uint32_t now)
{
    int dx = 0, dy = 0;
    uint8_t i;

    pred_advance(now);
    if (world.view_turn && world.have_view) {
        for (i = 0; i < pred_sent_fill; i++) {      /* newest first */
            uint8_t k = (uint8_t)((pred_sent_head + PRED_SENT - 1 - i) % PRED_SENT);
            if (pred_sent[k].seq == world.view_in_seq) {
                /* what the VIEW shows: our pan when we sent it, turned on
                 * by its controls for in_age ms */
                int32_t bx = pred_sent[k].ax, by = pred_sent[k].ay;
                pred_turn(pred_sent[k].ctl, world.view_in_age, &bx, &by);
                dx = (int)((pred_ax - bx) / 16);
                dy = (int)((pred_ay - by) / 16);
                break;
            }
        }
        if (dx > PRED_MAX_PX) dx = PRED_MAX_PX;
        if (dx < -PRED_MAX_PX) dx = -PRED_MAX_PX;
        if (dy > PRED_MAX_PX) dy = PRED_MAX_PX;
        if (dy < -PRED_MAX_PX) dy = -PRED_MAX_PX;
    }
    if (dx != pred_dx || dy != pred_dy) {
        pan_view(pred_dx, pred_dy, dx, dy);
        pred_dx = dx;
        pred_dy = dy;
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
    world.view_glow = v->glow;
    world.view_turn = v->turn;
    world.view_nslides = v->nslides;
    memcpy(world.view_slides, v->slides, 2u * v->nslides);
    world.view_in_seq = v->in_seq;
    world.view_in_age = v->in_age;
    pred_dx = pred_dy = 0;              /* fresh bytes: nothing panned yet */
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

/* (a function of its own: compared in place, gcc runs out of registers) */
static __attribute__((noinline)) void news_if(bool have, const void *old, const void *new_,
                                              size_t n)
{
    if (!have || memcmp(old, new_, n))
        world.news |= NEWS_LOOK;
}

static void apply_status(const msg_status_t *s)
{
    news_if(true, &world.st.flags, &s->flags, sizeof s->flags);
    news_if(true, &world.st.flags2, &s->flags2, sizeof s->flags2);
    news_if(true, &world.credits, &s->credits, sizeof s->credits);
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
    case MSG_PARTS: {
        /* the catalog may span several frames, in order (first counts up
         * from 0); it is in once first + count reaches total */
        const msg_list_t *l = &m->u.list;
        if (l->first == 0) {
            world.nparts = 0;
            world.parts_seen = 0;
            world.catalog_have &= (uint8_t)~1u;
        }
        if (l->first != world.parts_seen)
            break;                       /* out of order: wait for a restart */
        world.nparts = (uint8_t)(world.nparts +
                                 proto_read_parts(l, world.parts + world.nparts,
                                                  (uint8_t)(MAX_PARTS - world.nparts)));
        world.parts_seen = (uint8_t)(l->first + l->count);
        if (world.parts_seen >= l->total)
            world.catalog_have |= 1;
        break;
    }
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
        world.news |= NEWS_LOOK | NEWS_ANSWER;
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
        news_if(world.have_power, &world.power, &m->u.power, sizeof world.power);
        world.power = m->u.power;
        world.have_power = true;
        world.news |= NEWS_POWER;
        break;
    case MSG_SYSTEMS:
        world.news |= NEWS_ANSWER;
        news_if(world.have_systems, &world.systems, &m->u.systems, sizeof world.systems);
        world.systems = m->u.systems;
        world.have_systems = true;
        if (m->u.systems.text[0]) {
            strcpy(world.sys_note, m->u.systems.text);
            world.sys_note_ms = now;
        }
        break;
    case MSG_PART:
        world.news |= NEWS_ANSWER;
        news_if(world.have_part, &world.part, &m->u.part, sizeof world.part);
        world.part = m->u.part;
        world.have_part = true;
        break;
    case MSG_UI:
        world.ui = m->u.ui;
        world.have_panel = true;
        world.panel_new++;
        break;
    case MSG_PANEL:
        /* legacy: map msg_panel_t into msg_ui_t for old server compat */
        world.ui.class_ = 0;
        world.ui.sub = 0;
        world.ui.tab = m->u.panel.tab;
        world.ui.ntabs = m->u.panel.ntabs;
        {
            uint8_t i;
            for (i = 0; i < m->u.panel.ntabs; i++)
                memcpy(world.ui.tabs[i], m->u.panel.tabs[i], PANEL_TAB_LEN + 1);
        }
        world.ui.sel = m->u.panel.sel;
        world.ui.flags = m->u.panel.flags & (UI_F_SEL | UI_F_REFIT);
        world.ui.keymask = 0xFF;
        memcpy(world.ui.title,  m->u.panel.title,  sizeof world.ui.title);
        memcpy(world.ui.corner, m->u.panel.corner, sizeof world.ui.corner);
        memcpy(world.ui.info,   m->u.panel.info,   sizeof world.ui.info);
        world.ui.ncols = m->u.panel.ncols;
        {
            uint8_t i;
            for (i = 0; i < m->u.panel.ncols; i++)
                world.ui.cols[i] = m->u.panel.cols[i];
        }
        memcpy(world.ui.heads,  m->u.panel.heads,  sizeof world.ui.heads);
        world.ui.total = m->u.panel.total;
        world.ui.first = m->u.panel.first;
        world.ui.nrows = m->u.panel.nrows;
        {
            uint8_t i;
            for (i = 0; i < m->u.panel.nrows; i++)
                world.ui.rows[i] = m->u.panel.rows[i];
        }
        memcpy(world.ui.detail, m->u.panel.detail, sizeof world.ui.detail);
        memcpy(world.ui.note,   m->u.panel.note,   sizeof world.ui.note);
        memcpy(world.ui.keys,   m->u.panel.keys,   sizeof world.ui.keys);
        world.have_panel = true;
        world.panel_new++;
        break;
    case MSG_HINT:
        world.hint = m->u.hint;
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
        if (m->u.message.channel == CHAN_ALERT) {
            const char *t = m->u.message.text;
            uint8_t i, n;
            for (i = 0; i < 2; i++) {
                n = line_cut(t);
                memcpy(world.alert_text[i], t, n);
                world.alert_text[i][n] = '\0';
                t += n;
                if (*t == ' ')
                    t++;
            }
            world.alert_ms = now ? now : 1;
        }
        game_log(m->u.message.channel, m->u.message.text);
        break;
    case MSG_CHAT:
        game_log_chat(m->u.chat.from, m->u.chat.text, m->u.chat.flags);
        break;
    case MSG_LONGSCAN:
        apply_longscan(&m->u.longscan);
        break;
    default:
        break;
    }
}
