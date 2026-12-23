#include "shipyard.h"
#include "game.h"
#include "input.h"

#include <string.h>

#define CHECK_DELAY_MS 250u

shipyard_t shipyard;

static void build_rows(void)
{
    uint8_t s, i, n = SY_ROW_SLOTS;
    for (s = 0; s < NSECT; s++) {
        for (i = 0; i < shipyard.design.n[s] && n < SY_MAX_ROWS; i++) {
            shipyard.row_sec[n] = s;
            shipyard.row_slot[n] = i;
            n++;
        }
    }
    shipyard.nrows = n;
    if (shipyard.row >= n)
        shipyard.row = (uint8_t)(n - 1);
}

static void mark_dirty(uint32_t now)
{
    shipyard.dirty = true;
    shipyard.dirty_ms = now;
}

static void load_design(const design_t *d)
{
    shipyard.design = *d;
    build_rows();
}

void shipyard_enter(void)
{
    memset(&shipyard, 0, sizeof shipyard);
    if (world.has_saved && game_frame(world.saved.frame)) {
        load_design(&world.saved);
        shipyard.tpl = 0xFF;
    } else if (world.ntemplates) {
        load_design(&world.templates[0].design);
        shipyard.tpl = 0;
    } else {
        shipyard.design.frame = world.nframes ? world.frames[0].id : 0;
        build_rows();
        shipyard.tpl = 0xFF;
    }
    shipyard.dirty = true; /* check right away */
}

uint8_t shipyard_cur_section(void)
{
    return shipyard.row >= SY_ROW_SLOTS ? shipyard.row_sec[shipyard.row] : 0xFF;
}

/* Switch hull frame, keeping parts that still fit (same section, same
 * slot index, allowed there). */
static void change_frame(int8_t dir)
{
    uint8_t fi = 0, i, s;
    const frame_t *f;
    design_t d;

    if (!world.nframes)
        return;
    for (i = 0; i < world.nframes; i++)
        if (world.frames[i].id == shipyard.design.frame)
            fi = i;
    fi = (uint8_t)((fi + world.nframes + dir) % world.nframes);
    f = &world.frames[fi];
    memset(&d, 0, sizeof d);
    d.frame = f->id;
    for (s = 0; s < NSECT; s++) {
        d.n[s] = f->slots[s];
        for (i = 0; i < d.n[s] && i < shipyard.design.n[s]; i++)
            d.slot[s][i] = shipyard.design.slot[s][i];
    }
    load_design(&d);
    shipyard.tpl = 0xFF;
}

/* Next/previous part allowed in a section (0 = empty is always allowed). */
static uint8_t cycle_part(uint8_t cur, uint8_t sec, int8_t dir)
{
    uint8_t idx = 0, i, n = world.nparts, tries;
    /* position of cur in the list [empty, parts...] */
    for (i = 0; i < n; i++)
        if (world.parts[i].id == cur)
            idx = (uint8_t)(i + 1);
    for (tries = 0; tries <= n; tries++) {
        idx = (uint8_t)((idx + n + 1 + dir) % (n + 1));
        if (idx == 0)
            return 0;
        if ((world.parts[idx - 1].mask >> sec) & 1)
            return world.parts[idx - 1].id;
    }
    return cur;
}

/* Hardpoints fitted to the ship (the server resends the saved design):
 * the same frame here gains the new, empty slots. */
static void sync_hardpoints(uint32_t now)
{
    uint8_t s, i, n;
    bool grew = false;
    if (!world.has_saved || world.saved.frame != shipyard.design.frame)
        return;
    for (s = 0; s < NSECT; s++) {
        n = world.saved.n[s] < MAX_SLOTS ? world.saved.n[s] : MAX_SLOTS;
        if (n <= shipyard.design.n[s])
            continue;
        for (i = shipyard.design.n[s]; i < n; i++)
            shipyard.design.slot[s][i] = 0;
        shipyard.design.n[s] = n;
        grew = true;
    }
    if (grew) {
        build_rows();
        mark_dirty(now);
    }
}

/* The section picker: up/down a section, ENTER orders the slot, CLEAR or
 * ALPHA closes it. */
static sy_action_t update_picker(void)
{
    if (input_pressed(6, kb_Clear) || input_pressed(2, kb_Alpha)) {
        shipyard.picking = false;
        return SY_NONE;
    }
    if (input_repeat(7, kb_Up))
        shipyard.pick = (uint8_t)((shipyard.pick + NSECT - 1) % NSECT);
    if (input_repeat(7, kb_Down))
        shipyard.pick = (uint8_t)((shipyard.pick + 1) % NSECT);
    if (input_pressed(6, kb_Enter)) {
        shipyard.picking = false;
        return SY_SLOT_ADD;
    }
    return SY_NONE;
}

sy_action_t shipyard_update(uint32_t now)
{
    int8_t dir = 0;
    uint8_t *slot = NULL;

    sync_hardpoints(now);
    if (shipyard.picking)
        return update_picker();
    if (input_pressed(6, kb_Clear))
        return SY_QUIT;
    if (shipyard.launching)
        return SY_NONE;
    if (shipyard.refit && input_pressed(2, kb_Alpha)) {   /* docked: a ship to fit */
        uint8_t cs = shipyard_cur_section();
        shipyard.picking = true;
        shipyard.pick = cs < NSECT ? cs : 0;
        return SY_SLOT_QUERY;
    }

    if (input_repeat(7, kb_Up) && shipyard.row > 0)
        shipyard.row--;
    if (input_repeat(7, kb_Down) && shipyard.row + 1 < shipyard.nrows)
        shipyard.row++;
    if (shipyard.row < shipyard.top)
        shipyard.top = shipyard.row;
    if (shipyard.row >= shipyard.top + SY_VISIBLE)
        shipyard.top = (uint8_t)(shipyard.row - SY_VISIBLE + 1);

    if (input_repeat(7, kb_Left))
        dir = -1;
    else if (input_repeat(7, kb_Right))
        dir = 1;

    if (shipyard.row >= SY_ROW_SLOTS)
        slot = &shipyard.design.slot[shipyard.row_sec[shipyard.row]]
                                    [shipyard.row_slot[shipyard.row]];

    if (dir) {
        if (shipyard.row == SY_ROW_TEMPLATE && world.ntemplates) {
            uint8_t t = shipyard.tpl == 0xFF ? 0
                        : (uint8_t)((shipyard.tpl + world.ntemplates + dir) %
                                    world.ntemplates);
            shipyard.tpl = t;
            load_design(&world.templates[t].design);
        } else if (shipyard.row == SY_ROW_FRAME) {
            change_frame(dir);
        } else if (slot) {
            *slot = cycle_part(*slot, shipyard.row_sec[shipyard.row], dir);
            shipyard.tpl = 0xFF;
        }
        mark_dirty(now);
    }
    if (slot && input_pressed(1, kb_Del) && *slot) {
        *slot = 0;
        shipyard.tpl = 0xFF;
        mark_dirty(now);
    }
    if (input_pressed(6, kb_Enter)) {
        shipyard.launching = true;
        shipyard.dirty = false;
        return SY_COMMISSION;
    }
    if (shipyard.dirty && (uint32_t)(now - shipyard.dirty_ms) >= CHECK_DELAY_MS) {
        shipyard.dirty = false;
        return SY_CHECK;
    }
    return SY_NONE;
}
