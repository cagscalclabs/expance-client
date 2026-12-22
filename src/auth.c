#include "auth.h"

#include <string.h>

#ifndef EXPANCE_HOST_TEST
#include <fileioc.h>
#include <lwip/cryptography/hmac.h>
#endif

void auth_varname(char *out, const char *entry)
{
    static const char hex[] = "0123456789ABCDEF";
    uint16_t h = 0x9DC5;                     /* FNV-1a, folded to 16 bits */
    uint8_t i;

    for (; *entry; entry++)
        h = (uint16_t)((h ^ (uint8_t)*entry) * 0x0193u);
    memcpy(out, "EXPA", 4);
    for (i = 0; i < 4; i++)
        out[4 + i] = hex[(h >> (12 - 4 * i)) & 0xF];
    out[8] = '\0';
}

uint8_t auth_encode(uint8_t *buf, const char *entry, const uint8_t *id,
                    const uint8_t *key)
{
    size_t n = strlen(entry);
    uint8_t *b = buf;

    if (!n || n > 64)
        return 0;
    memcpy(b, AUTH_MAGIC, AUTH_MAGIC_LEN);
    b += AUTH_MAGIC_LEN;
    *b++ = (uint8_t)n;
    memcpy(b, entry, n);
    b += n;
    memcpy(b, id, SESSION_ID_LEN);
    b += SESSION_ID_LEN;
    memcpy(b, key, SESSION_KEY_LEN);
    b += SESSION_KEY_LEN;
    return (uint8_t)(b - buf);
}

bool auth_parse(const uint8_t *p, uint16_t size, const char *entry,
                const uint8_t **id, const uint8_t **key)
{
    size_t n = strlen(entry);
    uint16_t at = AUTH_MAGIC_LEN + 1u;

    if (!p || size < at || memcmp(p, AUTH_MAGIC, AUTH_MAGIC_LEN) != 0)
        return false;
    if (p[AUTH_MAGIC_LEN] != n
        || (uint16_t)(size - at) != n + SESSION_ID_LEN + SESSION_KEY_LEN
        || memcmp(p + at, entry, n) != 0)
        return false;                        /* another server's (hash collision) */
    at = (uint16_t)(at + n);
    *id = p + at;
    *key = p + at + SESSION_ID_LEN;
    return true;
}

#ifndef EXPANCE_HOST_TEST
bool auth_find(const char *entry, const uint8_t **id, const uint8_t **key)
{
    char name[9];
    uint8_t h;
    bool ok;

    auth_varname(name, entry);
    h = ti_Open(name, "r");
    if (!h)
        return false;
    ok = auth_parse((const uint8_t *)ti_GetDataPtr(h), ti_GetSize(h), entry, id, key);
    ti_Close(h);
    return ok;
}

bool auth_store(const char *entry, const uint8_t *id, const uint8_t *key)
{
    static uint8_t rec[AUTH_REC_MAX];    /* static: not on the small stack */
    uint8_t n = auth_encode(rec, entry, id, key);
    char name[9];
    uint8_t h;
    bool ok;

    if (!n)
        return false;
    auth_varname(name, entry);
    h = ti_Open(name, "w");
    ok = h && ti_Write(rec, n, 1, h) == 1;
    if (ok)
        ti_SetArchiveStatus(true, h);        /* survives a RAM clear */
    if (h)
        ti_Close(h);
    memset(rec, 0, sizeof rec);              /* no stray copy of the key */
    if (!ok)
        ti_Delete(name);                     /* no half-written record */
    return ok;
}

void auth_forget(const char *entry)
{
    char name[9];
    auth_varname(name, entry);
    ti_Delete(name);
}

bool auth_prove(const char *entry, const uint8_t *nonce, const char *name,
                uint8_t *mac)
{
    static struct tls_hmac_context ctx;      /* static: not on the small stack */
    uint8_t msg[PROOF_MSG_MAX];
    const uint8_t *id, *key;
    uint8_t n;
    bool ok;

    if (!auth_find(entry, &id, &key))
        return false;
    n = proto_proof_msg(msg, nonce, id, name);
    ok = n && tls_hmac_context_init(&ctx, TLS_HASH_SHA256, key, SESSION_KEY_LEN);
    if (ok) {
        tls_hmac_update(&ctx, msg, n);
        tls_hmac_digest(&ctx, mac);
    }
    tls_hmac_clear(&ctx);                    /* the key-derived state */
    return ok;
}
#endif
