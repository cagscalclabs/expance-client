/*
 * Shipyard: pick a starter template or refit slot by slot. Parts cost
 * credits; the server validates the design, prices the refit (added parts
 * at full price, removed parts refunded at 50%) and computes the stats
 * (DESIGN check -> DESIGN_RESULT); the client only edits and shows.
 *
 * Rows: 0 template, 1 hull frame, 2.. one row per slot (sections in wire
 * order fore, aft, port, starboard, dorsal, ventral). ALPHA picks a
 * section to fit a hardpoint kit to (one more slot: SYSTEMS_OP 7, a
 * workshop job on the ship; the server checks the kit, plates and station).
 */
#ifndef EXPANCE_SHIPYARD_H
#define EXPANCE_SHIPYARD_H

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define SY_ROW_TEMPLATE 0
#define SY_ROW_FRAME    1
#define SY_ROW_SLOTS    2
#define SY_MAX_ROWS     (SY_ROW_SLOTS + NSECT * MAX_SLOTS)
#define SY_VISIBLE      14      /* list rows on screen */

typedef enum {
    SY_NONE = 0,
    SY_CHECK,       /* send DESIGN mode 0 with shipyard.design */
    SY_COMMISSION,  /* send DESIGN mode 1 */
    SY_QUIT,
    SY_SLOT_QUERY,  /* the section picker opened: send SYSTEMS_OP 0 (kits, room) */
    SY_SLOT_ADD,    /* send SYSTEMS_OP 7 for shipyard.pick */
} sy_action_t;

typedef struct {
    design_t design;
    uint8_t  tpl;          /* template index last loaded (0xFF = custom) */
    uint8_t  row, top;     /* cursor row and first visible row */
    uint8_t  nrows;
    uint8_t  row_sec[SY_MAX_ROWS];   /* slot rows: section */
    uint8_t  row_slot[SY_MAX_ROWS];  /* slot rows: slot index */
    bool     dirty;        /* design changed since the last check */
    uint32_t dirty_ms;
    bool     launching;    /* commission sent, waiting for the result */
    bool     refit;        /* entered from a station's Supplies screen: the
                              ship is rebuilt where it is docked */
    bool     picking;      /* ALPHA: choosing the section for a new slot */
    uint8_t  pick;         /* that section */
} shipyard_t;

extern shipyard_t shipyard;

/* Start editing: the saved design if there is one, else template 0. */
void shipyard_enter(void);
/* Handle keys for one frame; returns what main should send. */
sy_action_t shipyard_update(uint32_t now);
/* Section of the current row, or 0xFF on the template/frame rows. */
uint8_t shipyard_cur_section(void);

#endif
