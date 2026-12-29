#include "input.h"
#include "proto.h"
#include "util.h"

/* By the clock: a pass of the main loop takes 12 ms or 150, by the screen. */
#define REPEAT_DELAY_MS 400u /* held this long: auto-repeat starts */
#define REPEAT_RATE_MS  120u /* between repeats */

static uint8_t cur[8];
static uint8_t prev[8];
static uint16_t repeat_at[8][8]; /* when a held key counts again (ms) */
static uint8_t repeats[8];   /* keys that do in this scan */
static uint8_t was[8];       /* what the last look (scan or sample) saw */
static uint8_t struck[8];    /* went down since the last scan */

void input_sample(void)
{
    uint8_t g;
    kb_Scan();
    for (g = 1; g < 8; g++) {
        uint8_t d = kb_Data[g];
        struck[g] |= (uint8_t)(d & ~was[g]);
        was[g] = d;
    }
}

void input_scan(void)
{
    uint8_t g, b;
    uint16_t now = (uint16_t)now_ms();

    input_sample();
    for (g = 1; g < 8; g++) {
        /* a key that went down since the last scan is a new press for this
         * one, even if it is up again or was held before; one merely held
         * is not, however often it was sampled */
        uint8_t last = cur[g];
        prev[g] = (uint8_t)(last & ~struck[g]);
        cur[g] = (uint8_t)(was[g] | struck[g]);
        struck[g] = 0;
        repeats[g] = 0;
        if (!cur[g])
            continue;
        for (b = 0; b < 8; b++) {
            uint8_t bit = (uint8_t)(1u << b);
            if (!(cur[g] & bit))
                continue;
            if (!(prev[g] & bit)) {
                repeat_at[g][b] = (uint16_t)(now + REPEAT_DELAY_MS);
            } else if ((int16_t)(uint16_t)(now - repeat_at[g][b]) >= 0) {
                repeats[g] |= bit;
                repeat_at[g][b] = (uint16_t)(now + REPEAT_RATE_MS);
            }
        }
    }
}

bool input_held(uint8_t group, uint8_t mask)
{
    return (cur[group] & mask) != 0;
}

bool input_pressed(uint8_t group, uint8_t mask)
{
    return (cur[group] & mask) && !(prev[group] & mask);
}

bool input_repeat(uint8_t group, uint8_t mask)
{
    return input_pressed(group, mask) || (repeats[group] & mask);
}

bool input_any_held(void)
{
    uint8_t g;
    for (g = 1; g < 8; g++)
        if (cur[g])
            return true;
    return false;
}

void input_wait_release(void)
{
    do {
        input_scan();
    } while (input_any_held());
}

/* Flight keys (held):
 *   arrows        pitch (up = nose up) / yaw
 *   4 / 6         roll left / right
 *   2nd           fire the selected weapon group
 * (+ / - step the set speed with ACTIONs; see main.c) */
uint16_t input_controls(void)
{
    uint16_t c = 0;
    if (cur[7] & kb_Up)    c |= CTL_PITCH_UP;
    if (cur[7] & kb_Down)  c |= CTL_PITCH_DOWN;
    if (cur[7] & kb_Left)  c |= CTL_YAW_LEFT;
    if (cur[7] & kb_Right) c |= CTL_YAW_RIGHT;
    if (cur[3] & kb_4)     c |= CTL_ROLL_LEFT;
    if (cur[5] & kb_6)     c |= CTL_ROLL_RIGHT;
    if (cur[1] & kb_2nd)   c |= CTL_FIRE;
    return c;
}

/* Index = (group - 2) * 8 + bit, groups 2..6. TI alpha legends for
 * letters; digits on the number pad. 0 = no character. */
static const char letters[40] = {
    /* g2: -, Sto, Ln, Log, x2, x-1, Math, Alpha */
    0, 'X', 'S', 'N', 'I', 'D', 'A', 0,
    /* g3: 0, 1, 4, 7, ",", Sin, Apps, X */
    ' ', 'Y', 'T', 'O', 'J', 'E', 'B', 0,
    /* g4: ".", 2, 5, 8, "(", Cos, Prgm, Stat */
    ':', 'Z', 'U', 'P', 'K', 'F', 'C', 0,
    /* g5: (-), 3, 6, 9, ")", Tan, Vars */
    '-', 0, 'V', 'Q', 'L', 'G', '?', 0,
    /* g6: Enter, +, -, x, /, ^, Clear */
    0, 0, 'W', 'R', 'M', 'H', 0, 0,
};

/* chat's 123 mode: the digits, and punctuation on the keys that print it
 * (x^2 ?, sto !, x^-1 ', (-) -, the operators) */
static const char symbols[40] = {
    /* g2: -, Sto, Ln, Log, x2, x-1, Math, Alpha */
    0, '!', 0, 0, '?', '\'', 0, 0,
    /* g3: 0, 1, 4, 7, ",", Sin, Apps, X */
    '0', '1', '4', '7', ',', 0, 0, 0,
    /* g4: ".", 2, 5, 8, "(", Cos, Prgm, Stat */
    '.', '2', '5', '8', '(', 0, 0, 0,
    /* g5: (-), 3, 6, 9, ")", Tan, Vars */
    '-', '3', '6', '9', ')', 0, 0, 0,
    /* g6: Enter, +, -, x, /, ^, Clear */
    0, '+', '-', '*', '/', '^', 0, 0,
};
static const char digits[40] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    '0', '1', '4', '7', ':', 0, 0, 0,
    '.', '2', '5', '8', 0, 0, 0, 0,
    '-', '3', '6', '9', 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
};

char input_typed_char(uint8_t mode)
{
    uint8_t g, b;
    const char *table = mode == TEXT_DIGITS ? digits : mode == TEXT_SYMBOLS ? symbols : letters;

    for (g = 2; g <= 6; g++) {
        uint8_t edge = (uint8_t)(cur[g] & ~prev[g]);
        if (!edge)
            continue;
        for (b = 0; b < 8; b++) {
            char c;
            if (!(edge & (1u << b)))
                continue;
            c = table[(g - 2) * 8 + b];
            if (!c)
                continue;
            if (mode == TEXT_LOWER && c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            return c;
        }
    }
    return 0;
}
