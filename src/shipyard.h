/*
 * Shipyard: pick a starter template or refit slot by slot. Parts cost
 * credits; the server validates the design, prices the refit (added parts
 * at full price, removed parts refunded at 50%) and computes the stats
 * (DESIGN check -> DESIGN_RESULT); the client only edits and shows.
 *
 * Rows: 0 template, 1 hull frame, 2.. the slots of one section; +/- turn to
 * the next section (fore, port, top, starboard, bottom, aft). ALPHA picks a
 * section to fit a hardpoint kit to (one more slot: SYSTEMS_OP 7, a
 * workshop job on the ship; the server checks the kit, plates and station),
 * DEL there stops the one under way.
 */
#ifndef EXPANCE_SHIPYARD_H
#define EXPANCE_SHIPYARD_H

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define SY_ROW_TEMPLATE 0
#define SY_ROW_FRAME    1
#define SY_ROW_SLOTS    2

typedef enum {
    SY_NONE = 0,
    SY_CHECK,       /* send DESIGN mode 0 with shipyard.design */
    SY_COMMISSION,  /* send DESIGN mode 1 */
    SY_QUIT,
    SY_SLOT_ADD,    /* send SYSTEMS_OP 7 for shipyard.pick */
    SY_SLOT_STOP,   /* send SYSTEMS_OP 8 */
} sy_action_t;

typedef struct {
    design_t design;
    uint8_t  tpl;          /* template index last loaded (0xFF = custom) */
    uint8_t  sec;          /* the section whose slots are listed */
    uint8_t  row;          /* cursor row */
    bool     dirty;        /* design changed since the last check */
    uint32_t dirty_ms;
    bool     launching;    /* commission sent, waiting for the result */
    bool     refit;        /* entered from a station's Supplies screen: the
                              ship is rebuilt where it is docked */
    bool     picking;      /* ALPHA: choosing the section for a new slot */
    uint8_t  pick;         /* that section */
} shipyard_t;

extern shipyard_t shipyard;

/* A player station's modules are being edited, not the ship (1.38): the
 * server sent its catalog and design, and wants DESIGNs of FRAME_STARBASE. */
bool shipyard_base(void);

/* Start editing: the saved design if there is one, else template 0. */
void shipyard_enter(void);
/* Handle keys for one frame; returns what main should send. */
sy_action_t shipyard_update(uint32_t now);

#endif
