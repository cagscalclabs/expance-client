#ifndef EXPANCE_SPRITES_H
#define EXPANCE_SPRITES_H
/*
 * Server-rendered sprites (PROTOCOL.md "SPRITE"): a 16 KB pool the server
 * fills with run-length sprite data, 64 slots describing what is where,
 * and the blitter (sprite_blit.s) that draws them clipped to the viewport.
 * The pool is a temporary RAM AppVar for the length of a session.
 */
#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define SPRITE_APPVAR "EXPSPR"   /* temporary: deleted when the session ends */

/* Forget every sprite. */
void sprites_reset(void);

/* Session start: create the pool AppVar in RAM (SPRITE_POOL bytes, any old
 * one replaced). False if there is not enough free RAM. */
bool sprites_open(void);

/* Session end: forget every sprite and delete the pool AppVar. */
void sprites_close(void);

/* Store one SPRITE chunk (already header-checked by proto_decode). */
void sprites_receive(const msg_sprite_t *m);

/* Zero-initialize once per draw pass. Nothing that can move RAM variables,
 * so no net_pump either, until sprites_end_draw releases the lazily opened
 * pool; it may then be drawn from again. */
typedef struct {
    uint8_t handle;
    const uint8_t *base;
} sprite_batch_t;

void sprites_end_draw(sprite_batch_t *batch);

/* Draw sprite `slot` with its top-left at (x, y); unloaded slots are
 * skipped. Clipped to the VIEW viewport. */
void sprites_draw(sprite_batch_t *batch, uint8_t slot, int x, int y);
/* For each of the two screen buffers, the slots whose pixels or size may
 * have changed since it was drawn: what shows them there is stale. */
#define SPRITE_MASK (SPRITE_SLOTS / 8)
extern uint8_t sprites_changed[2][SPRITE_MASK];
#define SPRITE_CHANGED(b, slot) (sprites_changed[b][(slot) >> 3] & (1u << ((slot) & 7)))

/* Screen size of a loaded sprite (its pixels times its scale); false if
 * the slot is not loaded. */
bool sprites_size(uint8_t slot, int *w, int *h);

/* How many slots are loaded; whether one is (diagnostics, host tests). */
uint8_t sprites_loaded(void);
bool sprites_slot_loaded(uint8_t slot);

/* The blitter (sprite_blit.s). Draws a 4-bit sprite (colour table, then
 * h run-length rows) at (x, y) of the 320-wide buffer dst, each sprite
 * pixel as a (1 << shift)-square, clipped to x 0..319 and y 0..clip_h-1.
 * The data must be well formed (sprites_receive checks it). */
void sprite_blit(const uint8_t *data, uint8_t h, int x, int y, uint8_t shift,
                 uint8_t *dst, uint8_t clip_h);

#endif
