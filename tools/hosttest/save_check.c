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

/* SHA-256 / HMAC-SHA256 (FIPS 180-4, RFC 2104), only to check the proof
 * vector on the host: the device uses lwIP-CE's tls_hmac_*. */
static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256(const uint8_t *m, size_t len, uint8_t *out)
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[256];
    size_t total = ((len + 9 + 63) / 64) * 64, b, i;

    assert(total <= sizeof buf);
    memset(buf, 0, total);
    memcpy(buf, m, len);
    buf[len] = 0x80;
    for (i = 0; i < 8; i++)
        buf[total - 1 - i] = (uint8_t)((uint64_t)len * 8 >> (8 * i));
    for (b = 0; b < total; b += 64) {
        uint32_t w[64], v[8], t1, t2;
        for (i = 0; i < 16; i++)
            w[i] = (uint32_t)buf[b + 4 * i] << 24 | (uint32_t)buf[b + 4 * i + 1] << 16
                 | (uint32_t)buf[b + 4 * i + 2] << 8 | buf[b + 4 * i + 3];
        for (i = 16; i < 64; i++)
            w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3))
                 + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
        memcpy(v, h, sizeof v);
        for (i = 0; i < 64; i++) {
            t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25))
               + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22))
               + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 7 * sizeof v[0]);
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (i = 0; i < 8; i++)
            h[i] += v[i];
    }
    for (i = 0; i < 32; i++)
        out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

static void hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *m, size_t len,
                        uint8_t *out)
{
    uint8_t pad[64 + 128], inner[32];
    size_t i;

    assert(klen <= 64 && len <= 128);
    for (i = 0; i < 64; i++)
        pad[i] = (uint8_t)((i < klen ? key[i] : 0) ^ 0x36);
    memcpy(pad + 64, m, len);
    sha256(pad, 64 + len, inner);
    for (i = 0; i < 64; i++)
        pad[i] = (uint8_t)((i < klen ? key[i] : 0) ^ 0x5c);
    memcpy(pad + 64, inner, 32);
    sha256(pad, 96, out);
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
    /* saved sign-in (auth.c) */
    {
        static uint8_t a[AUTH_REC_MAX];
        uint8_t id[SESSION_ID_LEN], key[SESSION_KEY_LEN];
        const uint8_t *pi, *pk;
        char entry[SAVE_SERVER_MAX + 1], name[9], other[9];
        uint8_t h;

        for (i = 0; i < SESSION_ID_LEN; i++)
            id[i] = (uint8_t)(0xC0 + i);
        for (i = 0; i < SESSION_KEY_LEN; i++)
            key[i] = (uint8_t)(i * 7);
        save_entry(entry, "expance.example.net", 7470);
        assert(!strcmp(entry, "expance.example.net:7470"));
        auth_varname(name, entry);
        auth_varname(other, "expance.example.net:7471");
        assert(strlen(name) == 8 && !memcmp(name, "EXPA", 4) && strcmp(name, other));
        h = auth_encode(a, entry, id, key);
        assert(h == AUTH_MAGIC_LEN + 1 + strlen(entry) + SESSION_ID_LEN + SESSION_KEY_LEN);
        assert(auth_parse(a, h, entry, &pi, &pk));
        assert(!memcmp(pi, id, SESSION_ID_LEN) && !memcmp(pk, key, SESSION_KEY_LEN));
        /* another server's file (a name collision), truncated, too long */
        assert(!auth_parse(a, h, "expance.example.net:7471", &pi, &pk));
        assert(!auth_parse(a, (uint16_t)(h - 1), entry, &pi, &pk));
        assert(!auth_parse(a, (uint16_t)(h + 1), entry, &pi, &pk));
        assert(!auth_parse((const uint8_t *)"ExpanCESAVE", 11, entry, &pi, &pk));
        /* a 1.9-1.13 record (old magic) is not a saved sign-in */
        memcpy(a, "ExpanCEAUTH", AUTH_MAGIC_LEN);
        assert(!auth_parse(a, h, entry, &pi, &pk));
    }
    /* PROOF: the bytes the HMAC covers, and the PROTOCOL.md test vector */
    {
        static const uint8_t want[PROOF_LEN] = {
            0xf7, 0x05, 0x22, 0x44, 0x76, 0xac, 0x2e, 0x34, 0x73, 0x4e, 0xb3,
            0xb5, 0xe6, 0xdc, 0x27, 0x8e, 0x28, 0xeb, 0x41, 0xd9, 0x84, 0xfc,
            0xf9, 0xd6, 0x64, 0x15, 0x18, 0xef, 0x33, 0xe5, 0x80, 0xd4,
        };
        uint8_t key[SESSION_KEY_LEN], nonce[NONCE_LEN], id[SESSION_ID_LEN];
        uint8_t msg[PROOF_MSG_MAX], mac[PROOF_LEN];
        uint8_t n;

        for (i = 0; i < SESSION_KEY_LEN; i++)
            key[i] = (uint8_t)i;
        for (i = 0; i < NONCE_LEN; i++)
            nonce[i] = (uint8_t)(0xA0 + i);
        for (i = 0; i < SESSION_ID_LEN; i++)
            id[i] = (uint8_t)(0xC0 + i);
        n = proto_proof_msg(msg, nonce, id, "Kai");
        assert(n == PROOF_LABEL_LEN + NONCE_LEN + SESSION_ID_LEN + 1 + 3);
        assert(!memcmp(msg, "EXPANCE-PROOF", 13) && msg[13] == 0xA0 && msg[29] == 0xC0
               && msg[37] == 3 && !memcmp(msg + 38, "Kai", 3));
        hmac_sha256(key, sizeof key, msg, n, mac);
        assert(!memcmp(mac, want, PROOF_LEN));
        assert(!proto_proof_msg(msg, nonce, id, ""));
        assert(!proto_proof_msg(msg, nonce, id, "seventeen-chars-x"));
    }
    printf("save: round trip, 5-server memory, damaged files, saved sign-in and proof vector OK\n");
    return 0;
}
