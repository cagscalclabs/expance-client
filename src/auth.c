#include "auth.h"

#include <string.h>

#ifndef EXPANCE_HOST_TEST
#include <fileioc.h>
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

uint8_t auth_encode_head(uint8_t *buf, const char *entry, const uint8_t *session,
                         uint16_t rlen)
{
    size_t n = strlen(entry);
    uint8_t *b = buf;

    if (!n || n > 64 || rlen > REFRESH_MAX)
        return 0;
    memcpy(b, AUTH_MAGIC, AUTH_MAGIC_LEN);
    b += AUTH_MAGIC_LEN;
    *b++ = (uint8_t)n;
    memcpy(b, entry, n);
    b += n;
    memcpy(b, session, SESSION_TOKEN_LEN);
    b += SESSION_TOKEN_LEN;
    *b++ = (uint8_t)(rlen & 0xFF);
    *b++ = (uint8_t)(rlen >> 8);
    return (uint8_t)(b - buf);
}

bool auth_parse(const uint8_t *p, uint16_t size, const char *entry,
                const uint8_t **session, const uint8_t **refresh, uint16_t *rlen)
{
    size_t n = strlen(entry);
    uint16_t at = AUTH_MAGIC_LEN + 1u, len;

    if (!p || size < at || memcmp(p, AUTH_MAGIC, AUTH_MAGIC_LEN) != 0)
        return false;
    if (p[AUTH_MAGIC_LEN] != n || (uint16_t)(size - at) < n + SESSION_TOKEN_LEN + 2u
        || memcmp(p + at, entry, n) != 0)
        return false;                        /* another server's (hash collision) */
    at = (uint16_t)(at + n + SESSION_TOKEN_LEN);
    len = (uint16_t)(p[at] | ((uint16_t)p[at + 1] << 8));
    at = (uint16_t)(at + 2u);
    if (len > (uint16_t)(size - at) || !proto_refresh_ok(p + at, len))
        return false;
    *session = p + at - 2 - SESSION_TOKEN_LEN;
    *refresh = p + at;
    *rlen = len;
    return true;
}

#ifndef EXPANCE_HOST_TEST
bool auth_find(const char *entry, const uint8_t **session, const uint8_t **refresh,
               uint16_t *rlen)
{
    char name[9];
    uint8_t h;
    bool ok;

    auth_varname(name, entry);
    h = ti_Open(name, "r");
    if (!h)
        return false;
    ok = auth_parse((const uint8_t *)ti_GetDataPtr(h), ti_GetSize(h), entry,
                    session, refresh, rlen);
    ti_Close(h);
    return ok;
}

bool auth_store(const char *entry, const uint8_t *session, const uint8_t *refresh,
                uint16_t rlen)
{
    static uint8_t head[AUTH_HEAD_MAX];   /* static: not on the small stack */
    uint8_t n = auth_encode_head(head, entry, session, rlen);
    char name[9];
    uint8_t h;
    bool ok;

    if (!n)
        return false;
    auth_varname(name, entry);
    h = ti_Open(name, "w");
    if (!h)
        return false;
    ok = ti_Write(head, n, 1, h) == 1 && (!rlen || ti_Write(refresh, rlen, 1, h) == 1);
    if (ok)
        ti_SetArchiveStatus(true, h);        /* survives a RAM clear */
    ti_Close(h);
    if (!ok)
        ti_Delete(name);                     /* no half-written tokens */
    return ok;
}

void auth_forget(const char *entry)
{
    char name[9];
    auth_varname(name, entry);
    ti_Delete(name);
}
#endif
