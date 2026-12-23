/*
 * ExpanCE input: keypadc scanning with edge detection, flight controls and
 * a small text-entry helper.
 */
#ifndef EXPANCE_INPUT_H
#define EXPANCE_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#include <keypadc.h>

/* Scan the keypad once per frame. */
/* Sample the keypad mid-frame (during long draws) so a short tap between
 * two input_scan calls is not lost. */
void input_sample(void);
void input_scan(void);
/* Key is held this frame. group = kb_Data index (1..7). */
bool input_held(uint8_t group, uint8_t mask);
/* Key went down this frame. */
bool input_pressed(uint8_t group, uint8_t mask);
/* Pressed, or held with auto-repeat (arrows/Del). */
bool input_repeat(uint8_t group, uint8_t mask);
bool input_any_held(void);
/* Block until all keys are released (avoids leaking a press to the OS). */
void input_wait_release(void);

/* Flight controls bitfield (CTL_*, INPUT u16) from the held keys. */
uint16_t input_controls(void);

/* Text entry modes */
#define TEXT_UPPER  0
#define TEXT_LOWER  1
#define TEXT_DIGITS 2
#define TEXT_SYMBOLS 3   /* chat: digits and punctuation */

/* Returns the character typed this frame in the given mode, or 0. */
char input_typed_char(uint8_t mode);

#endif
