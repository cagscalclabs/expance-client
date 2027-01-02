/*
 * ExpanCE -- TI-84 Plus CE client.
 *
 * State machine:
 *   TITLE -> SERVERS -> CONNECT -> HANDSHAKE [sign-in] -> SHIPYARD -> PLAY <-> MAP / POWER /
 *                                                                     PANEL / SYSTEMS
 *                                                            |  (ship lost =
 *                                                            |   overlay until
 *                                                            v   the respawn)
 *                                  NOTICE (disconnect / reject / error)
 *   POPUP: a server NOTICE over any in-session screen, until ENTER.
 *
 * SERVERS lists the last five servers connected to (EXPSAVE, save.c) and
 * "New server"; CONNECT edits host, port and callsign. A new server starts
 * out as the public one (EXPANCE_HOST, EXPANCE_PORT: see the makefile).
 *
 * The server renders, so there is no offline mode: the client draws the
 * VIEW draw lists it receives plus its own HUD.
 *
 * Flight keys (held): arrows pitch/yaw, 4/6 roll, 2nd fire.
 * One-shot: +/- speed (warp factor in warp), x warp on/off, [/] all
 * stop, MODE weapon group, ALPHA next target, ZOOM camera 1st/3rd person,
 * GRAPH sector map + sensors, TRACE power management, Y= the station key
 * (dock at a station or orbit a planet; docked: the station's tabs; in
 * empty space: found a station), WINDOW systems (repair and alloy
 * rebuilds; not during a fight), CLEAR leave. A key with several screens
 * opens once; [left]/[right] then cycle its tabs, and +/- change amounts.
 * GRAPH / TRACE again goes back to the view of space.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <keypadc.h>

#include "assets.h"
#ifdef EXPANCE_PROBE
#include <debug.h>
#endif
#include "game.h"
#include "input.h"
#include "auth.h"
#include "net.h"
#include "proto.h"
#include "render.h"
#include "save.h"
#include "shipyard.h"
#include "sprites.h"
#include "util.h"

/* What "New server" starts with (the makefile sets both). */
#ifndef EXPANCE_HOST
#define EXPANCE_HOST "expance.apps.cagscalclabs.net"
#endif
#ifndef EXPANCE_PORT
#define EXPANCE_PORT 20002
#endif
_Static_assert(sizeof EXPANCE_HOST <= SAVE_HOST_MAX + 1, "EXPANCE_HOST fits the host field");

#define KEEPALIVE_MS      1800u  /* INPUT at least every 2 s */
#define PING_MS           5000u
#define SERVER_SILENCE_MS 10000u
#define WELCOME_TIMEOUT_MS 10000u
#define LOGIN_GRACE_MS    15000u /* after the code expires, if no REJECT came */
#define FRAMES_PER_LOOP   48

typedef enum {
    ST_TITLE,
    ST_SERVERS,
    ST_CONNECT,
    ST_HANDSHAKE,
    ST_SHIPYARD,
    ST_PLAY,
    ST_MAP,
    ST_POWER,
    ST_PANEL,
    ST_SYSTEMS,
    ST_PART,
    ST_NOTICE,
    ST_POPUP,
    ST_CHAT,
    ST_CONSOLE,
    ST_QUIT,
} app_state_t;

#define HOST_MAX SAVE_HOST_MAX
#define PORT_MAX 5

static app_state_t state = ST_TITLE;

/* server list + connect form */
static uint8_t server_sel;
static char host_field[HOST_MAX + 1];
static char port_field[PORT_MAX + 1];
static char name_field[PROTO_NAME_MAX + 1];
static uint8_t form_field;                 /* 0 host, 1 port, 2 callsign */
static uint8_t form_mode[3] = {TEXT_DIGITS, TEXT_DIGITS, TEXT_UPPER};
static const char *form_status = "";
static char conn_host[HOST_MAX + 1];
static uint16_t conn_port;

/* session */
static uint8_t hs_step;
static bool welcomed;
static uint32_t hs_start_ms, last_rx_ms, last_input_ms, last_ping_ms;

/* sign-in (LOGIN before WELCOME): copied out of msg, which later frames reuse */
static bool login_active;
static uint32_t login_until_ms;
static char login_url[PROTO_TEXT_MAX + 1];
static char login_code[LOGIN_CODE_MAX + 1];
static uint16_t last_ctl;
static uint8_t input_seq;
static map_view_t map;
static uint8_t power_sel;
static proto_msg_t msg; /* static: too big for the stack */

/* notice screen */
static const char *notice_title = "";
static char notice_line[PROTO_TEXT_MAX + 1];
static const char *notice_line2;

/* server NOTICE popup */
static char popup_title[PROTO_TEXT_MAX + 1];
static char popup_text[NOTICE_MAX + 1];
static bool popup_pending;
static app_state_t popup_back;
static bool save_dirty;            /* EXPSAVE changed: archive it on exit */

/* Write EXPSAVE. Re-creating a variable can move other RAM variables
 * (the OS compacts user memory when the old copy is deleted), so the asset
 * table, which points into EXPASSET in place, is rebuilt afterwards. */
static bool write_save(bool archive)
{
    bool ok = save_store(archive);
    assets_load();
    return ok;
}

/* False if the frame was not queued (the TX queue is backed up). */
static bool send_frame(uint8_t len, const uint8_t *buf)
{
    return len && net_send(buf, len);
}

static void send_action(uint8_t action)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_action(buf, action), buf);
}

static void go_notice(const char *title, const char *line1, const char *line2)
{
    size_t n = strlen(line1);
    if (n > PROTO_TEXT_MAX) n = PROTO_TEXT_MAX;
    memcpy(notice_line, line1, n);
    notice_line[n] = '\0';
    notice_title = title;
    notice_line2 = line2;
    state = ST_NOTICE;
}

static void end_session(bool say_bye)
{
    uint8_t buf[PROTO_ENC_MAX];
    if (say_bye && net_state() == NET_CONNECTED)
        send_frame(proto_enc_bye(buf), buf);
    net_close(say_bye);
    sprites_close();                 /* the temporary pool AppVar goes too */
    assets_load();                   /* deleting it can move EXPASSET in RAM */
    welcomed = false;
}

/* ---- server list + connect form -------------------------------------- */

static void form_new_server(void)
{
    char *p;
    strcpy(host_field, EXPANCE_HOST);
    p = fmt_uint(port_field, EXPANCE_PORT, 1);
    *p = '\0';
}

static void go_servers(void)
{
    server_sel = 0;
    form_status = "";
    state = ST_SERVERS;
}

static void go_connect(void)
{
    form_field = host_field[0] ? 2 : 0;
    if (!name_field[0])
        form_field = 2;
    else if (!host_field[0])
        form_field = 0;
    form_status = "";
    state = ST_CONNECT;
}

static void update_servers(uint32_t now)
{
    uint8_t n = save.nservers;           /* entries 0..n-1, then "New server" */

    if (input_pressed(6, kb_Clear)) {
        state = ST_TITLE;
        return;
    }
    if (input_repeat(7, kb_Up))
        server_sel = server_sel ? (uint8_t)(server_sel - 1) : n;
    if (input_repeat(7, kb_Down))
        server_sel = server_sel < n ? (uint8_t)(server_sel + 1) : 0;
    if (input_pressed(1, kb_Del) && server_sel < n) {
        auth_forget(save.servers[server_sel]);      /* and its saved sign-in */
        save_forget(&save, server_sel);
        save_dirty = true;
        form_status = write_save(false) ? "Server removed" : "Could not update EXPSAVE";
        if (server_sel > save.nservers)
            server_sel = save.nservers;
    } else if (input_pressed(6, kb_Enter)) {
        uint16_t port;
        if (server_sel < n && save_server(&save, server_sel, host_field, &port)) {
            char *p = fmt_uint(port_field, port, 1);
            *p = '\0';
        } else {
            form_new_server();
        }
        go_connect();
        return;
    }
    render_servers(save.servers, save.nservers, server_sel, form_status, now);
}

static bool parse_target(void)
{
    const char *p = port_field;
    uint32_t port = 0;
    size_t hlen = strlen(host_field);

    if (!hlen || hlen > HOST_MAX || !*p)
        return false;
    while (*p) {
        if (*p < '0' || *p > '9')
            return false;
        port = port * 10u + (uint32_t)(*p - '0');
        if (port > 65535u)
            return false;
        p++;
    }
    if (!port)
        return false;
    memcpy(conn_host, host_field, hlen + 1);
    conn_port = (uint16_t)port;
    return true;
}

static void begin_handshake(void);

static void update_connect(uint32_t now)
{
    static const uint8_t caps[3] = {HOST_MAX, PORT_MAX, PROTO_NAME_MAX};
    char *field = form_field == 0 ? host_field : form_field == 1 ? port_field : name_field;
    size_t cap = caps[form_field];
    size_t len = strlen(field);
    char c;

    if (input_repeat(7, kb_Up))
        form_field = form_field ? (uint8_t)(form_field - 1) : 2;
    else if (input_repeat(7, kb_Down))
        form_field = (uint8_t)((form_field + 1) % 3);
    else if (input_pressed(2, kb_Alpha)) {
        uint8_t *m = &form_mode[form_field];
        if (form_field == 1)
            *m = TEXT_DIGITS;           /* a port is digits only */
        else if (form_field == 0)       /* host: lower ↔ digits */
            *m = (*m == TEXT_DIGITS) ? TEXT_LOWER : TEXT_DIGITS;
        else                            /* callsign: ABC → abc → 123 → ABC */
            *m = (*m == TEXT_UPPER) ? TEXT_LOWER : (*m == TEXT_LOWER) ? TEXT_DIGITS : TEXT_UPPER;
    } else if (input_repeat(1, kb_Del)) {
        if (len)
            field[len - 1] = '\0';
    } else if (input_pressed(6, kb_Clear)) {
        if (len)
            field[0] = '\0';
        else
            go_servers();
    } else if (input_pressed(6, kb_Enter)) {
        if (!host_field[0]) {
            form_status = "Enter the server's host name or address";
            form_field = 0;
        } else if (!parse_target()) {
            form_status = "Port must be 1-65535";
            form_field = 1;
        } else if (!name_field[0]) {
            form_status = "Enter a callsign";
            form_field = 2;
        } else {
            form_status = "";
            begin_handshake();
            return;
        }
    } else if ((c = input_typed_char(form_mode[form_field])) != 0) {
        if (form_field != 2 && (c == ' ' || c == ':'))
            c = 0;                      /* no spaces or colons in hosts */
        if (form_field == 1 && (c < '0' || c > '9'))
            c = 0;
        if (c && len < cap && proto_char_ok(c)) {
            field[len] = c;
            field[len + 1] = '\0';
        }
    }
    render_connect(host_field, port_field, name_field, form_field, form_mode[form_field],
                   form_status, now);
}

/* ---- session ---------------------------------------------------------- */

static void begin_handshake(void)
{
    uint32_t now = now_ms();

    welcomed = false;
    login_active = false;
    game_reset();
    hs_step = 0;
    state = ST_HANDSHAKE;
    if (!sprites_open()) {
        assets_load();
        go_notice("NOT ENOUGH RAM", "Sprites need 16 KB of free RAM.",
                  "Archive EXPANCE and other variables.");
        return;
    }
    assets_load();                   /* creating the pool can move EXPASSET in RAM */
    render_handshake(conn_host, conn_port, 0, "Loading lwIP...", now);
    if (!net_stack_start()) {
        go_notice("NO NETWORK", net_error(), "Is lwIP-CE installed + adapter plugged in?");
        return;
    }
    if (!net_open(conn_host, conn_port)) {
        go_notice("CONNECT FAILED", net_error(), NULL);
        return;
    }
    hs_step = 1;
    hs_start_ms = now_ms();
}

/* Drain received frames. Returns false if the session ended. */
#ifdef EXPANCE_PROBE
static uint32_t dec_t0;
static int8_t dec_kind = -1;
static void dec_close(void)
{
    if (dec_kind >= 0) {
        probe_tk[dec_kind] += probe_ticks() - dec_t0;
        probe_n[dec_kind]++;
        dec_kind = -1;
    }
}
static void dec_open(uint8_t type)
{
    dec_close();
    dec_kind = type == MSG_VIEW ? PT_VIEW : type == MSG_STATUS ? PT_STATUS
             : type == MSG_CONTACTS ? PT_CONTACTS : type == MSG_SPRITE ? PT_SPRITE
             : type == MSG_POWER ? PT_POWER : PT_OTHER;
    dec_t0 = probe_ticks();
}
#define DEC_OPEN(t) dec_open(t)
#define DEC_CLOSE() dec_close()
#else
#define DEC_OPEN(t) do { } while (0)
#define DEC_CLOSE() do { } while (0)
#endif

/* lwIP hands over about one packet each time it is serviced, however many
 * wait. A quick frame comes back for the next soon enough; at 8 frames a
 * second they queue up faster than they are taken, and everything shown is
 * a second or two old. So a pass that comes late takes what there is, for
 * up to DRAIN_MS (a pump costs 10-15 ms, also for nothing). */
#define LATE_MS  45u
#define DRAIN_MS 60u
static uint16_t pumped;              /* bytes the last pump brought */

static bool process_frames(uint32_t now)
{
    static uint32_t last_pass;
    bool late = (uint32_t)(now - last_pass) >= LATE_MS;
    uint8_t type, n;
    const uint8_t *payload;
    uint16_t len;

    last_pass = now;
    for (n = 0; n < FRAMES_PER_LOOP; n++) {
        net_frame_result_t fr;
        proto_result_t pr;

        DEC_CLOSE();
        fr = net_next_frame(&type, &payload, &len);

        if (fr == NET_FRAME_NONE) {
            if (!(net_rx_backlog() || (late && pumped)) ||
                (uint32_t)(now_ms() - now) >= DRAIN_MS)
                break;
#ifdef EXPANCE_PROBE
            probe_n[PT_REFILL]++;
#endif
            pumped = net_pump();
            if (!pumped)
                break;
            n--;                 /* uint8_t: wraps back with the n++ */
            continue;
        }
        if (fr == NET_FRAME_ERROR) {
            end_session(false);
            go_notice("PROTOCOL ERROR", "Invalid frame length from server", NULL);
            return false;
        }
        DEC_OPEN(type);
        pr = proto_decode(type, payload, len, &msg);
        if (pr == PROTO_UNKNOWN) {
            if (!welcomed) {
                end_session(false);
                go_notice("PROTOCOL ERROR", "Unexpected message before WELCOME", NULL);
                return false;
            }
            continue; /* forward compatibility: skip */
        }
        if (pr == PROTO_MALFORMED) {
            end_session(false);
            go_notice("PROTOCOL ERROR", "Malformed message from server", NULL);
            return false;
        }
        last_rx_ms = now;

        switch (type) {
        case MSG_WELCOME:
            if (msg.u.welcome.major != PROTO_MAJOR ||
                msg.u.welcome.minor != PROTO_MINOR) {
                end_session(true);
                go_notice("VERSION MISMATCH", "Server speaks another protocol", NULL);
                return false;
            }
            welcomed = true;
            login_active = false;
            hs_start_ms = now;              /* now waiting for the catalog */
            /* a server that answered: remember it (RAM copy now, quick;
             * archived when the program exits) */
            save_remember(&save, conn_host, conn_port, name_field);
            write_save(false);              /* before assets_send: see there */
            save_dirty = true;
            game_apply(&msg, now);
            if (!assets_send()) {
                end_session(false);
                go_notice("UPLOAD FAILED", net_error(), "Could not send EXPASSET");
                return false;
            }
            break;
        case MSG_LOGIN:
            if (welcomed)
                break;                      /* only meaningful before WELCOME */
            strcpy(login_url, msg.u.login.url);
            strcpy(login_code, msg.u.login.code);
            login_until_ms = now + (uint32_t)msg.u.login.expires * 1000u;
            login_active = true;
            break;
        case MSG_TOKENS: {
            /* saved sign-in: keep it for this server (archived) */
            char entry[SAVE_SERVER_MAX + 1];
            save_entry(entry, conn_host, conn_port);
            auth_store(entry, msg.u.tokens.id, msg.u.tokens.key);
            assets_load();   /* a new variable can move EXPASSET: see write_save */
            break;
        }
        case MSG_CHALLENGE: {
            /* the server knows our saved sign-in: prove we hold its key.
             * Without one (deleted meanwhile), a blank proof: the server
             * then falls back to LOGIN. */
            static uint8_t buf[PROTO_ENC_MAX];
            uint8_t mac[PROOF_LEN];
            char entry[SAVE_SERVER_MAX + 1];
            if (welcomed)
                break;
            save_entry(entry, conn_host, conn_port);
            if (!auth_prove(entry, msg.u.challenge.nonce, name_field, mac))
                memset(mac, 0, sizeof mac);
            net_send(buf, proto_enc_proof(buf, mac));
            memset(mac, 0, sizeof mac);
            break;
        }
        case MSG_REJECT:
            end_session(false);
            if (msg.u.reject.reason == REJECT_RESTARTING)
                go_notice("SERVER RESTARTING", msg.u.reject.text, NULL);
            else
                go_notice("REJECTED", proto_reject_reason(msg.u.reject.reason),
                          msg.u.reject.text);
            /* notice_line2 points into msg, which stays untouched until the
             * next session starts */
            return false;
        case MSG_SPRITE:
            sprites_receive(&msg.u.sprite);
            net_pump();  /* AppVar I/O can be slow; keep lwIP timers fed */
            break;
        case MSG_PALETTE:
            render_set_palette(msg.u.palette.first, msg.u.palette.count,
                               msg.u.palette.rgb);
            break;
        case MSG_NOTICE: {
            size_t tn = strlen(msg.u.notice.title);
            memcpy(popup_title, msg.u.notice.title, tn + 1);
            memcpy(popup_text, msg.u.notice.text, msg.u.notice.len);
            popup_text[msg.u.notice.len] = '\0';
            popup_pending = true;
            break;
        }
        case MSG_PONG:
            world.rtt_ms = (uint16_t)((uint16_t)now - msg.u.pong_token);
            break;
        default:
            game_apply(&msg, now);
            break;
        }
    }
    DEC_CLOSE();
    return true;
}

/* Signing in: show the URL and code, keep the server's idle timer fed with
 * PING, and wait for WELCOME or REJECT (CLEAR cancels, handled by the
 * caller). */
static void update_login(uint32_t now)
{
    uint32_t left = (int32_t)(login_until_ms - now) > 0 ? login_until_ms - now : 0;

    if (net_state() != NET_CONNECTED) {
        go_notice("DISCONNECTED", net_error(), NULL);
        end_session(false);
        return;
    }
    if (!left && (uint32_t)(now - login_until_ms) > LOGIN_GRACE_MS) {
        end_session(true);
        go_notice("SIGN-IN EXPIRED", "The code expired before approval", NULL);
        return;
    }
    if ((uint32_t)(now - last_ping_ms) >= PING_MS) {
        uint8_t buf[PROTO_ENC_MAX];
        send_frame(proto_enc_ping(buf, (uint16_t)now), buf);
        last_ping_ms = now;
    }
    render_login(login_url, login_code, name_field, (uint16_t)(left / 1000u), now);
}

static void update_handshake(uint32_t now)
{
    const char *detail = "";
    net_state_t ns;

    if (input_pressed(6, kb_Clear)) {
        end_session(welcomed || login_active);
        state = ST_CONNECT;
        return;
    }
    net_pump();
    if (!process_frames(now))
        return;
    if (login_active && !welcomed) {
        /* the WELCOME timeout starts over once sign-in ends; signing in on
         * another device takes far longer than WELCOME_TIMEOUT_MS */
        hs_start_ms = now;
        update_login(now);
        return;
    }
    if (welcomed && game_catalog_ready()) {
        uint8_t buf[PROTO_ENC_MAX];
        state = ST_SHIPYARD;
        shipyard_enter();
        if (world.welcome_flags & WELCOME_HAS_DESIGN) {
            /* Returning pilot: skip the design screen and re-launch immediately */
            send_frame(proto_enc_design(buf, 1, &world.saved), buf);
            shipyard.launching = true;
        }
        last_input_ms = last_ping_ms = last_rx_ms = now;
        last_ctl = 0xFFFF;
        return;
    }

    ns = net_state();
    switch (ns) {
    case NET_WAITING:
        hs_step = 1;
        detail = net_link_up() ? (net_local_ip()[0] ? net_local_ip() : "Waiting for DHCP...")
                               : "Waiting for USB link...";
        break;
    case NET_RESOLVING:
        hs_step = 2;
        detail = "Resolving host...";
        break;
    case NET_CONNECTING:
        hs_step = 2;
        detail = "Connecting...";
        break;
    case NET_CONNECTED:
        if (hs_step < 3) {
            static uint8_t buf[PROTO_ENC_MAX];
            char entry[SAVE_SERVER_MAX + 1];
            const uint8_t *id = NULL, *key;
            uint8_t n;
            hs_step = 3;
            hs_start_ms = now;
            /* an earlier sign-in's ID, if any (the key stays here) */
            save_entry(entry, conn_host, conn_port);
            if (!auth_find(entry, &id, &key))
                id = NULL;
            n = proto_enc_hello(buf, name_field, id);
            if (n)
                net_send(buf, n);
        }
        detail = welcomed ? "Loading shipyard..." : "Waiting for WELCOME...";
        if ((uint32_t)(now - hs_start_ms) > WELCOME_TIMEOUT_MS) {
            end_session(true);
            go_notice("NO ANSWER", welcomed ? "Server did not send the catalog"
                                            : "Server did not send WELCOME", NULL);
            return;
        }
        break;
    case NET_CLOSED:
    case NET_FAILED:
    default:
        go_notice("CONNECT FAILED", net_error(), NULL);
        end_session(false);
        return;
    }
    render_handshake(conn_host, conn_port, hs_step, detail, now);
}

static void send_controls(uint16_t ctl, uint32_t now)
{
    uint8_t buf[PROTO_ENC_MAX];
    /* Only a frame that was queued counts as sent: one dropped on a
     * backed-up TX queue is retried next pass, not 1.8 s later. Otherwise a
     * stall of a few seconds while no key is held loses every keepalive
     * and the server drops the connection as idle (10 s). */
    if ((ctl != last_ctl || (uint32_t)(now - last_input_ms) >= KEEPALIVE_MS) &&
        send_frame(proto_enc_input(buf, input_seq, ctl, (uint16_t)now), buf)) {
        game_input_sent(input_seq++, ctl, now);
        last_ctl = ctl;
        last_input_ms = now;
    }
    if ((uint32_t)(now - last_ping_ms) >= PING_MS &&
        send_frame(proto_enc_ping(buf, (uint16_t)now), buf))
        last_ping_ms = now;
}

/* Common per-frame network work. Returns false if the session ended
 * (state already changed). Flight controls are only sent after launch. */
static bool session_tick(uint32_t now, uint16_t ctl, bool flying, bool ack_views)
{
    PROBE_T0();
    pumped = net_pump();
    PROBE_LAP(PR_PUMP);
    if (!process_frames(now))
        return false;
    if (net_state() != NET_CONNECTED) {
        go_notice("DISCONNECTED", net_error(), NULL);
        end_session(false);
        return false;
    }
    if ((uint32_t)(now - last_rx_ms) > SERVER_SILENCE_MS) {
        end_session(false);
        go_notice("DISCONNECTED", "Server stopped responding", NULL);
        return false;
    }
    if (world.view_ack_due && ack_views) {
        /* flow control: one ack per pass, for the newest VIEW taken in */
        uint8_t buf[PROTO_ENC_MAX];
        if (send_frame(proto_enc_view_ack(buf, world.view_tick), buf))
            world.view_ack_due = false;  /* else: retried next pass */
    }
    if (flying) {
        send_controls(ctl, now);
    } else if ((uint32_t)(now - last_ping_ms) >= PING_MS) {
        /* keep the 10 s idle timer fed while in the shipyard */
        uint8_t buf[PROTO_ENC_MAX];
        if (send_frame(proto_enc_ping(buf, (uint16_t)now), buf))
            last_ping_ms = now;
    }
    return true;
}

static void leave_session(void)
{
    end_session(true);
    state = ST_TITLE;
}

static void go_play(void);
static void go_systems(void);
static void go_panel(uint8_t id);
static void send_systems(uint8_t op, uint8_t section, uint8_t slot, uint8_t alloy);

#define SYS_POLL_MS 1000u       /* SYSTEMS asked for again (Systems, a refit) */
static uint32_t sys_polled;
static void poll_systems(uint8_t op, uint8_t section, uint8_t slot);

/* Systems, a part, power and the shipyard: like a panel, drawn only when
 * something on them changed, and after an order not before the server's
 * answer is here (or ANSWER_MS are over). */
#define ANSWER_MS 40u
static bool screen_dirty, screen_asked;
static uint32_t screen_asked_ms;

/* look: what changes on the screen without a message (the selection, a
 * blink, a reply that times out). */
static bool screen_due(uint32_t look)
{
    static uint32_t drawn_look;
    if (world.news & NEWS_ANSWER)
        screen_asked = false;
    if (world.news & NEWS_LOOK)
        screen_dirty = true;
    world.news = 0;
    if (screen_asked && (uint32_t)(now_ms() - screen_asked_ms) < ANSWER_MS)
        return false;                /* (keys are still read meanwhile) */
    screen_asked = false;
    if (!screen_dirty && look == drawn_look)
        return false;
    screen_dirty = false;
    drawn_look = look;
    return true;
}

static bool note_up(uint32_t now)
{
    return world.sys_note[0] && (uint32_t)(now - world.sys_note_ms) < SYS_NOTE_MS;
}

static void update_shipyard(uint32_t now)
{
    static shipyard_t drawn;
    shipyard_t looks;
    uint8_t buf[PROTO_ENC_MAX];
    sy_action_t a = shipyard_update(now);

    if (a == SY_QUIT) {
        if (shipyard.refit) {        /* back to the station's Refit tab */
            shipyard.refit = false;
            go_panel(PANEL_STATION);
            return;
        }
        leave_session();
        return;
    }
    if (a == SY_CHECK || a == SY_COMMISSION) {
        world.have_result = world.have_result && a == SY_CHECK;
        send_frame(proto_enc_design(buf, a == SY_COMMISSION ? 1 : 0,
                                    &shipyard.design), buf);
    } else if (a == SY_SLOT_ADD) {     /* answered with SYSTEMS: its text says how it went */
        send_systems(SYS_OP_HARDPOINT, shipyard.pick, 0, 0);
    } else if (a == SY_SLOT_STOP) {
        send_systems(SYS_OP_STOP_SLOT, 0, 0, 0);
    } else if (shipyard.refit && !shipyard_base() && (uint32_t)(now - sys_polled) >= SYS_POLL_MS) {
        poll_systems(SYS_OP_QUERY, 0, 0);      /* the slot being added, kits, room */
    }
    if (!session_tick(now, 0, false, false))
        return;
    if (shipyard.launching && world.have_result && world.result.mode == 1) {
        shipyard.launching = world.result.ok && !shipyard.refit;  /* LAUNCHED next */
        if (world.result.ok && shipyard_base()) {
            shipyard.refit = false; /* (the panel says how it went; the ship's catalog comes too) */
            go_panel(PANEL_STATION);
            return;
        }
        if (world.result.ok) {      /* the server saved it: refits start here */
            world.saved = shipyard.design;
            world.has_saved = true;
            if (shipyard.refit) {
                shipyard.refit = false;
                go_play();
                return;
            }
        }                           /* refused: show why, keep editing */
    }
    if (shipyard.refit) {
        if (!(world.st.flags & STF_DOCKED) && world.have_status) {
            shipyard.refit = false; /* destroyed underneath */
            go_play();
            return;
        }
    } else if (world.launched) {
        state = ST_PLAY;
        last_ctl = 0xFFFF;
        map.zoom = MAP_ZOOM_DEFAULT;
        return;
    }
    looks = shipyard;
    looks.dirty = false;             /* (not on the screen) */
    looks.dirty_ms = 0;
    if (memcmp(&looks, &drawn, sizeof drawn)) {
        drawn = looks;
        screen_dirty = true;
    }
    if (!screen_due((uint32_t)(note_up(now) | world.have_result << 1 | world.have_systems << 2 |
                               (shipyard.launching && (now & 256)) << 3)))
        return;
    render_shipyard(now);
}

/* Levels set here that no POWER has confirmed yet: one sent before the server
 * heard of them must not put the old level back. */
#define POWER_LOST_MS 1500u
static uint8_t power_want[NSYSTEMS]; /* level + 1, 0: none */
static uint32_t power_want_ms;

static void power_keep(void)
{
    uint8_t i;
    if ((uint32_t)(now_ms() - power_want_ms) >= POWER_LOST_MS)
        memset(power_want, 0, sizeof power_want);
    for (i = 0; i < world.power.n; i++) {
        wire_system_t *s = &world.power.sys[i];
        if (s->system >= NSYSTEMS || !power_want[s->system])
            continue;
        if (s->level + 1 == power_want[s->system])
            power_want[s->system] = 0;
        else
            s->level = (uint8_t)(power_want[s->system] - 1);
    }
}

static void send_power(uint8_t system, uint8_t level)
{
    uint8_t buf[PROTO_ENC_MAX], i;
    send_frame(proto_enc_power_set(buf, system, level), buf);
    /* show it right away; the next POWER confirms */
    for (i = 0; i < world.power.n; i++)
        if (world.power.sys[i].system == system)
            world.power.sys[i].level = level;
    if (system < NSYSTEMS)
        power_want[system] = (uint8_t)(level + 1);
    power_want_ms = now_ms();
    screen_dirty = true;
}

static uint8_t power_level(uint8_t system)
{
    uint8_t i;
    for (i = 0; i < world.power.n; i++)
        if (world.power.sys[i].system == system)
            return world.power.sys[i].level;
    return LEVEL_MAX;
}

static void send_course(uint8_t sx, uint8_t sy, uint8_t body)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_course(buf, sx, sy, body), buf);
    game_set_course(sx, sy, body);
}

/* [alpha] on the chart and the galaxy map, with a QI Drive aboard: be there.
 * The course goes first, for that is where the drive takes the ship (and
 * where it flies if the server refuses the jump). */
static bool jump_pressed(void)
{
    return input_pressed(2, kb_Alpha) && game_fitted(PART_QI_DRIVE);
}

static void send_scan(void)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_scan(buf), buf);
}

static void go_play(void)
{
    state = ST_PLAY;
    world.panel_new = false;         /* (a PANEL [y=] asks for comes after this) */
    if (world.have_view)
        world.view_ack_due = true; /* resume full-rate VIEWs at once */
}

/* [enter] on the station's Refit tab: the shipyard, rebuilding the ship
 * where it is docked. */
static void go_refit(void)
{
    state = ST_SHIPYARD;
    shipyard_enter();
    shipyard.refit = true;
    world.have_result = false;
    world.have_systems = false;
    world.sys_note[0] = '\0';
    if (!shipyard_base())
        send_systems(SYS_OP_QUERY, 0, 0, 0);
}

/* [y=]: docked, the station's tabs; in flight, ask the server to dock at a
 * station or orbit a planet in range, or leave orbit (with nothing in
 * range it answers with a PANEL to show: founding a station). */
static void press_yequ(void)
{
    if (!(world.st.flags & STF_DOCKED)) {
        send_action(ACT_DOCK_ORBIT);
        return;
    }
    go_panel(PANEL_STATION);
}

/* [math]: scan the locked ship. The server rolls, and says how it went; once
 * the ship is read it answers with a PANEL to show instead. */
static void press_math(void)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_ui_ack(buf, UI_CLASS_SENSORS, UI_SUB_SCAN, 0, 0, PK_OPEN, NULL), buf);
}

static void go_map(void)
{
    state = ST_MAP;
    map.gx = world.sx;
    map.gy = world.sy;
    if (map.sel >= world.nbodies)
        map.sel = 0;
    send_scan();
}

/* Flight controls held over from another screen (an arrow that picked a
 * contact on the tactical map, [2nd] from a scan) must not act: each stays
 * masked until it is released. A steering key would otherwise turn the
 * ship off the target just engaged. Set on entering flight: see update_play. */
static uint16_t ctl_masked;

static void update_play(uint32_t now)
{
    world.chat_open = false;         /* (left by another way: a popup, a new ship) */
    world.hist_open = false;
    if (input_pressed(6, kb_Clear)) {
        leave_session();
        return;
    }
    if (input_pressed(1, kb_Graph)) {
        go_map();
        return;
    }
    if (input_pressed(1, kb_Trace)) {
        state = ST_POWER;
        return;
    }
    if (input_pressed(1, kb_Yequ)) {
        press_yequ();
        if (state == ST_PANEL)
            return;
    }
    if (world.panel_new) {
        go_panel(PANEL_NONE);        /* the server's answer to [y=] in space */
        return;
    }
    if (input_pressed(2, kb_Math))
        press_math();
    if (input_pressed(1, kb_Mode))
        send_action(ACT_NEXT_WEAPON);
    if (input_pressed(3, kb_GraphVar))   /* engage the next contact, or let go */
        send_action(ACT_ENGAGE);
    if (input_pressed(3, kb_Apps))       /* one target, or several */
        send_action(ACT_MULTI_TARGET);
    if (input_pressed(4, kb_LParen))     /* shields: all sides alike, or facing the targets */
        send_action(ACT_SHIELDS_EQUAL);
    if (input_pressed(5, kb_RParen))
        send_action(ACT_SHIELDS_FACE);
    if (input_pressed(4, kb_DecPnt))     /* lasers against incoming rounds */
        send_action(ACT_POINT_DEFENSE);
    if (input_pressed(2, kb_Recip))      /* x^-1: quick-toggle cloak */
        send_action(ACT_CLOAK);
    if (input_pressed(3, kb_1))          /* combat modes (kept; used while engaged) */
        send_action(ACT_MODE_ATK_Z80);
    if (input_pressed(4, kb_2))
        send_action(ACT_MODE_ATK_EZ80);
    if (input_pressed(5, kb_3))
        send_action(ACT_MODE_DEFENSE);
    if (input_pressed(2, kb_Alpha))
        send_action(ACT_FIRE_AT_WILL);
    if (input_pressed(2, kb_Sto))    /* answers "Battle over: press [sto]..." */
        send_action(ACT_FILM_BATTLE);
    if (input_pressed(1, kb_Zoom))
        send_action(ACT_CAMERA);
    if (input_pressed(6, kb_Mul))
        send_action(ACT_WARP);
    if (input_pressed(1, kb_Window)) {
        go_systems();                /* (it comes back here during a fight) */
        return;
    }
    if (input_pressed(2, kb_Ln)) {   /* the chat window; flight goes on behind it */
        state = ST_CHAT;
        world.chat_open = true;
        world.chat_note = NULL;
        world.chat_mode = TEXT_UPPER;
        return;
    }
    if (input_pressed(2, kb_Log)) {  /* the console: past chat, alerts, messages */
        state = ST_CONSOLE;
        world.hist_open = true;
        world.hist_at = 0;
        return;
    }
    if (input_pressed(6, kb_Div))
        send_action(ACT_ALL_STOP);
    if (input_repeat(6, kb_Add))
        send_action(ACT_SPEED_UP);
    else if (input_repeat(6, kb_Sub))
        send_action(ACT_SPEED_DOWN);
    {
        uint16_t ctl = input_controls();
        ctl_masked &= ctl;           /* released keys are live again */
        ctl &= (uint16_t)~ctl_masked;
        PROBE_T0();
        if (!session_tick(now, ctl, true, true))
            return;
        PROBE_LAP(PR_NET);
    }
    game_predict(now);
    game_age_effects();
    render_play(now);
}

/* ---- chat: [ln] in flight ---------------------------------------------
 * A line typed over the HUD while the flight view goes on above it (the
 * ship keeps its course and speed; steering keys type instead). [enter]
 * sends it and closes the window, [clear] empties it or closes it (an
 * unsent line is kept for next time), [alpha] cycles ABC / abc / 123. */
static void chat_note(const char *text, uint32_t now)
{
    world.chat_note = text;
    world.chat_note_ms = now ? now : 1;
}

static void update_chat(uint32_t now)
{
    char c;
    uint8_t *len = &world.chat_len;

    if (input_pressed(6, kb_Clear)) {
        if (*len) {
            *len = 0;
            world.chat_text[0] = '\0';
        } else {
            world.chat_open = false;
            go_play();
            return;
        }
    } else if (input_pressed(2, kb_Alpha)) {
        world.chat_mode = world.chat_mode == TEXT_UPPER ? TEXT_LOWER
                        : world.chat_mode == TEXT_LOWER ? TEXT_SYMBOLS : TEXT_UPPER;
    } else if (input_repeat(1, kb_Del)) {
        if (*len)
            world.chat_text[--*len] = '\0';
    } else if (input_pressed(6, kb_Enter)) {
        uint8_t buf[PROTO_ENC_MAX];
        while (*len && world.chat_text[*len - 1] == ' ')
            world.chat_text[--*len] = '\0';     /* the server trims them anyway */
        if (!*len) {
            world.chat_open = false;
            go_play();
            return;
        }
        if (send_frame(proto_enc_chat(buf, world.chat_text), buf)) {
            *len = 0;
            world.chat_text[0] = '\0';
            world.chat_open = false;             /* the echo shows in the log */
            go_play();
            return;
        }
        chat_note("Network busy - press [enter] again", now);
    } else if ((c = input_typed_char(world.chat_mode)) != 0) {
        if (*len >= CHAT_MAX)
            chat_note("That's the most a line can hold", now);
        else if (proto_char_ok(c) && (c != ' ' || *len)) {
            world.chat_text[(*len)++] = c;
            world.chat_text[*len] = '\0';
        }
    }
    if (!session_tick(now, 0, true, true))
        return;
    game_predict(now);
    game_age_effects();
    render_play(now);
}

/* ---- console: [log] in flight -------------------------------------------
 * The past messages over the flight view, which goes on as under the chat
 * window. Up/down scroll a line, left/right a page. */
static void update_console(uint32_t now)
{
    if (input_pressed(6, kb_Clear) || input_pressed(2, kb_Log)) {
        world.hist_open = false;
        go_play();
        return;
    }
    if (input_repeat(7, kb_Up))
        game_hist_scroll(1);
    else if (input_repeat(7, kb_Down))
        game_hist_scroll(-1);
    else if (input_repeat(7, kb_Left))
        game_hist_scroll(HIST_SHOWN - 1);
    else if (input_repeat(7, kb_Right))
        game_hist_scroll(-(HIST_SHOWN - 1));
    if (!session_tick(now, 0, true, true))
        return;
    game_predict(now);
    game_age_effects();
    render_play(now);
}

static void send_target(uint16_t id, uint8_t flags)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_target(buf, id, flags), buf);
}

static uint16_t contact_id(uint8_t i)
{
    const uint8_t *c = &world.contacts[i * CONTACT_BYTES];
    return (uint16_t)(c[0] | (c[1] << 8));
}

/* Tactical: ALPHA cloaks (or shows) the ship; pick another: ENTER locks it and intercepts,
 * [X,T,theta,n] locks it and engages it (follows it in the combat mode;
 * the server refuses with sensors <= 50 %). */
static void update_map_tactical(void)
{
    static uint8_t idx[MAX_CONTACTS];
    uint8_t n = map_ships(idx), at = 0, i;
    bool follow;

    if (input_pressed(2, kb_Alpha))
        send_action(ACT_CLOAK);
    for (i = 0; i < n; i++)
        if (contact_id(idx[i]) == map.ship)
            at = i;
    if (n && input_repeat(7, kb_Up) && at > 0)
        at--;
    if (n && input_repeat(7, kb_Down) && at + 1 < n)
        at++;
    map.ship = n ? contact_id(idx[at]) : 0;
    if (!map.ship)
        return;
    follow = input_pressed(3, kb_GraphVar);
    if (follow || input_pressed(6, kb_Enter)) {
        send_target(map.ship, follow ? TARGET_FOLLOW : TARGET_INTERCEPT);
        world.course_set = false;    /* a ship, not a body: the footer says so */
        go_play();
    }
}

/* The chart's pages, [left] / [right]: Sector | Tactical | Missions | PDA. */
static void map_page(bool tactical)
{
    static uint8_t other_zoom = MAP_ZOOM_DEFAULT;   /* the other mode's zoom */
    uint8_t z = map.zoom;
    if (map.tactical == tactical)
        return;
    map.tactical = tactical;
    map.zoom = other_zoom;
    other_zoom = z;
    if (tactical) {                  /* fit the farthest ship on the chart */
        static uint8_t idx[MAX_CONTACTS];
        uint8_t n = map_ships(idx);
        uint32_t far = 30000UL;
        while (n--) {
            uint32_t r = proto_u32(&world.contacts[idx[n] * CONTACT_BYTES + 6]);
            if (r > far)
                far = r;
        }
        map.zoom = map_fit_zoom(far);
    }
}

static void update_map_chart(void)
{
    bool left = input_pressed(7, kb_Left);
    if (left || input_pressed(7, kb_Right)) {
        if (left == map.tactical) {
            map_page(!left);
        } else {
            go_panel(left ? PANEL_PDA : (game_fitted(PART_QTEL) ? PANEL_TRANSPORT : PANEL_MISSIONS));
            return;
        }
    }
    if (input_repeat(6, kb_Add) && map.zoom > 0)
        map.zoom--;
    if (input_repeat(6, kb_Sub) && map.zoom + 1 < MAP_ZOOMS)
        map.zoom++;
    if (map.tactical) {
        update_map_tactical();
        return;
    }
    if (input_repeat(7, kb_Up) && map.sel > 0)
        map.sel--;
    if (input_repeat(7, kb_Down) && map.sel + 1 < world.nbodies)
        map.sel++;
    if (map.sel < world.nbodies) {
        bool jump = jump_pressed();
        if (jump || input_pressed(6, kb_Enter)) {
            send_course(world.sx, world.sy, map.sel);
            if (jump)
                send_action(ACT_INTERPOSE);
            go_play();
        }
    }
}

static void update_map_galaxy(void)
{
    if (input_repeat(7, kb_Left) && map.gx > 0) map.gx--;
    if (input_repeat(7, kb_Right) && map.gx < GALAXY_SIZE - 1) map.gx++;
    if (input_repeat(7, kb_Up) && map.gy < GALAXY_SIZE - 1) map.gy++;   /* +y is up */
    if (input_repeat(7, kb_Down) && map.gy > 0) map.gy--;
    bool jump = jump_pressed();
    if (jump || input_pressed(6, kb_Enter)) {
        send_course(map.gx, map.gy, COURSE_CENTRE);
        if (jump)
            send_action(ACT_INTERPOSE);
        go_play();
    }
}

static void update_map(uint32_t now)
{
    if (input_pressed(6, kb_Clear) || input_pressed(1, kb_Graph)) {
        go_play();
        return;
    }
    if (input_pressed(1, kb_Trace)) {
        state = ST_POWER;
        return;
    }
    if (input_pressed(1, kb_Mode)) {
        map.mode ^= 1;
        map.gx = world.sx;
        map.gy = world.sy;
    }
    if (world.panel_new && world.ui.class_ == UI_CLASS_SENSORS) {
        go_panel(PANEL_NONE);        /* the ship [math] has read */
        return;
    }
    if (map.mode == MAP_CHART && map.tactical && input_pressed(2, kb_Math))
        press_math();
    if (input_pressed(1, kb_2nd))
        send_scan();
    if (input_pressed(1, kb_Del))
        send_action(ACT_CANCEL_COURSE);
    if (map.mode == MAP_CHART)
        update_map_chart();
    else
        update_map_galaxy();
    if (state != ST_MAP)
        return;
    /* the ship keeps flying (no keys held) while the map is up */
    if (!session_tick(now, 0, true, false))
        return;
    game_age_effects();
    render_map(&map, now);
}

/* ---- PANEL: the screens the server lays out ----------------------------
 * [y=] docked: the station's tabs (Buy / Sell / Vault / Refit, or a
 * player station's Vault / Refit / Base Inv / Base Build); Systems [left]/[right]: the
 * hold. [left]/[right] tabs, up/down rows, +/- amounts, [enter] does it
 * (or, on a text row, types a line), [del] empties / removes, [stat] opens
 * the page behind a row (a station's module) and goes back from it. */
static uint8_t panel_class, panel_sub, panel_sel, panel_len, panel_mode;
static bool panel_typing;
static char panel_text[UI_TEXT_MAX + 1];
/* Drawing a panel takes most of a pass, and keys wait for it: it is drawn only
 * when something on it changed, and after a key not before the server's answer
 * is here (or ANSWER_MS are over), so once for both. */
static bool panel_dirty, panel_asked;
static uint32_t panel_asked_ms;
/* The cursor is this side's: it moves at once, however far away the server is.
 * An answer still under way when it moved on says where it was, so a UI places
 * the cursor only when nothing more is to come. One SELECT is out at a time;
 * where the cursor has got to by its answer goes in the next. */
#define PANEL_LOST_MS 1500u          /* no answer by then: none will come */
static uint8_t panel_waits;          /* answers to come */
static bool panel_moved;             /* the server has not been told of the cursor's row */
/* The server also sends a list that changed by itself. That is no answer: it
 * may have left before the key got there. The answer to a key that stays on
 * its row names that row; ROW_ANY when one that may move the cursor is out. */
#define ROW_ANY 0xFFu
static uint8_t panel_row_due;

static void send_panel(uint8_t key, uint8_t tab, const char *text)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_ui_ack(buf, panel_class, panel_sub, tab, panel_sel, key, text), buf);
    if ((key != PK_SELECT && key != PK_ADD && key != PK_SUB) ||
        (panel_waits && panel_row_due != panel_sel))
        panel_row_due = ROW_ANY;
    else
        panel_row_due = panel_sel;
    panel_asked = key != PK_SELECT;
    panel_asked_ms = now_ms();
    panel_moved = false;             /* (every key says the row) */
    if (key != PK_CLOSE)
        panel_waits++;
}

static void panel_select(void)
{
    if (panel_waits)
        panel_moved = true;
    else
        send_panel(PK_SELECT, world.ui.tab, NULL);
}

/* id: open it (PANEL_NONE: show the one that just came from the server) */
static void go_panel(uint8_t id)
{
    /* old PANEL_* id -> (class, sub) for the outgoing UI_ACK */
    static const uint8_t id_cls[] = {0, UI_CLASS_DOCK, UI_CLASS_CARGO,
                                     UI_CLASS_DOCK, UI_CLASS_CARGO, UI_CLASS_SENSORS,
                                     UI_CLASS_CARGO, UI_CLASS_TRANSPORT};
    static const uint8_t id_sub[] = {0, UI_SUB_STATION, UI_SUB_HOLD,
                                     UI_SUB_SPACE, UI_SUB_MISSIONS, UI_SUB_SCAN,
                                     UI_SUB_PDA, 0};
    state = ST_PANEL;
    panel_typing = false;
    panel_dirty = true;
    panel_asked = false;
    panel_waits = 0;
    panel_moved = false;
    if (id == PANEL_NONE) {
        panel_class = world.ui.class_;
        panel_sub   = world.ui.sub;
        return;                      /* world.panel_new: picked up below */
    }
    panel_class = id < sizeof id_cls ? id_cls[id] : 0;
    panel_sub   = id < sizeof id_sub ? id_sub[id] : 0;
    panel_sel = 0;
    world.have_panel = false;
    world.panel_new = false;         /* (one from before: [enter] pressed twice) */
    send_panel(PK_OPEN, 0, NULL);
}

static const panel_row_t *panel_row(uint8_t i)
{
    const msg_ui_t *pn = &world.ui;
    return i >= pn->first && i < pn->first + pn->nrows ? &pn->rows[i - pn->first] : NULL;
}

/* What came from the server since the last look. False: it opened the shipyard. */
static bool panel_take(void)
{
    if (panel_waits && (uint32_t)(now_ms() - panel_asked_ms) >= PANEL_LOST_MS)
        panel_waits = 0;
    if (world.panel_new) {
        const panel_row_t *due = panel_row(panel_row_due);
        /* (a heading, or past the end: the server takes the nearest row) */
        bool answer = panel_row_due == ROW_ANY || world.ui.sel == panel_row_due ||
                      panel_row_due >= world.ui.total || (due && (due->flags & PROW_HEAD));
        if (panel_waits && answer)
            panel_waits = panel_waits > world.panel_new ? (uint8_t)(panel_waits - world.panel_new) : 0;
        world.panel_new = 0;
        if (!panel_waits && !panel_moved)
            panel_sel = world.ui.sel;
        panel_dirty = true;
        panel_asked = false;
        if (world.ui.flags & UI_F_REFIT) {
            go_refit();
            return false;
        }
    }
    if (panel_moved && !panel_waits)
        send_panel(PK_SELECT, world.ui.tab, NULL);
    return true;
}

static void update_panel(uint32_t now)
{
    static uint8_t drawn_sel, drawn_len;
    static bool drawn_typing, drawn_blink;
    const msg_ui_t *pn = &world.ui;
    bool blink;
    if (!panel_take())
        return;
    if (panel_typing) {              /* a line for a text row (a name, a callsign) */
        char c;
        if (input_pressed(6, kb_Clear)) {
            panel_typing = false;
        } else if (input_pressed(2, kb_Alpha)) {
            panel_mode = panel_mode == TEXT_UPPER ? TEXT_LOWER
                       : panel_mode == TEXT_LOWER ? TEXT_SYMBOLS : TEXT_UPPER;
        } else if (input_repeat(1, kb_Del)) {
            if (panel_len)
                panel_text[--panel_len] = '\0';
        } else if (input_pressed(6, kb_Enter)) {
            panel_typing = false;
            if (panel_len)
                send_panel(PK_TEXT, pn->tab, panel_text);
        } else if ((c = input_typed_char(panel_mode)) != 0 && panel_len < UI_TEXT_MAX
                   && proto_char_ok(c) && (c != ' ' || panel_len)) {
            panel_text[panel_len++] = c;
            panel_text[panel_len] = '\0';
        }
    } else if (panel_class == UI_CLASS_TRANSPORT &&
               (input_pressed(7, kb_Left) || input_pressed(7, kb_Right))) {
        bool left = input_pressed(7, kb_Left);
        send_panel(PK_CLOSE, 0, NULL);
        if (left) {
            map_page(true);              /* left → Tactical */
            state = ST_MAP;
        } else {
            go_panel(PANEL_MISSIONS);    /* right → Missions */
        }
        return;
    } else if (panel_class == UI_CLASS_CARGO && panel_sub != UI_SUB_HOLD &&
               (input_pressed(7, kb_Left) || input_pressed(7, kb_Right))) {
        bool left = input_pressed(7, kb_Left);
        send_panel(PK_CLOSE, 0, NULL);   /* (before the list has come, too) */
        if (left == (panel_sub == UI_SUB_PDA)) {     /* Missions <-> PDA */
            go_panel(left ? PANEL_MISSIONS : PANEL_PDA);
            return;
        }
        /* Missions going left: Transport (if QTEL fitted) or Tactical */
        if (left && panel_sub == UI_SUB_MISSIONS && game_fitted(PART_QTEL)) {
            go_panel(PANEL_TRANSPORT);
            return;
        }
        map_page(left);                  /* Missions -> Tactical, PDA -> Sector */
        state = ST_MAP;
        return;
    } else if (world.have_panel &&
               ((panel_class == UI_CLASS_DOCK && panel_sub != UI_SUB_SPACE &&
                 input_pressed(4, kb_Stat)) ||
                (((panel_class == UI_CLASS_DOCK && panel_sub != UI_SUB_SPACE) ||
                  panel_class == UI_CLASS_TRANSPORT) &&
                 (pn->flags & UI_F_BACK) && input_pressed(6, kb_Clear)))) {
        send_panel(PK_STAT, pn->tab, NULL);
    } else if (input_pressed(6, kb_Clear) ||
               (panel_class == UI_CLASS_SENSORS && input_pressed(2, kb_Math)) ||
               (panel_class == UI_CLASS_TRANSPORT && input_pressed(1, kb_Graph)) ||
               input_pressed(1, panel_class != UI_CLASS_CARGO && panel_class != UI_CLASS_TRANSPORT ? kb_Yequ
                                : panel_sub != UI_SUB_HOLD ? kb_Graph : kb_Window)) {
        /* (the key that opened it closes it: [window] the hold, [graph] the missions and the PDA) */
        send_panel(PK_CLOSE, 0, NULL);
        if (panel_class == UI_CLASS_CARGO && panel_sub == UI_SUB_HOLD &&
            !input_pressed(1, kb_Window))
            go_systems();            /* [clear]: one step back */
        else
            go_play();
        return;
    } else if (world.have_panel) {
        const panel_row_t *r;
        uint8_t i = panel_sel;
        if (input_pressed(7, kb_Left) || input_pressed(7, kb_Right)) {
            if (pn->ntabs > 0) {
                uint8_t t = pn->tab;
                if (input_pressed(7, kb_Left))
                    t = t ? (uint8_t)(t - 1) : (uint8_t)(pn->ntabs - 1);
                else
                    t = t + 1 < pn->ntabs ? (uint8_t)(t + 1) : 0;
                if (panel_class == UI_CLASS_CARGO && panel_sub == UI_SUB_HOLD && t == 0) {
                    send_panel(PK_CLOSE, 0, NULL);
                    go_systems();
                    return;
                }
                if (t != pn->tab) {
                    panel_sel = 0;
                    /* Update the tab and clear rows immediately so the tab
                     * header reflects the change at once, even on a slow link.
                     * The server's answer will fill in the real content. */
                    world.ui.tab = t;
                    world.ui.nrows = 0;
                    world.ui.total = 0;
                    world.ui.first = 0;
                    world.ui.detail[0] = '\0';
                    world.ui.note[0] = '\0';
                    panel_dirty = true;
                    send_panel(PK_TAB, t, NULL);
                }
            }
        }
        if (input_repeat(7, kb_Up) || input_repeat(7, kb_Down)) {
            bool down = input_repeat(7, kb_Down);
            while (down ? i + 1 < pn->total : i > 0) {
                i = down ? (uint8_t)(i + 1) : (uint8_t)(i - 1);
                r = panel_row(i);
                if (!r || !(r->flags & PROW_HEAD))
                    break;
            }
            r = panel_row(i);
            if (i != panel_sel && !(r && (r->flags & PROW_HEAD))) {
                panel_sel = i;
                panel_select();
            }
        }
        r = panel_row(panel_sel);
        if (input_repeat(6, kb_Add))
            send_panel(PK_ADD, pn->tab, NULL);
        else if (input_repeat(6, kb_Sub))
            send_panel(PK_SUB, pn->tab, NULL);
        else if (input_pressed(6, kb_Enter)) {
            if (r && (r->flags & PROW_TEXT)) {
                panel_typing = true;
                panel_len = 0;
                panel_text[0] = '\0';
                panel_mode = TEXT_UPPER;
            } else {
                send_panel(PK_ENTER, pn->tab, NULL);
            }
        } else if (input_pressed(1, kb_Del))
            send_panel(PK_DEL, pn->tab, NULL);
        else if (input_pressed(1, kb_2nd))
            send_panel(PK_SECOND, pn->tab, NULL);
        else if (input_pressed(2, kb_Alpha) && panel_class == UI_CLASS_TRANSPORT)
            send_panel(PK_ALPHA, pn->tab, NULL);
    }
    if (!session_tick(now, 0, true, false))
        return;
    if (panel_class == UI_CLASS_DOCK && panel_sub != UI_SUB_SPACE &&
        !(world.st.flags & STF_DOCKED) && world.have_status) {
        go_play();                   /* undocked (or destroyed) underneath */
        return;
    }
    game_age_effects();
    if (!panel_take())
        return;
    if (panel_asked && (uint32_t)(now_ms() - panel_asked_ms) < ANSWER_MS)
        return;                      /* (keys are still read meanwhile) */
    panel_asked = false;
    if (world.have_panel && panel_waits && panel_sel < pn->total && !panel_row(panel_sel))
        return;                      /* scrolled past the rows that are here: more are coming */
    blink = panel_typing && (now & 512);     /* the cursor */
    if (!panel_dirty && panel_sel == drawn_sel && panel_typing == drawn_typing &&
        panel_len == drawn_len && blink == drawn_blink)
        return;
    panel_dirty = false;
    drawn_sel = panel_sel;
    drawn_typing = panel_typing;
    drawn_len = panel_len;
    drawn_blink = blink;
    render_panel(panel_sel, panel_typing ? panel_text : NULL, now);
}

/* ---- [window] systems: the ship's workshop ------------------------------ */

static uint8_t sys_sel, sys_alloy;

static void send_systems(uint8_t op, uint8_t section, uint8_t slot, uint8_t alloy)
{
    uint8_t buf[PROTO_ENC_MAX];
    send_frame(proto_enc_systems_op(buf, op, section, slot, alloy), buf);
    sys_polled = now_ms();
    screen_asked = true;
    screen_asked_ms = sys_polled;
}

/* Asked again in the background: nothing on the screen waits for it. */
static void poll_systems(uint8_t op, uint8_t section, uint8_t slot)
{
    bool asked = screen_asked;
    uint32_t ms = screen_asked_ms;
    send_systems(op, section, slot, 0);
    screen_asked = asked;
    screen_asked_ms = ms;
}

static void go_systems(void)
{
    state = ST_SYSTEMS;
    world.have_systems = false;
    world.sys_note[0] = '\0';
    send_systems(SYS_OP_QUERY, 0, 0, 0);
}

static void go_part(uint8_t section, uint8_t slot);

/* Up/down pick a row (the hull, then each part); +/- the alloy to rebuild
 * it in; ENTER repairs, 2nd rebuilds, DEL stops the current job, STAT
 * opens the part's stats (hardpoints are fitted from the shipyard);
 * left/right: the Cargo tab. Jobs queue on the server and run in the
 * background. */
static void update_systems(uint32_t now)
{
    const msg_systems_t *sy = &world.systems;
    if (input_pressed(6, kb_Clear)) {
        go_play();
        return;
    }
    if (input_pressed(1, kb_Window)) {
        go_play();
        return;
    }
    if (input_pressed(7, kb_Left) || input_pressed(7, kb_Right)) {
        go_panel(PANEL_CARGO);       /* Systems | Cargo */
        return;
    }
    if (world.have_systems) {
        uint8_t n = (uint8_t)(sy->count + 1), sec = SYS_HULL, slot = 0, cur = sy->hull_alloy;
        if (sys_sel >= n)
            sys_sel = (uint8_t)(n - 1);
        if (input_repeat(7, kb_Up) && sys_sel > 0) {
            sys_sel--;
            sys_alloy = 0;
        }
        if (input_repeat(7, kb_Down) && sys_sel + 1 < n) {
            sys_sel++;
            sys_alloy = 0;
        }
        if (sys_sel) {
            const systems_row_t *x = &sy->rows[sys_sel - 1];
            sec = x->section;
            slot = x->slot;
            cur = x->alloy;
        }
        if (input_pressed(6, kb_Sub) && sys_alloy > 0)
            sys_alloy--;
        if (input_pressed(6, kb_Add) && sys_alloy + 1 < ALLOY_COUNT)
            sys_alloy++;
        if (sys_alloy <= cur)        /* only a better alloy */
            sys_alloy = cur + 1 < ALLOY_COUNT ? (uint8_t)(cur + 1) : cur;
        if (input_pressed(6, kb_Enter)) {
            if (sy->flags & SYS_F_FIGHT)
                game_log(CHAN_SYSTEM, "Cannot repair during combat.");
            else
                send_systems(SYS_OP_REPAIR, sec, slot, 0);
        } else if (input_pressed(1, kb_2nd) && sys_alloy > cur) {
            if (sy->flags & SYS_F_FIGHT)
                game_log(CHAN_SYSTEM, "Cannot rebuild during combat.");
            else
                send_systems(SYS_OP_BUILD, sec, slot, sys_alloy);
        } else if (input_pressed(1, kb_Del) && sy->job)
            send_systems(SYS_OP_STOP, 0, 0, 0);
        else if (input_pressed(4, kb_Stat) && sec != SYS_HULL) {
            go_part(sec, slot);
            return;
        } else if (input_pressed(1, kb_Mode) && sys_sel) {
            bool offline = (sy->rows[sys_sel - 1].plates & 0x80) != 0;
            send_systems(SYS_OP_POWER, sec, slot, offline ? 1 : 0);
        }
    }
    if ((uint32_t)(now - sys_polled) >= SYS_POLL_MS)
        poll_systems(SYS_OP_QUERY, 0, 0);
    if (!session_tick(now, 0, true, false))
        return;
    game_age_effects();
    if (!screen_due(sys_sel | (uint32_t)sys_alloy << 8 | (uint32_t)note_up(now) << 16 |
                    (uint32_t)world.have_systems << 17))
        return;
    render_systems(sys_sel, sys_alloy, now);
}

/* ---- [stat] on Systems: a part's stats, upgrades and rounds -------- */

#define PART_POLL_MS 2000u

static uint8_t part_sec, part_slot, part_sel;

static void go_part(uint8_t section, uint8_t slot)
{
    state = ST_PART;
    part_sec = section;
    part_slot = slot;
    part_sel = 0;
    world.have_part = false;
    send_systems(SYS_OP_PART, section, slot, 0);
}

/* Up/down pick an upgrade or a round; ENTER orders the upgrade (docked) or
 * loads the round; STAT or CLEAR goes back to Systems. */
static void update_part(uint32_t now)
{
    const msg_part_t *pt = &world.part;
    if (input_pressed(6, kb_Clear) || input_pressed(4, kb_Stat)) {
        go_systems();
        return;
    }
    if (world.have_part && pt->part) {
        uint8_t n = (uint8_t)(pt->nups + pt->nmuns);
        if (part_sel >= n)
            part_sel = n ? (uint8_t)(n - 1) : 0;
        if (input_repeat(7, kb_Up) && part_sel > 0)
            part_sel--;
        if (input_repeat(7, kb_Down) && part_sel + 1 < n)
            part_sel++;
        if (input_pressed(6, kb_Enter) && n) {
            if (part_sel < pt->nups) {
                if (!(world.st.flags & STF_DOCKED))
                    game_log(CHAN_SYSTEM, "Upgrades require docking.");
                else
                    send_systems(SYS_OP_UPGRADE, part_sec, part_slot, pt->ups[part_sel].stat);
            } else
                send_systems(SYS_OP_LOAD, part_sec, part_slot,
                             pt->muns[part_sel - pt->nups].item);
        }
    }
    if ((uint32_t)(now - sys_polled) >= PART_POLL_MS)
        poll_systems(SYS_OP_PART, part_sec, part_slot);
    if (!session_tick(now, 0, true, false))
        return;
    if (world.st.flags & STF_DESTROYED) {
        go_play();
        return;
    }
    game_age_effects();
    if (!screen_due(part_sel | (uint32_t)world.have_part << 8))
        return;
    render_part(part_sel, now);
}

static void update_power(uint32_t now)
{
    if (input_pressed(6, kb_Clear) || input_pressed(1, kb_Trace)) {
        go_play();
        return;
    }
    if (input_pressed(1, kb_Graph)) {
        go_map();
        return;
    }
    if (input_repeat(7, kb_Up) && power_sel > 0)
        power_sel--;
    if (input_repeat(7, kb_Down) && power_sel + 1 < NSYSTEMS)
        power_sel++;
    if (power_sel != SYS_LIFE) {
        uint8_t lv = power_level(power_sel);
        if (input_repeat(6, kb_Sub) && lv > 0)
            send_power(power_sel, (uint8_t)(lv - 1));
        if (input_repeat(6, kb_Add) && lv < LEVEL_MAX)
            send_power(power_sel, (uint8_t)(lv + 1));
    }
    if (input_pressed(6, kb_Enter)) {
        uint8_t sys;
        for (sys = 0; sys < SYS_LIFE; sys++)
            if (power_level(sys) != LEVEL_MAX)
                send_power(sys, LEVEL_MAX);
    }
    if (input_pressed(6, kb_Div))
        send_action(ACT_ALL_STOP);
    if (!session_tick(now, 0, true, false))
        return;
    if (world.news & NEWS_POWER)
        power_keep();
    game_age_effects();
    if (!screen_due(power_sel |
                    (uint32_t)(((world.st.flags2 & STF2_BLACKOUT) ||
                                (world.st.flags & STF_BROWNOUT)) && (now & 512)) << 8))
        return;                      /* (the warnings blink) */
    render_power(power_sel, now);
}

/* ---- title / notice --------------------------------------------------- */

static uint8_t title_sel;

static void title_choose(uint8_t sel, uint32_t now)
{
    switch (sel) {
    case 0:
        if (!name_field[0] && save.name[0])
            strcpy(name_field, save.name);
        if (!name_field[0]) {
            char *p;
            memcpy(name_field, "PILOT", 5);
            p = fmt_uint(name_field + 5, (unsigned)(now % 100u), 2);
            *p = '\0';
        }
        go_servers();
        break;
    default:
        state = ST_QUIT;
        break;
    }
}

static void update_title(uint32_t now)
{
    if (input_pressed(6, kb_Clear)) {
        state = ST_QUIT;
        return;
    }
    if (input_repeat(7, kb_Up))
        title_sel = title_sel ? (uint8_t)(title_sel - 1) : 1;
    if (input_repeat(7, kb_Down))
        title_sel = (uint8_t)((title_sel + 1) % 2);
    if (input_pressed(6, kb_Enter)) {
        title_choose(title_sel, now);
        return;
    }
    if (input_pressed(3, kb_1)) { title_choose(0, now); return; }
    if (input_pressed(4, kb_2)) { title_choose(1, now); return; }
    render_title(title_sel, assets_count(), now);
}

static void update_notice(void)
{
    popup_pending = false;
    if (net_stack_running())
        net_pump(); /* keep lwIP serviced while the notice is up */
    if (input_pressed(6, kb_Enter)) {
        go_connect();
        return;
    }
    if (input_pressed(6, kb_Clear)) {
        state = ST_TITLE;
        return;
    }
    render_notice(notice_title, notice_line, notice_line2,
                  "ENTER: reconnect   CLEAR: title");
}

/* A server NOTICE: shown over whatever in-session screen was up; the
 * session keeps running underneath (no flight input). */
static void update_popup(uint32_t now)
{
    if (input_pressed(6, kb_Enter) || input_pressed(6, kb_Clear)) {
        state = popup_back;
        if (state == ST_PLAY && world.have_view)
            world.view_ack_due = true;
        return;
    }
    if (!session_tick(now, 0, popup_back != ST_SHIPYARD, false))
        return;
    render_popup(popup_title, popup_text, now);
}

static bool in_session(app_state_t s)
{
    return s == ST_SHIPYARD || s == ST_PLAY || s == ST_MAP || s == ST_POWER ||
           s == ST_PANEL || s == ST_SYSTEMS || s == ST_PART ||
           s == ST_CHAT || s == ST_CONSOLE;
}

int main(void)
{
    app_state_t last_state = ST_TITLE;

    render_init();
    assets_load();
    save_load();
    input_wait_release();

    while (state != ST_QUIT) {
        uint32_t now = now_ms();
#ifdef EXPANCE_PROBE
        /* diagnostics: once a second, main-loop passes, the slowest pass,
         * bytes received and the TX queue, on the emulator console. Build:
         * make CC_DEBUG=-DDEBUG=1 LD_DEBUG="--defsym DEBUG=1" \
         *      CFLAGS="-Wall -Wextra -Oz -DEXPANCE_PROBE ..." */
        {
            static uint32_t last_report, last_now;
            static unsigned loops, worst;
            unsigned dt = (unsigned)(now - last_now);
            if (last_now && dt > worst) worst = dt;
            last_now = now;
            loops++;
            if ((uint32_t)(now - last_report) >= 1000u) {
                dbg_printf("probe t=%lu st=%u loops=%u worst=%ums rx=%lu txq=%u "
                           "net=%lu view=%lu hud=%lu swap=%lu pump=%lu spr=%lu fill=%lu open=%lu px=%lu views=%lu\n",
                           (unsigned long)now, state, loops, worst,
                           (unsigned long)net_probe_rx(), net_probe_tx(),
                           (unsigned long)probe_ms[PR_NET], (unsigned long)probe_ms[PR_VIEW],
                           (unsigned long)probe_ms[PR_HUD], (unsigned long)probe_ms[PR_SWAP],
                           (unsigned long)probe_ms[PR_PUMP], (unsigned long)probe_ms[PR_SPR],
                           (unsigned long)probe_ms[PR_FILL],
                           (unsigned long)probe_ms[PR_OPEN], (unsigned long)probe_ms[PR_PX],
                           (unsigned long)world.view_frames);
                {
                    static uint32_t last_rx;
                    uint32_t rx = net_probe_rx();
                    char *q = probe_text[0];
                    unsigned svc_ms = (unsigned)(probe_tk[PT_SVC] * 1000u / 32768u);
                    memcpy(q, "fps ", 4);
                    q = fmt_uint(q + 4, loops, 1);
                    memcpy(q, " net ", 5);
                    q = fmt_u32(q + 5, probe_ms[PR_NET]);
                    memcpy(q, " svc ", 5);
                    q = fmt_uint(q + 5, svc_ms, 1);
                    *q++ = '/';
                    q = fmt_uint(q, probe_n[PT_SVC], 1);
                    memcpy(q, " rx ", 4);
                    q = fmt_u32(q + 4, rx - last_rx);
                    *q = '\0';
                    last_rx = rx;
                    q = probe_text[1];
                    memcpy(q, "view ", 5);
                    q = fmt_u32(q + 5, probe_ms[PR_VIEW]);
                    memcpy(q, " spr ", 5);
                    q = fmt_u32(q + 5, probe_ms[PR_SPR]);
                    memcpy(q, " hud ", 5);
                    q = fmt_u32(q + 5, probe_ms[PR_HUD]);
                    memcpy(q, " fill ", 6);
                    q = fmt_u32(q + 6, probe_ms[PR_FILL]);
                    *q = '\0';
                }
                {
                    static const char *const pt_name[PT_N] = {
                        "svc", "state", "read", "tx", "IDLE", "BUSY", "refill",
                        "view", "status", "contacts", "sprite", "power", "other",
                        "sigs", "measure", "diff", "closure", "clear", "ovl", "huddraw" };
                    uint8_t k;
                    (void)pt_name;               /* dbg_printf is empty without DEBUG */
                    dbg_printf("  ticks:");
                    for (k = 0; k < PT_N; k++)
                        dbg_printf(" %s=%lums/%u", pt_name[k],
                                   (unsigned long)(probe_tk[k] * 1000u / 32768u), probe_n[k]);
                    dbg_printf("\n");
                    memset(probe_tk, 0, sizeof probe_tk);
                    memset(probe_n, 0, sizeof probe_n);
                }
                memset(probe_ms, 0, sizeof probe_ms);
                loops = worst = 0;
                last_report = now;
            }
        }
#endif
        input_scan();
        if (state == ST_PLAY && last_state != ST_PLAY)
            ctl_masked = 0xFFFFu;    /* keys held over from another screen */
        if (state == ST_PANEL && last_state != ST_PANEL)
            panel_dirty = true;      /* something else is on the display */
        if (state != last_state)
            screen_dirty = true;
        last_state = state;
        if (popup_pending && in_session(state)) {
            popup_pending = false;
            popup_back = state;
            panel_dirty = screen_dirty = true;
            state = ST_POPUP;
        }
        switch (state) {
        case ST_TITLE:     update_title(now); break;
        case ST_SERVERS:   update_servers(now); break;
        case ST_CONNECT:   update_connect(now); break;
        case ST_HANDSHAKE: update_handshake(now); break;
        case ST_SHIPYARD:  update_shipyard(now); break;
        case ST_PLAY:      update_play(now); break;
        case ST_MAP:       update_map(now); break;
        case ST_POWER:     update_power(now); break;
        case ST_PANEL:     update_panel(now); break;
        case ST_SYSTEMS:   update_systems(now); break;
        case ST_PART:      update_part(now); break;
        case ST_NOTICE:    update_notice(); break;
        case ST_POPUP:     update_popup(now); break;
        case ST_CHAT:      update_chat(now); break;
        case ST_CONSOLE:   update_console(now); break;
        default:           state = ST_QUIT; break;
        }
        net_flush();          /* this pass's INPUT / VIEW_ACK / PING: one packet */
    }

    end_session(true);
    net_stack_stop();
    if (save_dirty)
        save_store(true);   /* archive it: survives a RAM clear (no assets after this) */
    render_end();
    input_wait_release();
    kb_Reset();
    return 0;
}
