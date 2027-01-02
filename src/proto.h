/*
 * ExpanCE wire protocol -- constants, encoders and decoders.
 *
 * Mirrors PROTOCOL.md exactly (that file is authoritative). Everything is
 * little-endian and parsed byte by byte; no struct is ever overlaid on a
 * wire buffer.
 */
#ifndef EXPANCE_PROTO_H
#define EXPANCE_PROTO_H

#include <stdbool.h>
#include <stdint.h>

/* ---- transport / framing ------------------------------------------- */
/* X.Y: X = formal release, Y = revision. Pre-release: exact match only. */
#define PROTO_MAJOR        1
#define PROTO_MINOR        42
#define PROTO_PORT         7470
#define PROTO_HDR_LEN      2      /* u16 length */
#define PROTO_MAX_LEN      1024   /* max value of the length field */
#define PROTO_MAX_FRAME    (PROTO_HDR_LEN + PROTO_MAX_LEN)

/* ---- world ---------------------------------------------------------- */
#define GALAXY_SIZE        256    /* sectors per axis; sx, sy are u8 */
#define FIX_ONE            65536L /* fix32: light-seconds, 16 fraction bits */
#define PROTO_TICK_RATE    16
#define PROTO_NAME_MIN     1
#define PROTO_NAME_MAX     16
#define PROTO_MAX_BODIES   32
#define NSECT              6
#define FRAME_STARBASE     200  /* a player station in the shipyard (1.38) */
#define MAX_SLOTS          5    /* (1.34: the heavy ships') */
#define MAX_WEAPONS        8
#define MAX_CONTACTS       16
#define MAX_SCAN           49
#define MAX_SYSTEMS        8
#define MAX_PRIMS          120
#define VIEW_W             320
#define VIEW_H             192
#define VIEW_R_MAX         600
#define NUM_COLORS         20
#define LIGHT_SPEED        299792458UL   /* m/s */

/* sections */
#define SEC_FORE           0
#define SEC_AFT            1
#define SEC_PORT           2
#define SEC_STBD           3
#define SEC_DORSAL         4
#define SEC_VENTRAL        5

/* ---- client -> server (0x01-0x7F) ----------------------------------- */
#define MSG_HELLO          0x01
#define MSG_PING           0x02
#define MSG_BYE            0x03
#define MSG_PROOF          0x04
#define MSG_INPUT          0x10
#define MSG_SCAN           0x12
#define MSG_ACTION         0x13
#define MSG_VIEW_ACK       0x14
#define MSG_POWER_SET      0x15
#define MSG_COURSE         0x16
#define MSG_TRADE          0x17
#define MSG_TARGET         0x18
#define TARGET_INTERCEPT   0x01   /* TARGET flags: also set an intercept course */
#define TARGET_FOLLOW      0x02   /* ... or follow it (sensors above 50 %) */
#define MSG_SYSTEMS_OP     0x19
#define MSG_CHAT_SEND      0x1A
#define MSG_PANEL_OP       0x1B
#define MSG_UI_ACK         0x1C   /* replaces MSG_PANEL_OP (protocol 1.31) */
#define MSG_DESIGN         0x20
#define MSG_ASSET          0x21
#define MSG_ASSET_MANIFEST 0x22

/* INPUT controls bits (u16) */
#define CTL_PITCH_UP       0x0001
#define CTL_PITCH_DOWN     0x0002
#define CTL_YAW_LEFT       0x0004
#define CTL_YAW_RIGHT      0x0008
#define CTL_ROLL_LEFT      0x0010
#define CTL_ROLL_RIGHT     0x0020
#define CTL_FIRE           0x0100

/* ACTION codes */
#define ACT_NEXT_WEAPON    1
#define ACT_ENGAGE         2   /* [X,T,theta,n]: lock the next contact and follow it / disengage */
#define ACT_CAMERA         3
#define ACT_ALL_STOP       4
#define ACT_SPEED_UP       5
#define ACT_SPEED_DOWN     6
#define ACT_WARP           7
#define ACT_CANCEL_COURSE  8
#define ACT_DOCK_ORBIT     9   /* [y=]: dock at a station / orbit a planet / leave orbit */
#define ACT_FIRE_AT_WILL   10  /* [alpha]: every weapon bearing on the lock empties at it */
#define ACT_FILM_BATTLE    11  /* [sto->]: film the battle just over (offered for 30 s) */
#define ACT_MODE_ATK_Z80   12  /* [1]: engaged, turn the selected weapon to bear */
#define ACT_MODE_ATK_EZ80  13  /* [2]: engaged, you steer; what bears is selected and fires */
#define ACT_MODE_DEFENSE   14  /* [3]: engaged, the strongest shield toward the enemy */
#define ACT_CLOAK          15  /* tactical [alpha]: the cloaking device on / off (1.26) */
#define ACT_INTERPOSE      16  /* map [alpha]: the QI Drive jumps to the course (1.27) */
#define ACT_MULTI_TARGET   17  /* [apps]: lock one ship, or as many as the sensors keep (1.32) */
#define ACT_SHIELDS_EQUAL  18  /* [(]: share the shields' charge between the sides (1.33) */
#define ACT_SHIELDS_FACE   19  /* [)]: ... or keep it on those facing the locked ships */
#define ACT_POINT_DEFENSE  20  /* [.]: lasers shoot down incoming rounds, on / off (1.39) */
#define PART_QI_DRIVE      30
#define PART_QTEL          39   /* quantum teleporter (1.37) */

/* POWER_SET / POWER systems */
#define SYS_ENGINES        0
#define SYS_SHIELDS        1
#define SYS_SENSORS        2
#define SYS_WEAPONS        3
#define SYS_COOLING        4
#define SYS_RCS            5
#define SYS_LIFE           6
#define NSYSTEMS           7
#define LEVEL_MAX          10

#define COURSE_CENTRE      0xFF   /* COURSE body: the sector centre */

/* ---- server -> client (0x80-0xFF) ----------------------------------- */
#define MSG_WELCOME        0x81
#define MSG_REJECT         0x82
#define MSG_PONG           0x83
#define MSG_LOGIN          0x84
#define MSG_TOKENS         0x85
#define MSG_CHALLENGE      0x86
#define MSG_SECTOR         0x90
#define MSG_STATUS         0x92
#define MSG_EVENT          0x93
#define MSG_MESSAGE        0x94
#define MSG_LONGSCAN       0x95
#define MSG_VIEW           0x96
#define MSG_CONTACTS       0x97
#define MSG_POWER          0x98
#define MSG_SPRITE         0x99
#define MSG_PALETTE        0x9A
#define MSG_NOTICE         0x9B
#define MSG_CHAT           0x9C
#define MSG_PARTS          0xA0
#define MSG_DESIGN_RESULT  0xA1
#define MSG_FRAMES         0xA2
#define MSG_TEMPLATES      0xA3
#define MSG_ASSET_RESULT   0xA4
#define MSG_MARKET         0xA5
#define MSG_SYSTEMS        0xA6
#define MSG_PART           0xA7
#define MSG_PANEL          0xA8
#define MSG_HINT           0xA9
#define MSG_UI             0xAA   /* replaces MSG_PANEL (protocol 1.31) */

/* REJECT reasons */
#define REJECT_BAD_VERSION 1
#define REJECT_BAD_NAME    2
#define REJECT_FULL        3
#define REJECT_NAME_IN_USE 4
#define REJECT_LOGIN_FAILED 5
#define REJECT_NAME_OWNED  6
#define REJECT_RESTARTING  7   /* the nightly restart: also sent mid-game */

#define WELCOME_HAS_DESIGN 0x01

/* body kinds (unknown kinds draw as nothing and are named "?") */
#define BODY_STAR          1
#define BODY_PLANET        2
#define BODY_STATION       3
#define BODY_ASTEROIDS     4
#define BODY_NEBULA        5
#define BODY_BLACKHOLE     6
#define BODY_BYTES         17     /* u8 kind, fix32 x y z, u32 radius_km (then str name) */
#define BODY_NAME_MAX      12     /* SECTOR body name, chars ("" = name it by kind) */

/* contact kinds */
#define CK_PLAYER          1
#define CK_HOSTILE         2
#define CK_NEUTRAL         3
#define CK_ROCKET          4
#define CK_STATION         6
#define CK_CACHE           7   /* credits left by a destroyed Vex: fly through */
#define CK_STARBASE        8   /* a player's station (targetable) */
#define CK_FRIEND          9   /* an ally: a member of your station, a treaty's ship (1.40) */
#define CK_FOE             10  /* a pilot who attacked you lately (1.40) */

/* STATUS flags */
#define STF_WARPING        0x01
#define STF_DOCKED         0x02
#define STF_COURSE         0x04
#define STF_THIRD          0x08
#define STF_OVERHEAT       0x10
#define STF_BROWNOUT       0x20
#define STF_ORBIT          0x40
#define STF_DESTROYED      0x80

/* STATUS flags2 */
#define STF2_BLACKOUT      0x01   /* power failure: everything down until 25 % */
#define STF2_SALVO         0x02   /* fire at will under way */
#define STF2_ENGAGED       0x04   /* locked and following (X,T,theta,n) */
#define STF2_MODE          0x18   /* combat mode (>> STF2_MODE_SHIFT): 0 ATK Z80, 1 ATK eZ80, 2 DEFENSE */
#define STF2_MODE_SHIFT    3
#define STF2_COLLIDE       0x20   /* on course into a body, nearly too fast to stop (1.23) */
#define STF2_CLOAKED       0x40   /* hidden by the cloaking device (1.26) */
#define STF2_CLOAK_WAIT    0x80   /* cloak on, but shown until the guns are cold */
#define READ_ERR           255    /* a hull (CONTACTS, target_hull) or hostiles (LONGSCAN)
                                   * the sensors fail to read (void space, 1.26) */

#define SHIELDS_NONE       255
#define GAS_NONE           255    /* STATUS gas: no reactor that burns it */
#define GAS_INTAKE         0x80   /* ... collecting */
#define GAS_NA             0xFFFFu

/* weapon states */
#define WS_OK              0
#define WS_DAMAGED         1
#define WS_OFFLINE         2   /* knocked out */
#define WS_OVERHEATED      3
#define WS_OFF             4   /* switched off by the pilot (1.41) */
#define WS_SCRAMBLED       5   /* back in some seconds (1.41) */

/* EVENT kinds */
#define EV_HIT             1
#define EV_DESTROYED       2
#define EV_WARP_ENGAGED    3
#define EV_SECTOR          4
#define EV_DOCKED          5
#define EV_RESPAWN         6
#define EV_LAUNCHED        7
#define EV_WARP_DROPPED    8
#define EV_COURSE_DONE     9
#define EV_CREDITS         10
#define EV_HIT_DEALT       11  /* to the shooter: its shot hit a */

/* EVENT 8 reasons */
#define WD_PILOT           0
#define WD_POWER           1
#define WD_ENGINE          2
#define WD_AUTOPILOT       3
#define WD_RIM             4
#define WD_GRAVITY         5
#define WD_HEAT            6

/* EVENT HIT damage flags (b >> 8) */
#define DK_THERMAL         0x01
#define DK_KINETIC         0x02
#define DK_EXPLOSIVE       0x04
#define DK_SHIELDED        0x08
#define DK_MODULE_LOST     0x80

/* VIEW */
#define VIEWF_THIRD        0x01
#define VIEWF_TARGET       0x02
#define VIEWF_WARP         0x04
#define VIEWF_GLOW         0x08     /* a glow_t's fields follow the counts (1.26) */
#define GLOW_RINGS         9
#define GLOW_BYTES         14
#define GLOW_R_MAX         800
#define OP_LINE            1
#define OP_DOT             2
#define OP_DISC            3
#define OP_RING            4
#define OP_BRACKET         5
#define OP_ARROW           6
#define OP_CROSS           7
#define OP_SPRITE          8   /* slot, x, y (i16): sprite top-left */

/* Sprites (PROTOCOL.md "SPRITE") */
#define SPRITE_POOL        16384u
#define SPRITE_SLOTS       64
#define SPRITE_CACHE       0x01
#define SPRITE_SCALE_SHIFT 1
#define SPRITE_HDR         10
#define SPRITE_COLORS      16    /* a sprite's colour table (4 bits per pixel) */
#define ART_BASE           20    /* palette 20..255: the art palette (PALETTE) */
#define ART_COLORS         (256 - ART_BASE)
#define NOTICE_MAX         600

/* MESSAGE channels */
#define CHAN_SYSTEM        0
#define CHAN_MISSION       1
#define CHAN_HAIL          2
#define CHAN_ALERT         3   /* a contact turned hostile */

/* Assets (PROTOCOL.md "Assets") */
#define ASSET_MAX_TAG      31
#define ASSET_FMT_MODEL    1
#define ASSET_FMT_TEXTURE  2
#define ASSET_FMT_MESH     3
#define ASSET_FMT_PALETTE  4
#define ASSET_MAX_LEN      (3u + ASSET_MAX_TEX * ASSET_MAX_TEX)
#define ASSET_MAX_FACES    96
#define ASSET_MAX_MESH_EDGES 64
#define FACE_TWO_SIDED     0x80
#define FACE_COLOR_MASK    0x1F
#define ASSET_MAX_VERTS    64
#define ASSET_MAX_EDGES    128
#define ASSET_MAX_TEX      64
/* Players customise only their own ship and their colours; tags 1-6
 * (scenery in early 1.3 drafts) are retired and refused by the server. */
#define TAG_SHIP           0
#define TAG_PALETTE        7

/* Decoded strings are truncated to this many characters for storage (the
 * full wire string is still consumed). */
#define PROTO_TEXT_MAX     96

/* catalog limits kept by the client */
#define MAX_PARTS          48
#define MAX_FRAMES         6
#define MAX_TEMPLATES      6
#define PART_NAME_MAX      16
#define PART_ABBR_MAX      4
#define BLURB_MAX          30

typedef struct {
    uint8_t frame;
    uint8_t n[NSECT];
    uint8_t slot[NSECT][MAX_SLOTS];
} design_t;

typedef struct {
    uint8_t  major, minor;
    uint16_t player_id;
    uint8_t  tick_rate;
    uint8_t  flags;
    char     motd[PROTO_TEXT_MAX + 1];
} msg_welcome_t;

typedef struct {
    uint8_t reason;
    char    text[PROTO_TEXT_MAX + 1];
} msg_reject_t;

/* LOGIN: sign in on another device before WELCOME */
#define LOGIN_CODE_MAX 16
typedef struct {
    uint16_t expires;                    /* seconds */
    char     url[PROTO_TEXT_MAX + 1];    /* no scheme */
    char     code[LOGIN_CODE_MAX + 1];
} msg_login_t;

/* TOKENS: a saved sign-in for this server. The ID goes in the next HELLO;
 * the key never goes back on the wire (PROOF proves it). The key is a
 * secret: never shown or logged. Both point into the frame. */
#define SESSION_ID_LEN  8
#define SESSION_KEY_LEN 32
typedef struct {
    const uint8_t *id;                   /* SESSION_ID_LEN bytes */
    const uint8_t *key;                  /* SESSION_KEY_LEN bytes */
} msg_tokens_t;

/* CHALLENGE: HELLO's session ID is known; answer PROOF (proto_proof_msg). */
#define NONCE_LEN 16
#define PROOF_LEN 32                     /* HMAC-SHA256 */
typedef struct {
    uint8_t nonce[NONCE_LEN];
} msg_challenge_t;

/* One static body of the current sector (chart units: fix32 light-seconds
 * from the sector centre). */
typedef struct {
    uint8_t  kind;
    int32_t  x, y, z;
    uint32_t radius_km;
    char     name[BODY_NAME_MAX + 1];   /* "" = no proper name */
} body_t;

typedef struct {
    uint8_t        sx, sy;
    uint16_t       seed;
    uint8_t        count;
    uint8_t        stations, stars;
    const uint8_t *bodies;    /* count x {BODY_BYTES, str name}, validated */
} msg_sector_t;

typedef struct {
    uint8_t structure, armor, heat;
} wire_section_t;

typedef struct {
    uint8_t  part, section, state;
    uint8_t  ammo;            /* ready rounds in the magazine, 255 = n/a */
    uint8_t  ready;
    uint16_t reserve;         /* rounds of its ammo in the hold, 0xFFFF = n/a */
} wire_weapon_t;

#define RESERVE_NA 0xFFFFu
#define EXTRA_MAX  2               /* locks besides the target */

typedef struct {
    uint16_t       id;
    uint8_t        sx, sy;
    int32_t        x, y, z;        /* fix32 ls */
    uint8_t        heading;
    uint8_t        flags;
    uint32_t       speed, set_speed, max_speed;   /* m/s */
    uint8_t        warp_set, warp_max, warp_now;  /* x10 */
    uint8_t        capacitor, shields, hull;
    wire_section_t sec[NSECT];
    uint8_t        shield[NSECT];  /* charge of the facet covering each, or SHIELDS_NONE (1.24) */
    uint8_t        weapon_sel;
    uint8_t        nweapons;
    wire_weapon_t  weapons[MAX_WEAPONS];
    uint16_t       target_id;
    uint32_t       target_range;   /* m */
    uint8_t        target_hull;
    uint32_t       credits;
    uint8_t        flags2;         /* STF2_* */
    uint8_t        grav;           /* pull, % of the drive's tolerance (0 none) (1.22) */
    uint8_t        grav_dir;       /* its chart angle */
    uint8_t        grav_flat;      /* 0..100 of it in the chart's plane */
    uint8_t        patrol_sx, patrol_sy;  /* the patrol mission's sector (1.23) */
    uint8_t        patrol_body;    /* its body there; PATROL_NONE: no patrol */
    uint8_t        patrol_done, patrol_need;  /* Vex destroyed of how many */
    uint8_t        gas;                       /* % of the tank | GAS_INTAKE; GAS_NONE (1.26) */
    uint8_t        multi;          /* multi-target on: ships it can lock; 0: off (1.32) */
    uint16_t       extra[EXTRA_MAX];          /* ... those locked besides target_id; 0: none */
    uint8_t        orders;         /* ORDER_* (1.41) */
} msg_status_t;
#define ORDER_FACE  0x01           /* shields kept toward the locked ships, not shared equally */
#define ORDER_PD    0x02           /* point defense on */
#define PATROL_NONE 0xFF
#define GRAV_YELLOW 66             /* grav from here: yellow line, ... */
#define GRAV_RED    90             /* ... red, and the HUD's icon flashes */

typedef struct {
    uint8_t  kind;
    uint16_t a, b;
} msg_event_t;

typedef struct {
    uint8_t channel;
    char    text[PROTO_TEXT_MAX + 1];
} msg_message_t;

/* CHAT (0x9C): a chat line. from: a callsign, or WEB (the website). */
#define CHAT_MAX           64
#define CHAT_F_WEB         0x01
#define CHAT_F_OWN         0x02   /* this client's own line, echoed */
#define CHAT_F_NOTE        0x04   /* said of them, not by them: "KAI signed in" (1.40) */
typedef struct {
    uint8_t flags;
    char    from[PROTO_NAME_MAX + 1];
    char    text[CHAT_MAX + 1];
} msg_chat_t;

typedef struct {
    uint8_t sx, sy, hostiles, stations, stars;
} wire_scan_t;

/* LONGSCAN / VIEW / CONTACTS / catalog payloads are not copied by the
 * decoder: it validates the bytes and points at them. They stay valid until
 * the next net_next_frame()/net_pump(), so the consumer copies what it keeps. */
typedef struct {
    uint8_t        count;
    const uint8_t *entries;
} msg_longscan_t;

/* The light that fills space near a star (1.26): `ambient` everywhere, and
 * GLOW_RINGS rings from r0 out to r round (x, y), toward `core` (r 0: none). */
typedef struct {
    int16_t  x, y;
    uint16_t r0, r;
    uint8_t  core[3], ambient[3];
} glow_t;

#define MAX_SLIDES 24
#define SLIDE_ONE  32
typedef struct {
    uint16_t       tick;      /* view number, echoed in VIEW_ACK */
    uint8_t        flags;
    uint8_t        turn;      /* deg/s the pilot's steering turns at; 0 = no prediction */
    uint8_t        in_seq;    /* the newest INPUT the server had applied */
    uint16_t       in_age;    /* ms its controls had turned the ship by this view */
    uint8_t        nslides;   /* runs from the first prim: how far each pans */
    uint8_t        count;
    const uint8_t *slides;    /* nslides x { u8 prims, i8 share of a star's pan / SLIDE_ONE } */
    const uint8_t *prims;     /* validated primitive bytes */
    uint16_t       len;       /* their total length */
    glow_t         glow;      /* if flags & VIEWF_GLOW */
} msg_view_t;

#define CONTACT_BYTES 12      /* u16 id, u8 kind, i8 rx ry rz, u32 range, u8 bearing, u8 hull */
typedef struct {
    uint8_t        count;
    const uint8_t *entries;   /* count x CONTACT_BYTES */
} msg_contacts_t;

typedef struct {
    uint8_t  system, level;
    uint16_t draw;            /* tenths of PU/s */
    uint8_t  supplied;        /* 0..100 % */
} wire_system_t;

typedef struct {
    uint16_t      gen, gen_max, demand, cap, cap_max;   /* tenths */
    uint16_t      gas, gas_min;     /* kg aboard, minutes it lasts; GAS_NA (1.26) */
    uint8_t       n;
    wire_system_t sys[MAX_SYSTEMS];
} msg_power_t;

typedef struct {
    uint8_t        count;     /* entries in the message */
    const uint8_t *p;         /* validated payload (starts after count) */
    uint16_t       len;
    uint32_t       credits;   /* FRAMES only */
    uint8_t        total, first;   /* PARTS only: entries first.. of total */
} msg_list_t;

typedef struct {
    uint8_t  mode, ok;
    uint32_t price;
    int32_t  charge;
    uint32_t credits;
    uint16_t mass, gen, draw;       /* gen/draw in tenths of PU/s */
    uint32_t max_speed;             /* m/s */
    uint8_t  warp_max;              /* x10 */
    uint8_t  accel, turn, rockets, shields;   /* rockets: rounds ready in all launchers */
    uint16_t capacitor;             /* tenths of PU */
    uint32_t hold_kg;               /* cargo capacity */
    uint8_t  armor[NSECT];
    char     text[PROTO_TEXT_MAX + 1];
} msg_design_result_t;

typedef struct {
    uint8_t tag, ok;
    char    text[PROTO_TEXT_MAX + 1];
} msg_asset_result_t;

/* PANEL: a list screen the server lays out (station Buy / Sell / Store /
 * Refit / Base Inv / Base Build, the cargo hold, founding a station). Rows are a window
 * (first .. first + nrows - 1) of `total`; cells are '|'-separated, drawn
 * at cols[] (x / 2; cell 0 at the left, 0 = right-aligned). */
#define PANEL_TABS_MAX   6
#define PANEL_TAB_LEN    10
#define PANEL_ROWS_MAX   16
#define PANEL_COLS_MAX   4
#define PANEL_CELL_MAX   40
#define PANEL_NONE       0
#define PANEL_STATION    1
#define PANEL_CARGO      2
#define PANEL_SPACE      3
#define PANEL_MISSIONS   4   /* the chart's third page: Sector | Tactical | [Transport |] Missions | PDA (1.28) */
#define PANEL_INTEL      5   /* [math]: the locked ship, scanned (1.30) */
#define PANEL_PDA        6   /* the chart's fourth page: the pilot's intel (1.36) */
#define PANEL_TRANSPORT  7   /* the chart's QTEL page (1.37; only shown when fitted) */
#define PK_OPEN          0
#define PK_SELECT        1
#define PK_TAB           2
#define PK_ADD           3
#define PK_SUB           4
#define PK_ENTER         5
#define PK_DEL           6
#define PK_SECOND        7
#define PK_TEXT          8
#define PK_CLOSE         9
#define PK_STAT          10     /* [stat]: the page behind the row, or back (1.35) */
#define PK_ALPHA         11     /* [alpha]: trade request or pacify (transport tab, 1.37) */
#define PANEL_F_SEL      0x01
#define PANEL_F_REFIT    0x02   /* open the shipyard */
#define PANEL_F_SHOW     0x04   /* show it now ([y=] in space) */
#define PROW_HEAD        0x01
#define PROW_DIM         0x02
#define PROW_GOOD        0x04
#define PROW_WARN        0x08
#define PROW_TEXT        0x10   /* ENTER types a line for it */
#define PANEL_TEXT_MAX   16

/* MSG_UI class and sub codes (protocol 1.31) */
#define UI_CLASS_DOCK      1
#define UI_CLASS_CARGO     2
#define UI_CLASS_SENSORS   3
#define UI_CLASS_POWER     4
#define UI_CLASS_SYSTEMS   5
#define UI_CLASS_MAP       6
#define UI_CLASS_TRANSPORT 7   /* quantum teleporter tab (1.37) */

#define UI_SUB_WAYPOINT    1
#define UI_SUB_STATION     2
#define UI_SUB_SPACE       3
#define UI_SUB_HOLD        1
#define UI_SUB_MISSIONS    2
#define UI_SUB_PDA         3   /* (1.36) */
#define UI_SUB_SCAN        1

#define UI_F_SEL           0x01
#define UI_F_REFIT         0x02   /* open the shipyard */
#define UI_F_BACK          0x08   /* a page behind a row: [stat] / [clear] go back (1.35) */
#define UI_TEXT_MAX        PANEL_TEXT_MAX

/* MSG_UI keymask bits */
#define UI_KEY_SELECT      0x01
#define UI_KEY_TAB         0x02
#define UI_KEY_ADD         0x04
#define UI_KEY_SUB         0x08
#define UI_KEY_ENTER       0x10
#define UI_KEY_DEL         0x20
#define UI_KEY_SECOND      0x40
#define UI_KEY_TYPE        0x80

typedef struct {
    uint8_t flags;
    char    cells[PANEL_CELL_MAX + 1];
} panel_row_t;

typedef struct {
    uint8_t     panel, tab, ntabs;
    char        tabs[PANEL_TABS_MAX][PANEL_TAB_LEN + 1];
    uint8_t     sel, flags;
    char        title[27], corner[19], info[53];
    uint8_t     ncols, cols[PANEL_COLS_MAX];
    char        heads[53];
    uint8_t     total, first, nrows;
    panel_row_t rows[PANEL_ROWS_MAX];
    char        detail[105], note[53], keys[121];
} msg_panel_t;

/* MSG_UI (0xAA, protocol 1.31): same layout as PANEL but with class_/sub/keymask
 * added; class_ routes to the right screen, sub names the specific view. */
typedef struct {
    uint8_t class_, sub, tab, ntabs;
    char        tabs[PANEL_TABS_MAX][PANEL_TAB_LEN + 1];
    uint8_t     sel, flags, keymask;
    char        title[27], corner[19], info[53];
    uint8_t     ncols, cols[PANEL_COLS_MAX];
    char        heads[53];
    uint8_t     total, first, nrows;
    panel_row_t rows[PANEL_ROWS_MAX];
    char        detail[105], note[53], keys[121];
} msg_ui_t;

/* SYSTEMS: every part's alloy and health and the workshop job. */
#define SYSTEMS_MAX      30
#define SYSTEMS_TEXT_MAX 60
#define SYS_HULL         0xFF   /* section of the hull row */
#define SYS_OP_QUERY     0
#define SYS_OP_REPAIR    1
#define SYS_OP_BUILD     2
#define SYS_OP_STOP      3
#define SYS_OP_PART      4      /* answered with PART */
#define SYS_OP_UPGRADE   5      /* alloy byte: the stat */
#define SYS_OP_LOAD      6      /* alloy byte: the MARKET item */
#define SYS_OP_HARDPOINT 7      /* section: where the new slot goes */
#define SYS_OP_STOP_SLOT 8      /* stop the first hardpoint (1.26) */
#define SYS_OP_POWER     9      /* sec+slot: 0=offline, 1=online */
#define SYS_JOB_REPAIR   1
#define SYS_JOB_BUILD    2
#define SYS_JOB_UPGRADE  3
#define SYS_F_FIGHT      0x01
#define SYS_F_STATION    0x02
#define SYS_F_DOCKED     0x04
#define ALLOY_STEEL      0
#define ALLOY_TITANIUM   1
#define ALLOY_DURASTEEL  2
#define ALLOY_ELECTRUM   3      /* (1.29) */
#define ALLOY_NEUTRONIUM 4      /* (1.42) */
#define ALLOY_VOIDSTEEL  5      /* (1.42) */
#define ALLOY_COUNT      6

typedef struct {
    uint8_t  section, slot, part, alloy, health;
    uint8_t  plates;    /* rebuild cost; bit 7: slot is offline (SYS_OP_POWER) */
    uint16_t build_s;
} systems_row_t;

typedef struct {
    uint8_t       flags;
    uint16_t      plates[ALLOY_COUNT];   /* steel..voidsteel plates in the hold */
    uint8_t       job, job_section, job_slot, job_alloy;     /* (hardpoints: slot_jobs) */
    uint16_t      job_left;              /* s */
    uint8_t       hull;                  /* % */
    uint8_t       hull_alloy;            /* the frame's ALLOY_* */
    uint16_t      hull_plates;           /* plates of the next alloy a frame rebuild takes */
    uint16_t      hull_build_s;          /* s a frame rebuild would take from here */
    uint8_t       queued;                /* jobs waiting behind the current one */
    uint16_t      kits;                  /* hardpoint kits in the hold */
    uint16_t      slot_plates;           /* frame-alloy plates a hardpoint takes */
    uint8_t       slot_mask;             /* bit n: section n can take another slot */
    uint8_t       slot_jobs;             /* hardpoints ordered (1.26) ... */
    uint8_t       slot_section;          /* ... the first one's section */
    uint16_t      slot_left;             /* ... and s until it is done */
    uint8_t       count;
    systems_row_t rows[SYSTEMS_MAX];
    char          text[SYSTEMS_TEXT_MAX + 1];
} msg_systems_t;

/* HINT: what the mission needs next (1.28); no text: nothing to show. */
#define HINT_TEXT_MAX    38

typedef struct {
    uint8_t  color, sx, sy, body;   /* body 0xFF: no place */
    uint16_t ship;                  /* a CONTACTS id, 0: none */
    char     text[HINT_TEXT_MAX + 1];
} msg_hint_t;

/* PART: one fitted part's stats, upgrades and munitions (SYSTEMS_OP 4-6). */
#define PART_LINES_MAX   12
#define PART_UPS_MAX     4
#define PART_MUNS_MAX    4
#define PART_LABEL_MAX   12
#define PART_VALUE_MAX   16
#define STAT_LEVEL_MAX   14            /* a ship's part: 7, a station's: 14 */
#define COST_POINTS      0x80000000UL  /* part_up_t.cost: the rest is stealth points (1.26) */

typedef struct {
    char label[PART_LABEL_MAX + 1];
    char value[PART_VALUE_MAX + 1];
} part_line_t;

typedef struct {
    uint8_t  stat;
    char     name[PART_LABEL_MAX + 1];
    uint8_t  level, max_level;
    uint32_t cost;            /* credits for the next level, 0 = at the top */
    uint16_t seconds;
} part_up_t;

typedef struct {
    uint8_t  item;
    char     name[PART_NAME_MAX + 1];
    uint16_t have;
} part_mun_t;

typedef struct {
    uint8_t     section, slot, part, alloy, health;
    uint16_t    hp, max_hp;
    uint8_t     resist[3];   /* % of thermal, kinetic, explosive taken */
    uint8_t     nlines;
    part_line_t lines[PART_LINES_MAX];
    uint8_t     nups;
    part_up_t   ups[PART_UPS_MAX];
    uint8_t     munition;    /* item loaded, 0 = not a launcher */
    uint8_t     nmuns;
    part_mun_t  muns[PART_MUNS_MAX];
    char        text[SYSTEMS_TEXT_MAX + 1];
} msg_part_t;

typedef struct {
    uint8_t        slot, flags, w, h;
    uint16_t       base, len, at;
    const uint8_t *data;      /* this chunk */
    uint16_t       n;
} msg_sprite_t;

typedef struct {
    uint8_t        first, count;   /* entries first .. first+count-1 */
    const uint8_t *rgb;            /* count x {r, g, b}, in the frame */
} msg_palette_t;

typedef struct {
    uint8_t        flags;
    char           title[PROTO_TEXT_MAX + 1];
    const uint8_t *text;           /* len bytes in the frame: printable or '\n' */
    uint16_t       len;            /* <= NOTICE_MAX */
} msg_notice_t;

typedef struct {
    uint8_t type;
    union {
        msg_welcome_t       welcome;
        msg_reject_t        reject;
        msg_login_t         login;
        msg_tokens_t        tokens;
        msg_challenge_t     challenge;
        uint16_t            pong_token;
        msg_sector_t        sector;
        msg_status_t        status;
        msg_event_t         event;
        msg_message_t       message;
        msg_chat_t          chat;
        msg_longscan_t      longscan;
        msg_view_t          view;
        msg_contacts_t      contacts;
        msg_power_t         power;
        msg_list_t          list;      /* PARTS, FRAMES, TEMPLATES */
        msg_design_result_t result;
        msg_asset_result_t  asset;
        msg_sprite_t        sprite;
        msg_palette_t       palette;
        msg_notice_t        notice;
        msg_panel_t         panel;
        msg_ui_t            ui;
        msg_hint_t          hint;
        msg_systems_t       systems;
        msg_part_t          part;
    } u;
} proto_msg_t;

typedef enum {
    PROTO_OK = 0,
    PROTO_UNKNOWN,   /* type not known to this client */
    PROTO_MALFORMED, /* payload too short / out of range */
} proto_result_t;

/* Decode one frame body (type byte already split off). Trailing bytes past
 * a known message's fields are ignored for forward compatibility. */
proto_result_t proto_decode(uint8_t type, const uint8_t *payload,
                            uint16_t len, proto_msg_t *out);

void proto_longscan_entry(const msg_longscan_t *ls, uint8_t i, wire_scan_t *e);
void proto_sector_body(const msg_sector_t *s, uint8_t i, body_t *b);

/* Little-endian readers for validated buffers (VIEW prims, CONTACTS). */
int16_t  proto_i16(const uint8_t *p);
uint32_t proto_u32(const uint8_t *p);

/* Payload bytes of a VIEW op after the op byte; 0 = unknown op. */
uint8_t proto_op_size(uint8_t op);

/* ---- catalog entries (read from a validated msg_list_t) -------------- */
typedef struct {
    uint8_t  id;
    char     name[PART_NAME_MAX + 1];
    char     abbr[PART_ABBR_MAX + 1];
    uint8_t  cat, mass;
    uint16_t cost;            /* credits */
    int16_t  power;           /* tenths of PU/s, > 0 generator */
    uint8_t  mask;
    char     blurb[BLURB_MAX + 1];
} part_t;

typedef struct {
    uint8_t  id;
    char     name[PART_NAME_MAX + 1];
    uint8_t  slots[NSECT];
    uint16_t structure, keel, mass;
    uint16_t cost;            /* credits */
} frame_t;

typedef struct {
    char     name[PART_NAME_MAX + 1];
    char     blurb[BLURB_MAX + 1];
    design_t design;
} template_t;

/* Each fills at most max entries and returns how many were stored. For
 * TEMPLATES, *current receives the saved design and *has_current is set. */
uint8_t proto_read_parts(const msg_list_t *l, part_t *out, uint8_t max);
uint8_t proto_read_frames(const msg_list_t *l, frame_t *out, uint8_t max);
uint8_t proto_read_templates(const msg_list_t *l, template_t *out, uint8_t max,
                             design_t *current, bool *has_current);

/* Encoders write a complete frame (length header included) into out and
 * return its total size in bytes; 0 on invalid arguments. out must hold
 * PROTO_ENC_MAX bytes. */
#define PROTO_ENC_MAX (PROTO_HDR_LEN + 2 + 2 * (ASSET_MAX_TAG + 1))
/* HELLO naming a saved sign-in (session_id: SESSION_ID_LEN bytes, or NULL). */
uint8_t proto_enc_hello(uint8_t *out, const char *name, const uint8_t *session_id);
/* PROOF: mac = HMAC-SHA256(key, the bytes of proto_proof_msg). */
uint8_t proto_enc_proof(uint8_t *out, const uint8_t *mac);
/* The bytes PROOF's HMAC covers: "EXPANCE-PROOF" | nonce | id | u8 len | name
 * (out: PROOF_MSG_MAX bytes). Returns the length; 0 on an invalid name. */
#define PROOF_LABEL     "EXPANCE-PROOF"
#define PROOF_LABEL_LEN 13
#define PROOF_MSG_MAX   (PROOF_LABEL_LEN + NONCE_LEN + SESSION_ID_LEN + 1 + PROTO_NAME_MAX)
uint8_t proto_proof_msg(uint8_t *out, const uint8_t *nonce, const uint8_t *session_id,
                        const char *name);
uint8_t proto_enc_ping(uint8_t *out, uint16_t token);
uint8_t proto_enc_bye(uint8_t *out);
/* t: now_ms() when sent (wraps); the server replays the steering timeline */
uint8_t proto_enc_input(uint8_t *out, uint8_t seq, uint16_t controls, uint16_t t);
uint8_t proto_enc_scan(uint8_t *out);
uint8_t proto_enc_action(uint8_t *out, uint8_t action);
uint8_t proto_enc_view_ack(uint8_t *out, uint16_t tick);
uint8_t proto_enc_power_set(uint8_t *out, uint8_t system, uint8_t level);
uint8_t proto_enc_course(uint8_t *out, uint8_t sx, uint8_t sy, uint8_t body);
/* PANEL_OP: a key (PK_*) on PANEL `panel`; text for PK_TEXT (else NULL) */
uint8_t proto_enc_panel_op(uint8_t *out, uint8_t panel, uint8_t tab, uint8_t row, uint8_t key,
                           const char *text);
/* UI_ACK (protocol 1.31): a key on a MSG_UI screen; text for PK_TEXT (else NULL) */
uint8_t proto_enc_ui_ack(uint8_t *out, uint8_t class_, uint8_t sub, uint8_t tab, uint8_t row,
                         uint8_t key, const char *text);
/* TARGET: lock contact `id` (0 clears); flags TARGET_INTERCEPT / TARGET_FOLLOW. */
uint8_t proto_enc_target(uint8_t *out, uint16_t id, uint8_t flags);
/* SYSTEMS_OP: op SYS_OP_*, section (SYS_HULL = hull row), slot, alloy (build;
 * the stat for an upgrade, the item for a load). */
uint8_t proto_enc_systems_op(uint8_t *out, uint8_t op, uint8_t section, uint8_t slot,
                             uint8_t alloy);
uint8_t proto_enc_design(uint8_t *out, uint8_t mode, const design_t *d);
/* CHAT: 1..CHAT_MAX printable characters (0 if not) */
uint8_t proto_enc_chat(uint8_t *out, const char *text);
/* entries: n x {u8 tag, u8 format}, n <= ASSET_MAX_TAG + 1 */
uint8_t proto_enc_manifest(uint8_t *out, const uint8_t *entries, uint8_t n);
/* ASSET: writes the 8-byte header (length, type, tag, total, at) for a
 * chunk of n bytes of an asset value of `total` bytes; the chunk's bytes
 * follow it on the wire unchanged. n <= PROTO_ASSET_CHUNK. */
#define PROTO_ASSET_HDR   8
#define PROTO_ASSET_CHUNK (PROTO_MAX_LEN - 1u - 5u)
uint8_t proto_enc_asset_header(uint8_t *out, uint8_t tag, uint16_t total,
                               uint16_t at, uint16_t n);

/* Check a model asset value (format byte first, as stored in the AppVar
 * and sent in ASSET): counts within limits and length consistent. */
bool proto_model_ok(const uint8_t *v, uint16_t len);
/* Check a solid mesh asset value (format 3: verts, faces, edges). */
bool proto_mesh_ok(const uint8_t *v, uint16_t len);
/* Check a texture asset value (format byte, w, h, w*h pixels). */
bool proto_texture_ok(const uint8_t *v, uint16_t len);
/* Check a palette asset value (format byte, count 1..236, count x RGB). */
bool proto_palette_ok(const uint8_t *v, uint16_t len);

/* True for a character allowed in a wire string (0x20-0x7E). */
static inline bool proto_char_ok(char c)
{
    return c >= 0x20 && c <= 0x7E;
}

const char *proto_reject_reason(uint8_t reason);

#endif
