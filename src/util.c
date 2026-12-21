#include "util.h"

#include <string.h>
#include <time.h>

#define LIGHT_C 299792458UL

#ifdef EXPANCE_PROBE
uint32_t probe_ms[PR_N];
uint32_t probe_tk[PT_N];
uint16_t probe_n[PT_N];
char probe_text[2][41];
uint32_t probe_ticks(void) { return (uint32_t)clock(); }
#endif

uint32_t now_ms(void)
{
    static uint32_t last_ticks;
    static uint32_t ms;
    static uint32_t remainder;
    uint32_t ticks = (uint32_t)clock();
    uint32_t elapsed = ticks - last_ticks;

    last_ticks = ticks;
    ms += elapsed / CLOCKS_PER_SEC * 1000u;
    remainder += elapsed % CLOCKS_PER_SEC * 1000u;
    ms += remainder / CLOCKS_PER_SEC;
    remainder %= CLOCKS_PER_SEC;
    return ms;
}

void rng16_seed(rng16_t *r, uint16_t seed)
{
    r->s = seed ? seed : 0xACE1u;
}

uint16_t rng16_next(rng16_t *r)
{
    uint16_t x = r->s;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    r->s = x;
    return x;
}

/* sin(i * 90/64 deg) * 127 for i = 0..64 */
static const int8_t quarter_sin[65] = {
    0,   3,   6,   9,   12,  16,  19,  22,  25,  28,  31,  34,  37,
    40,  43,  46,  49,  51,  54,  57,  60,  63,  65,  68,  71,  73,
    76,  78,  81,  83,  85,  88,  90,  92,  94,  96,  98,  100, 102,
    104, 106, 107, 109, 111, 112, 113, 115, 116, 117, 118, 120, 121,
    122, 122, 123, 124, 125, 125, 126, 126, 126, 127, 127, 127, 127,
};

int8_t isin8(uint8_t h)
{
    uint8_t q = h & 63;
    switch (h >> 6) {
    case 0:  return quarter_sin[q];
    case 1:  return quarter_sin[64 - q];
    case 2:  return (int8_t)-quarter_sin[q];
    default: return (int8_t)-quarter_sin[64 - q];
    }
}

int8_t icos8(uint8_t h)
{
    return isin8((uint8_t)(h + 64));
}

char *fmt_uint(char *dst, unsigned value, uint8_t width)
{
    char tmp[6];
    uint8_t n = 0;

    do {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && n < 5);
    while (n < width && n < 5)
        tmp[n++] = '0';
    while (n)
        *dst++ = tmp[--n];
    return dst;
}

char *fmt_u32(char *dst, uint32_t value)
{
    char tmp[10];
    uint8_t n = 0;

    do {
        tmp[n++] = (char)('0' + (uint8_t)(value % 10u));
        value /= 10u;
    } while (value);
    while (n)
        *dst++ = tmp[--n];
    return dst;
}

char *fmt_tenths(char *dst, uint32_t tenths)
{
    dst = fmt_u32(dst, tenths / 10u);
    *dst++ = '.';
    *dst++ = (char)('0' + (uint8_t)(tenths % 10u));
    return dst;
}

/* 2^(k/10) x 100 for k = 0..9 */
static const uint8_t pow2_tenths[10] = {100, 107, 115, 123, 132, 141, 152, 162, 174, 187};

char *fmt_speed(char *dst, uint32_t mps, uint8_t warp_now)
{
    *dst = '\0';
    if (warp_now) {
        /* speed = 2^(warp_now/10) c; in hundredths of c (fits u32 to W24.9) */
        uint32_t c100;
        if (warp_now > 249)
            warp_now = 249;
        c100 = (uint32_t)pow2_tenths[warp_now % 10u] << (warp_now / 10u);
        dst = fmt_tenths(dst, warp_now);
        *dst++ = ' ';
        *dst++ = '(';
        if (c100 >= 10000u)
            dst = fmt_u32(dst, c100 / 100u);
        else
            dst = fmt_tenths(dst, c100 / 10u);
        *dst++ = 'c';
        *dst++ = ')';
    } else if (mps < 10000u) {
        dst = fmt_u32(dst, mps);
        memcpy(dst, "m/s", 3);
        dst += 3;
    } else if (mps < LIGHT_C / 100u) {
        dst = fmt_u32(dst, mps / 1000u);
        memcpy(dst, "km/s", 4);
        dst += 4;
    } else {
        uint32_t c100 = mps / (LIGHT_C / 100u);
        dst = fmt_u32(dst, c100 / 100u);
        *dst++ = '.';
        *dst++ = (char)('0' + (uint8_t)(c100 / 10u % 10u));
        *dst++ = (char)('0' + (uint8_t)(c100 % 10u));
        *dst++ = 'c';
    }
    *dst = '\0';
    return dst;
}
