/*
 * ExpanCE client world model, filled from decoded server messages.
 *
 * The server renders: the client keeps the latest VIEW draw list and radar
 * CONTACTS as raw (already validated) bytes and redraws them every frame,
 * with its own HUD built from STATUS. Protocol 1.3 adds the sector chart
 * (SECTOR bodies), the power state (POWER) and a small cache of LONGSCAN
 * results for the 256 x 256 galaxy.
 */
#ifndef EXPANCE_GAME_H
#define EXPANCE_GAME_H

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define LOG_LINES      6    /* kept; LOG_SHOWN drawn (all of them while chatting) */
#define LOG_SHOWN      4
#define HIST_LINES     64   /* the console's: all but the hits (LOG_DMG_*) */
#define HIST_SHOWN     14   /* ... and how many it shows at once */
#define LOG_LINE_LEN   40   /* 8x8 font, 320 px */
#define VIEW_BUF       PROTO_MAX_LEN
#define HIT_FLASH      12   /* frames a struck section stays highlighted */
#define SCAN_CACHE     96   /* remembered sectors (2 LONGSCANs' worth) */

#define SYS_NOTE_MS    5000u /* a workshop reply stays up this long */

#define NEWS_LOOK      0x01 /* ship, part, power or design data changed */
#define NEWS_POWER     0x04 /* a POWER came, changed or not */
#define NEWS_ANSWER    0x02 /* a SYSTEMS, PART or DESIGN_RESULT came, changed or not */

#define SCAN_KNOWN     0x01 /* LONGSCAN data received */
#define SCAN_VISITED   0x02 /* the ship has been there */

/* log line channels beyond the server's CHAN_* (client-side colouring) */
#define LOG_DMG_IN     0x80 /* damage taken (red) */
#define LOG_DMG_OUT    0x81 /* damage dealt (light blue) */
#define LOG_CHAT       0x82 /* a pilot's chat line */
#define LOG_CHAT_WEB   0x83 /* a chat line from the website */
#define LOG_CHAT_OWN   0x84 /* this pilot's own line */
#define LOG_IS_CHAT(c) ((uint8_t)((c) - LOG_CHAT) <= LOG_CHAT_OWN - LOG_CHAT)

typedef struct {
    char    text[LOG_LINE_LEN + 1];
    uint8_t channel;
    uint8_t msg;      /* message serial: wrapped lines share one */
    uint8_t name_len; /* chat: the first name_len chars are the "CALLSIGN:" */
} log_line_t;

typedef struct {
    uint8_t sx, sy;
    uint8_t flags;    /* SCAN_* ; 0 = free slot */
    uint8_t hostiles, stations, stars;
} scan_cell_t;

typedef struct {
    /* session */
    uint16_t player_id;
    uint8_t  tick_rate;
    uint8_t  welcome_flags;
    char     motd[PROTO_TEXT_MAX + 1];
    bool     launched;
    bool     have_sector, have_status, have_view, have_power;
    uint32_t credits;             /* wallet: FRAMES / DESIGN_RESULT / STATUS */

    /* shipyard catalog */
    uint8_t    nparts, nframes, ntemplates;
    part_t     parts[MAX_PARTS];
    frame_t    frames[MAX_FRAMES];
    template_t templates[MAX_TEMPLATES];
    design_t   saved;
    bool       has_saved;
    uint8_t    catalog_have;      /* bit0 parts (all frames in), bit1 frames, bit2 templates */
    uint8_t    parts_seen;        /* PARTS entries received so far (wire count) */
    msg_design_result_t result;   /* last DESIGN_RESULT */
    bool       have_result;

    /* sector chart */
    uint8_t  sx, sy;
    uint16_t seed;
    uint8_t  nbodies;
    body_t   bodies[PROTO_MAX_BODIES];
    bool     chart_valid; /* cleared when sector geometry changes */

    /* own ship */
    msg_status_t st;
    uint8_t  hit_flash[NSECT];    /* frames left of a hit highlight */
    msg_power_t power;
    msg_ui_t ui;                  /* last MSG_UI (station screens, the hold) */
    bool     have_panel;
    msg_hint_t hint;             /* what the mission needs next */
    uint8_t  panel_new;           /* UIs that came since the screen last looked */
    msg_systems_t systems;        /* last SYSTEMS (alloys, health, workshop job) */
    bool     have_systems;
    msg_part_t part;              /* last PART (one part's stats) */
    bool     have_part;
    char     sys_note[SYSTEMS_TEXT_MAX + 1];   /* last non-empty SYSTEMS text */
    uint32_t sys_note_ms;
    uint8_t  news;                /* NEWS_*: came since the screen last looked */

    /* autopilot course as last set by this client */
    bool     course_set;
    uint8_t  course_sx, course_sy, course_body;

    /* latest VIEW (validated primitive bytes) */
    uint8_t  view_flags;
    uint8_t  view_turn;           /* deg/s the pilot's steering turns at; 0 = no prediction */
    uint8_t  view_nslides;        /* how far its primitives pan (msg_view_t.slides) */
    uint8_t  view_slides[2 * MAX_SLIDES];
    uint8_t  view_in_seq;         /* the INPUT it reflects, applied view_in_age ms */
    uint16_t view_in_age;
    glow_t   view_glow;           /* if view_flags & VIEWF_GLOW */
    uint8_t  view_count;
    uint16_t view_len;
    uint32_t view_ms;
    uint16_t view_frames;         /* VIEWs received (for a fps readout) */
    uint16_t view_tick;           /* tick of the newest VIEW */
    bool     view_ack_due;        /* VIEW_ACK owed to the server */
    uint8_t  view[VIEW_BUF];

    /* latest CONTACTS */
    uint8_t  ncontacts;
    uint8_t  contacts[MAX_CONTACTS * CONTACT_BYTES];

    /* galaxy knowledge (sparse: the galaxy has 65536 sectors) */
    scan_cell_t scan[SCAN_CACHE];
    uint8_t  scan_next;           /* round-robin replacement */

    /* Circular message log, newest at log_head. */
    uint8_t log_head;
    log_line_t log[LOG_LINES];
    uint32_t log_ms;
    uint8_t  log_msg;

    /* The console ([log] in flight): the past lines, newest at hist_head. */
    log_line_t hist[HIST_LINES];
    uint8_t  hist_head, hist_n;
    uint8_t  hist_at;             /* scrolled back by so many lines */
    bool     hist_open;

    uint32_t credit_flash_ms;     /* last credits gain (HUD highlight) */
    uint32_t alert_ms;            /* last ALERT (HUD flash) */
    char     alert_text[2][LOG_LINE_LEN + 1];   /* its text, on one line or two */
    uint16_t rtt_ms;

    /* the chat window ([ln] in flight), drawn over the HUD */
    bool     chat_open;
    uint8_t  chat_mode;           /* TEXT_UPPER / TEXT_LOWER / TEXT_SYMBOLS */
    uint8_t  chat_len;
    char     chat_text[CHAT_MAX + 1];
    uint32_t chat_note_ms;        /* when chat_note was set (fades) */
    const char *chat_note;        /* "Sent", "Too long"... under the box */
} world_t;

extern world_t world;

/* Age zero is the most recent line. */
static inline log_line_t *game_log_line(uint8_t age)
{
    uint8_t i = world.log_head + age;
    return &world.log[i < LOG_LINES ? i : i - LOG_LINES];
}

static inline const log_line_t *game_hist_line(uint8_t age)
{
    return &world.hist[(uint8_t)(world.hist_head + age) % HIST_LINES];
}

void game_reset(void);
/* Scroll the console: older (> 0) or newer lines, as far as there are any. */
void game_hist_scroll(int8_t by);
/* Apply one decoded server message. */
void game_apply(const proto_msg_t *m, uint32_t now);
void game_log(uint8_t channel, const char *text);
/* A CHAT line: "FROM: text", FROM coloured apart (CHAT_F_* flags). */
void game_log_chat(const char *from, const char *text, uint8_t flags);
bool game_catalog_ready(void);
const part_t *game_part(uint8_t id);
const frame_t *game_frame(uint8_t id);
/* Cached LONGSCAN data for a sector, or NULL. */
const scan_cell_t *game_scan(uint8_t sx, uint8_t sy);
/* "Planet 2": kind + ordinal among bodies of that kind, as the server
 * names them. Writes at most 12 chars + NUL; returns dst. */
char *game_body_name(char *dst, uint8_t i, bool short_name);
/* Per-frame timers (hit flashes). */
void game_age_effects(void);
/* Turn prediction: until the next VIEW shows it, pan the stored VIEW by
 * how far the pilot's steering (the controls sent in INPUT) has turned the
 * ship beyond what that VIEW shows (its in_seq/in_age). game_input_sent:
 * every INPUT, as it is sent. game_predict: once per flight pass, before
 * drawing. */
void game_input_sent(uint8_t seq, uint16_t ctl, uint32_t now);
void game_predict(uint32_t now);
/* Remember a course this client asked for (shown on the map). */
void game_set_course(uint8_t sx, uint8_t sy, uint8_t body);
bool game_fitted(uint8_t part);          /* is this part on the pilot's ship? */

extern const char *const section_names[NSECT];
extern const char *const section_short[NSECT];
extern const char *const system_names[NSYSTEMS];

#endif
