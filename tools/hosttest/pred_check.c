/* Host check of turn prediction (game.c) against a simulated server.
 * INPUTs reach it after a jittered delay (and, like lwIP's Nagle algorithm
 * on the calculator, sometimes a pass later still); it steers from the
 * moment each arrives and, when the next one arrives, makes the old
 * controls' turn last exactly as long as the client held them (INPUT t).
 * It draws 16 VIEWs a second (one DOT where a far point at yaw 0 is), each
 * saying which INPUT it reflects (in_seq) and how long that INPUT's controls
 * had turned the ship (in_age); they reach the client after a render and
 * network delay. The client runs passes of 35-70 ms with scripted keys.
 *
 * Measured: snaps, screen motion in a pass not explained by the pilot's
 * own steering since the last pass. With the server steering by arrival
 * time instead (1.6), jitter changes how far the ship turns and every new
 * VIEW pulls the picture back. Also checked: the server's final heading
 * matches the client's, once the last INPUT has reached it (the keys stop
 * at RUN_MS; the run goes on for TAIL_MS, longer than the worst delay).
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "game.h"
#include "proto.h"

uint32_t now_ms(void) { return 0; }
char *fmt_uint(char *d, uint32_t v, uint8_t w) { (void)v; (void)w; return d; }
char *fmt_tenths(char *d, int32_t v) { (void)v; return d; }

#define RATE   61.0                     /* deg/s, a Skiff Patrol */
#define PX_DEG (277.0 * 3.14159265358979 / 180.0)
#define RUN_MS 12000.0                  /* scripted keys */
#define TAIL_MS 600.0                   /* then none, until every INPUT has landed */
#define MAXEV  4096

/* Our own generator (xorshift32): rand() differs between C libraries, and
 * the jitter must be the same on every machine (macOS here, glibc in CI). */
static uint32_t rng_state;
static void rng_seed(uint32_t s) { rng_state = s ? s : 1; }
static uint32_t rng(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}
static double rnd(double a, double b) { return a + (b - a) * (rng() / 4294967295.0); }

static uint16_t keys(uint32_t t)        /* a hold, a tap, a short turn, jinks */
{
    if (t < 500 || t >= RUN_MS)
        return 0;                       /* VIEWs (and the turn rate) first; a quiet end */
    t = (t - 500) % 3000;
    if (t < 700) return CTL_YAW_RIGHT;
    if (t >= 1000 && t < 1060) return CTL_YAW_LEFT;
    if (t >= 1300 && t < 1420) return CTL_YAW_LEFT;
    if (t >= 1700 && t < 2300) return (t / 150) % 2 ? CTL_YAW_LEFT : CTL_YAW_RIGHT;
    return 0;
}

static int yaw(uint16_t c) { return ((c & CTL_YAW_RIGHT) ? 1 : 0) - ((c & CTL_YAW_LEFT) ? 1 : 0); }

static struct { double at, sent; uint8_t seq; uint16_t ctl; } in_q[MAXEV];
static struct { double at, theta; uint8_t seq; uint16_t age; } v_q[MAXEV];

/* Returns the worst snap in px; *rate gets px/s of snapping, *drift how
 * far (deg) the server's heading ends from the client's. */
static double run(int replay, double lo, double hi, double *rate, double *drift)
{
    double srv_theta = 0, srv_t = 0, srv_held = 0, srv_sent = 0, next_view = 0;
    double t = 0, cli_theta = 0, sum = 0, worst = 0, pth = 0;
    uint16_t srv_ctl = 0, sent = 0xFFFF;
    uint8_t srv_seq = 0, seq = 0;
    uint32_t last_send = 0;
    int in_n = 0, in_i = 0, v_n = 0, v_i = 0, px = 0, have = 0;

    rng_seed(7);
    game_reset();
    world.rtt_ms = (uint16_t)(lo + hi);
    while (t < RUN_MS + TAIL_MS) {
        uint32_t now = (uint32_t)t;
        uint16_t k = keys(now);
        double dt;

        if (k != sent || now - last_send >= 1800u) {
            /* Nagle: now and then held until the next pass */
            in_q[in_n].at = t + rnd(lo, hi) + (rng() % 3 ? 0 : rnd(35, 70));
            if (in_n && in_q[in_n].at < in_q[in_n - 1].at)
                in_q[in_n].at = in_q[in_n - 1].at;          /* TCP: in order */
            in_q[in_n].sent = t;
            in_q[in_n].seq = seq;
            in_q[in_n].ctl = k;
            in_n++;
            game_input_sent(seq++, k, now);
            sent = k;
            last_send = now;
        }
        for (;;) {                       /* the server, up to now */
            int view = !(in_i < in_n && in_q[in_i].at < next_view);
            double at = view ? next_view : in_q[in_i].at;
            if (at > t)
                break;
            srv_theta += yaw(srv_ctl) * RATE * (at - srv_t) / 1000.0;
            srv_held += at - srv_t;
            srv_t = at;
            if (!view) {
                if (replay && in_i) {    /* the old controls: the client's duration */
                    double d = (in_q[in_i].sent - srv_sent) - srv_held;
                    srv_theta += yaw(srv_ctl) * RATE * d / 1000.0;
                }
                srv_ctl = in_q[in_i].ctl;
                srv_seq = in_q[in_i].seq;
                srv_sent = in_q[in_i].sent;
                srv_held = 0;
                in_i++;
            } else {
                v_q[v_n].at = at + rnd(5, 25) + rnd(lo, hi);
                v_q[v_n].theta = srv_theta;
                v_q[v_n].seq = srv_seq;
                v_q[v_n].age = (uint16_t)srv_held;
                v_n++;
                next_view += 62.5;
            }
        }
        while (v_i < v_n && v_q[v_i].at <= t) {     /* VIEWs that arrived */
            static uint8_t prim[7];
            proto_msg_t m;
            int x = (int)lround(160 - v_q[v_i].theta * PX_DEG);
            prim[0] = OP_DOT; prim[1] = 1;
            prim[2] = (uint8_t)x; prim[3] = (uint8_t)((unsigned)x >> 8);
            prim[4] = 96; prim[5] = 0; prim[6] = 1;
            memset(&m, 0, sizeof m);
            m.type = MSG_VIEW;
            m.u.view.turn = (uint8_t)RATE;
            m.u.view.in_seq = v_q[v_i].seq;
            m.u.view.in_age = v_q[v_i].age;
            m.u.view.count = 1;
            m.u.view.prims = prim;
            m.u.view.len = sizeof prim;
            game_apply(&m, now);
            v_i++;
        }
        game_predict(now);
        if (world.have_view) {
            int x = (int16_t)(world.view[2] | (world.view[3] << 8));
            if (have && t > 1000) {
                double e = fabs((x - px) + (cli_theta - pth) * PX_DEG);
                sum += e;
                if (e > worst) worst = e;
            }
            px = x; pth = cli_theta; have = 1;
        }
        dt = rnd(35, 70);                /* a calculator pass */
        cli_theta += yaw(sent) * RATE * dt / 1000.0;
        t += dt;
    }
    *rate = sum / ((RUN_MS + TAIL_MS - 1000) / 1000.0);
    *drift = fabs(srv_theta - cli_theta);
    return worst;
}

static void check_log(void)
{
    char text[12];
    game_reset();
    for (unsigned i = 0; i < 300; i++) {
        snprintf(text, sizeof text, "%u", i);
        game_log(CHAN_SYSTEM, text);
        for (unsigned age = 0; age < LOG_LINES && age <= i; age++) {
            snprintf(text, sizeof text, "%u", i - age);
            assert(!strcmp(game_log_line(age)->text, text));
        }
    }
    game_log_chat("Pilot", "A long message wrapping onto the next line.", 0);
    assert(game_log_line(0)->msg == game_log_line(1)->msg);
    assert(!game_log_line(0)->name_len && game_log_line(1)->name_len);
    game_reset();
    assert(!game_log_line(0)->text[0]);
}

/* A pan moves each primitive by its slide share, however many steps it takes. */
static void check_slides(void)
{
    /* a star after the runs, the own ship (0), a shot (1/2), one astern (-1/2) */
    static const int8_t want[4] = {0, 16, -16, SLIDE_ONE};
    static const uint8_t slides[] = {1, 0, 0, 5, 1, 16, 1, (uint8_t)-16};
    uint8_t prims[4 * 7];
    proto_msg_t m;
    uint32_t t;
    int i;
    game_reset();
    game_input_sent(1, 0, 0);
    game_predict(10);
    game_input_sent(2, CTL_YAW_RIGHT, 10);
    for (i = 0; i < 4; i++) {
        static const uint8_t dot[7] = {OP_DOT, 1, 160, 0, 96, 0, 1};
        memcpy(prims + 7 * i, dot, 7);
    }
    memset(&m, 0, sizeof m);
    m.type = MSG_VIEW;
    m.u.view.turn = 60;
    m.u.view.in_seq = 2;
    m.u.view.count = 4;
    m.u.view.nslides = sizeof slides / 2;
    m.u.view.slides = slides;
    m.u.view.prims = prims;
    m.u.view.len = sizeof prims;
    game_apply(&m, 10);
    for (t = 20; t <= 210; t += 10)
        game_predict(t);
    int star = (int16_t)(world.view[23] | (world.view[24] << 8)) - 160;
    assert(star < -50 && star > -65);            /* 0.2 s at 60 deg/s: 58 px */
    for (i = 0; i < 4; i++) {
        int x = (int16_t)(world.view[7 * i + 2] | (world.view[7 * i + 3] << 8)) - 160;
        assert(abs(x * SLIDE_ONE - star * want[i]) <= SLIDE_ONE / 2);
    }
}

int main(void)
{
    check_log();
    check_slides();
    static const double lat[3][3] = {   /* one-way ms lo, hi; worst snap allowed */
        {20, 30, 3}, {30, 80, 3}, {60, 160, 3},
    };
    int i, bad = 0;
    for (i = 0; i < 3; i++) {
        double r1, r0, d1, d0;
        double w1 = run(1, lat[i][0], lat[i][1], &r1, &d1);
        double w0 = run(0, lat[i][0], lat[i][1], &r0, &d0);
        printf("predict: one-way %3.0f-%3.0f ms: snaps %5.1f px/s (worst %3.0f px), heading off "
               "%4.2f deg; steering by arrival: %5.1f px/s (worst %3.0f px), %4.2f deg\n",
               lat[i][0], lat[i][1], r1, w1, d1, r0, w0, d0);
        if (w1 > lat[i][2] || d1 > 0.1)
            bad = 1;
    }
    if (bad)
        fprintf(stderr, "predict: snapping above the limits\n");
    return bad;
}
