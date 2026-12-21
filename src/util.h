#ifndef EXPANCE_UTIL_H
#define EXPANCE_UTIL_H

#include <stdint.h>

/* Monotonic milliseconds from the CE 32768 Hz clock(); wraps at 2^32.
 * Works with or without lwIP running (lwIP's sys_now uses the same timer). */
uint32_t now_ms(void);
#ifdef EXPANCE_PROBE
/* diagnostics: ms per phase, summed between probe reports (main.c) */
enum { PR_NET, PR_VIEW, PR_HUD, PR_SWAP, PR_PUMP, PR_SPR, PR_FILL, PR_N };
extern uint32_t probe_ms[PR_N];
#define PROBE_T0() uint32_t probe_t0 = now_ms()
#define PROBE_LAP(i) do { uint32_t t_ = now_ms(); probe_ms[i] += t_ - probe_t0; probe_t0 = t_; } while (0)
#else
#define PROBE_T0() do { } while (0)
#define PROBE_LAP(i) do { } while (0)
#endif

/* Small deterministic PRNG (xorshift16) for procedural content. */
typedef struct {
    uint16_t s;
} rng16_t;

void     rng16_seed(rng16_t *r, uint16_t seed);
uint16_t rng16_next(rng16_t *r);

/* Fixed-point trig: heading 0..255 (0 = +x, 64 = +y/screen-down).
 * Returns sin/cos scaled by 127. */
int8_t isin8(uint8_t heading);
int8_t icos8(uint8_t heading);

/* Unsigned to decimal, zero padded to width (max 5 digits). Returns the
 * pointer past the last written character (no terminator written). */
char *fmt_uint(char *dst, unsigned value, uint8_t width);

/* Unsigned 32-bit to decimal, no padding. Returns the end pointer. */
char *fmt_u32(char *dst, uint32_t value);
/* Tenths as "12.3" (value 123). Returns the end pointer. */
char *fmt_tenths(char *dst, uint32_t tenths);
/* Speed for the HUD: "250m/s", "4500km/s", "0.30c"; in warp (warp_now x10
 * > 0) "2.3 (4.9c)". Writes at most 16 chars + NUL; returns the end. */
char *fmt_speed(char *dst, uint32_t mps, uint8_t warp_now);

#endif
