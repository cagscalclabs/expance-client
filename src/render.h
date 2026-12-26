/*
 * ExpanCE rendering (graphx, double-buffered, 8bpp custom palette).
 */
#ifndef EXPANCE_RENDER_H
#define EXPANCE_RENDER_H

#include <stdbool.h>
#include <stdint.h>

#include "save.h"

void render_init(void);
void render_end(void);

/* Title screen; sel = highlighted menu entry (0 connect, 1 quit);
 * nassets = assets loaded from EXPASSET (0 = none). */
void render_title(uint8_t sel, uint8_t nassets, uint32_t t);

/* Art palette entries first..first+count-1 from RGB triples (PALETTE). */
void render_set_palette(uint8_t first, uint8_t count, const uint8_t *rgb);

/* Recent servers ("host:port", most recent first) + "New server";
 * sel == n is "New server". */
void render_servers(const char servers[][SAVE_SERVER_MAX + 1], uint8_t n, uint8_t sel,
                    const char *status, uint32_t t);

/* Server entry. field: 0 host, 1 port, 2 callsign. mode: TEXT_* of the
 * input. */
void render_connect(const char *host, const char *port, const char *name, uint8_t field,
                    uint8_t mode, const char *status, uint32_t t);

/* A server NOTICE: title and body ('\n' breaks lines), ENTER to close. */
void render_popup(const char *title, const char *body, uint32_t t);

/* Progress while starting lwIP / connecting / waiting for WELCOME.
 * step: 0 stack, 1 link/DHCP, 2 DNS/TCP connect, 3 handshake. */
void render_handshake(const char *host, uint16_t port, uint8_t step,
                      const char *detail, uint32_t t);

/* LOGIN: open url on another device and enter code; secs_left counts down. */
void render_login(const char *url, const char *code, const char *name, uint16_t secs_left, uint32_t t);

/* In-flight view: the server's VIEW draw list + HUD from STATUS. */
void render_play(uint32_t now);

/* [graph] screen: sector chart + sensor control, or the galaxy grid. */
#define MAP_CHART        0
#define MAP_GALAXY       1
#define MAP_ZOOMS        9
#define MAP_ZOOM_DEFAULT 6   /* 1000 ls: a whole inner system */
typedef struct {
    uint8_t mode;     /* MAP_CHART / MAP_GALAXY */
    uint8_t zoom;     /* chart scale index, 0 = closest */
    uint8_t sel;      /* selected body (chart) */
    uint8_t gx, gy;   /* galaxy cursor */
    bool    tactical; /* chart sensors: ships (tactical) instead of bodies */
    uint16_t ship;    /* selected ship (tactical), a CONTACTS id; 0 = none */
} map_view_t;
/* Ships in CONTACTS (allies, enemies, neutrals), nearest first: their
 * indices into world.contacts. Returns the count. */
uint8_t map_ships(uint8_t *idx);
/* The closest chart zoom that shows a point range_m away. */
uint8_t map_fit_zoom(uint32_t range_m);
void render_map(const map_view_t *mv, uint32_t now);

/* [trace] screen: generator, capacitor and per-system power levels. */
void render_power(uint8_t sel, uint32_t now);
/* Station supplies (MARKET) with item `sel` highlighted. */
/* PANEL: sel the row picked (absolute); typing: the line being typed for a
 * text row, or NULL */
void render_panel(uint8_t sel, const char *typing, uint32_t now);
/* [window] Systems: row 0 the hull, row i the part systems.rows[i - 1]. */
void render_systems(uint8_t sel, uint8_t alloy, uint32_t now);
/* [stat] on Systems: world.part; sel picks an upgrade (0..nups-1) or a round. */
void render_part(uint8_t sel, uint32_t now);

/* Ship design screen (state in shipyard.h). */
void render_shipyard(uint32_t now);

/* Generic full-screen notice (disconnect, errors). */
void render_notice(const char *title, const char *line1, const char *line2,
                   const char *hint);

#endif
