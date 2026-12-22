/* Host-side check of the save file (src/save.c): encode/parse round trip,
 * the five-server memory, and robustness against damaged files.
 * Build: see tools/hosttest/run.sh */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/auth.h"
#include "../../src/save.h"

char *fmt_u32(char *dst, uint32_t v)     /* util.c needs the CE clock */
{
    char tmp[12];
    int n = 0;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *dst++ = tmp[--n];
    return dst;
}

int main(void)
{
    static uint8_t buf[SAVE_MAX_BYTES + 64];
    static save_t s, back;
    char host[SAVE_HOST_MAX + 1];
    uint16_t port, n;
    unsigned i;

    memset(&s, 0, sizeof s);
    save_remember(&s, "10.0.2.2", 7470, "KAI");
    save_remember(&s, "play.example.net", 7000, NULL);
    save_remember(&s, "10.0.2.2", 7470, NULL);          /* back to the front */
    assert(s.nservers == 2 && !strcmp(s.servers[0], "10.0.2.2:7470"));
    assert(!strcmp(s.servers[1], "play.example.net:7000") && !strcmp(s.name, "KAI"));
    for (i = 0; i < 6; i++) {                             /* only five kept */
        char h[16] = "host0";
        h[4] = (char)('0' + i);
        save_remember(&s, h, (uint16_t)(1000 + i), NULL);
    }
    assert(s.nservers == SAVE_SERVERS && !strcmp(s.servers[0], "host5:1005"));
    assert(!strcmp(s.servers[4], "host1:1001"));
    save_forget(&s, 0);
    assert(s.nservers == 4 && !strcmp(s.servers[0], "host4:1004"));
    assert(save_server(&s, 1, host, &port) && !strcmp(host, "host3") && port == 1003);

    n = save_encode(&s, buf);
    assert(n <= SAVE_MAX_BYTES && !memcmp(buf, SAVE_MAGIC, SAVE_MAGIC_LEN));
    assert(save_parse(buf, n, &back) == 4 && !strcmp(back.name, s.name));
    for (i = 0; i < 4; i++)
        assert(!strcmp(back.servers[i], s.servers[i]));

    /* a later version's unknown tag is skipped */
    memcpy(buf + n, "\x09\x03xyz", 5);
    assert(save_parse(buf, (uint16_t)(n + 5), &back) == 4);
    /* truncated: keeps what came before */
    assert(save_parse(buf, (uint16_t)(n - 3), &back) == 3);
    /* not ours / garbage */
    assert(save_parse((const uint8_t *)"ExpanCEASSETS", 13, &back) == 0 && !back.name[0]);
    buf[SAVE_MAGIC_LEN + 5] = 0x01;   /* version entry is 3 bytes; callsign text at +5 */
    assert(save_parse(buf, n, &back) == 0 && !back.name[0]);
    /* oversize server entry */
    {
        uint8_t bad[SAVE_MAGIC_LEN + 2 + 60];
        memcpy(bad, SAVE_MAGIC, SAVE_MAGIC_LEN);
        bad[SAVE_MAGIC_LEN] = SAVE_TAG_SERVER;
        bad[SAVE_MAGIC_LEN + 1] = 60;
        memset(bad + SAVE_MAGIC_LEN + 2, 'a', 60);
        assert(save_parse(bad, sizeof bad, &back) == 0);
    }
    /* saved sign-in tokens (auth.c) */
    {
        static uint8_t a[AUTH_HEAD_MAX + REFRESH_MAX];
        uint8_t sess[SESSION_TOKEN_LEN];
        const uint8_t *ps, *pr;
        char entry[SAVE_SERVER_MAX + 1], name[9], other[9];
        const char *rt = "eyJhbGciOiJIUzI1NiJ9.e30.sig-_~";
        uint16_t rl, len = (uint16_t)strlen(rt);
        uint8_t h;

        for (i = 0; i < SESSION_TOKEN_LEN; i++)
            sess[i] = (uint8_t)(i * 7);
        save_entry(entry, "expance.example.net", 7470);
        assert(!strcmp(entry, "expance.example.net:7470"));
        auth_varname(name, entry);
        auth_varname(other, "expance.example.net:7471");
        assert(strlen(name) == 8 && !memcmp(name, "EXPA", 4) && strcmp(name, other));
        h = auth_encode_head(a, entry, sess, len);
        memcpy(a + h, rt, len);
        assert(auth_parse(a, (uint16_t)(h + len), entry, &ps, &pr, &rl));
        assert(!memcmp(ps, sess, SESSION_TOKEN_LEN) && rl == len && !memcmp(pr, rt, len));
        /* no refresh token: session only */
        h = auth_encode_head(a, entry, sess, 0);
        assert(auth_parse(a, h, entry, &ps, &pr, &rl) && rl == 0);
        /* another server's file (a name collision), truncated, damaged */
        assert(!auth_parse(a, h, "expance.example.net:7471", &ps, &pr, &rl));
        h = auth_encode_head(a, entry, sess, len);
        memcpy(a + h, rt, len);
        assert(!auth_parse(a, (uint16_t)(h + len - 1), entry, &ps, &pr, &rl));
        a[h + 3] = ' ';
        assert(!auth_parse(a, (uint16_t)(h + len), entry, &ps, &pr, &rl));
        assert(!auth_parse((const uint8_t *)"ExpanCESAVE", 11, entry, &ps, &pr, &rl));
        assert(!auth_encode_head(a, entry, sess, REFRESH_MAX + 1));
    }
    printf("save: round trip, 5-server memory, damaged files and saved sign-in OK\n");
    return 0;
}
