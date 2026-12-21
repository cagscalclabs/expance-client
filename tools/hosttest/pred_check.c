/* Host check of turn prediction (game.c) against a simulated server:
 * INPUTs reach it after a jittered delay and steer from the moment they
 * arrive; it draws 16 VIEWs a second (one DOT that a far point at yaw 0
 * would occupy), each saying which INPUT it reflects (in_seq) and for how
 * long (in_age); they reach the client after a render and network delay.
 * The client runs passes of 35-70 ms with scripted keys.
 *
 * Measured: snaps, the screen motion of a pass not explained by the
 * pilot's own steering since the last pass. Jitter makes the server hold a
 * key a little longer or shorter than the pilot did, which a new VIEW then
 * corrects, so some snapping is real; without in_seq/in_age matching (the
 * round-trip guess) it is several times worse. */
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
#define RUN_MS 12000.0
#define MAXEV  4096

static double rnd(double a, double b) { return a + (b - a) * rand() / (double)RAND_MAX; }

static uint16_t keys(uint32_t t)        /* a hold, a tap, a short turn, jinks */
{
    t %= 3000;
    if (t < 700) return CTL_YAW_RIGHT;
    if (t >= 1000 && t < 1060) return CTL_YAW_LEFT;
    if (t >= 1300 && t < 1420) return CTL_YAW_LEFT;
    if (t >= 1700 && t < 2300) return (t / 150) % 2 ? CTL_YAW_LEFT : CTL_YAW_RIGHT;
    return 0;
}

static int yaw(uint16_t c) { return ((c & CTL_YAW_RIGHT) ? 1 : 0) - ((c & CTL_YAW_LEFT) ? 1 : 0); }

static struct { double at; uint8_t seq; uint16_t ctl; } in_q[MAXEV];
static struct { double at, theta; uint8_t seq; uint16_t age; } v_q[MAXEV];

/* Returns the worst snap in px; *rate gets px/s of snapping. */
static double run(int echo, double lo, double hi, double *rate)
{
    double srv_theta = 0, srv_t = 0, srv_seq_at = 0, next_view = 0;
    double t = 0, cli_theta = 0, sum = 0, worst = 0, pth = 0;
    uint16_t srv_ctl = 0, sent = 0xFFFF;
    uint8_t srv_seq = 0, seq = 0;
    uint32_t last_send = 0;
    int in_n = 0, in_i = 0, v_n = 0, v_i = 0, px = 0, have = 0;

    srand(7);
    game_reset();
    world.rtt_ms = (uint16_t)(lo + hi);
    while (t < RUN_MS) {
        uint32_t now = (uint32_t)t;
        uint16_t k = keys(now);
        double dt;

        if (k != sent || now - last_send >= 1800u) {
            in_q[in_n].at = t + rnd(lo, hi);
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
            srv_t = at;
            if (!view) {
                srv_ctl = in_q[in_i].ctl;
                srv_seq = in_q[in_i].seq;
                srv_seq_at = at;
                in_i++;
            } else {
                v_q[v_n].at = at + rnd(5, 25) + rnd(lo, hi);
                v_q[v_n].theta = srv_theta;
                v_q[v_n].seq = echo ? srv_seq : (uint8_t)(srv_seq + 128);
                v_q[v_n].age = (uint16_t)(at - srv_seq_at);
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
    *rate = sum / ((RUN_MS - 1000) / 1000.0);
    return worst;
}

int main(void)
{
    static const double lat[3][3] = {   /* one-way ms lo, hi; worst snap allowed */
        {20, 30, 5}, {30, 80, 20}, {60, 160, 60},
    };
    int i, bad = 0;
    for (i = 0; i < 3; i++) {
        double r1, r0, w1 = run(1, lat[i][0], lat[i][1], &r1), w0 = run(0, lat[i][0], lat[i][1], &r0);
        printf("predict: one-way %3.0f-%3.0f ms: snaps %5.1f px/s (worst %3.0f px); "
               "round-trip guess %5.1f px/s (worst %3.0f px)\n",
               lat[i][0], lat[i][1], r1, w1, r0, w0);
        if (w1 > lat[i][2] || r1 * 2 > r0)
            bad = 1;
    }
    if (bad)
        fprintf(stderr, "predict: snapping above the limits\n");
    return bad;
}
