#include "save.h"
#include "util.h"

#include <string.h>

#ifndef EXPANCE_HOST_TEST
#include <fileioc.h>
#endif

save_t save;

static bool text_ok(const uint8_t *v, uint8_t n)
{
    uint8_t i;
    for (i = 0; i < n; i++)
        if (!proto_char_ok((char)v[i]))
            return false;
    return true;
}

uint8_t save_parse(const uint8_t *p, uint16_t size, save_t *out)
{
    uint16_t pos = SAVE_MAGIC_LEN;

    memset(out, 0, sizeof *out);
    if (!p || size < SAVE_MAGIC_LEN || memcmp(p, SAVE_MAGIC, SAVE_MAGIC_LEN) != 0)
        return 0;
    while ((uint16_t)(size - pos) >= 2u) {
        uint8_t tag = p[pos], len = p[pos + 1];
        const uint8_t *v = p + pos + 2;
        if (len > (uint16_t)(size - pos - 2u))
            break;                                   /* truncated */
        pos = (uint16_t)(pos + 2u + len);
        if (tag == SAVE_TAG_NAME) {
            if (!len || len > PROTO_NAME_MAX || !text_ok(v, len))
                break;
            memcpy(out->name, v, len);
            out->name[len] = '\0';
        } else if (tag == SAVE_TAG_SERVER) {
            if (!len || len > SAVE_SERVER_MAX || !text_ok(v, len))
                break;
            if (out->nservers < SAVE_SERVERS) {
                char *d = out->servers[out->nservers++];
                memcpy(d, v, len);
                d[len] = '\0';
            }
        } else if (tag == SAVE_TAG_VERSION) {
            if (len != 1)
                break;
        }
        /* other tags: a later version's, skipped */
    }
    return out->nservers;
}

static uint8_t *put(uint8_t *b, uint8_t tag, const void *v, uint8_t len)
{
    *b++ = tag;
    *b++ = len;
    memcpy(b, v, len);
    return b + len;
}

uint16_t save_encode(const save_t *s, uint8_t *buf)
{
    uint8_t *b = buf, i, ver = SAVE_VERSION;
    memcpy(b, SAVE_MAGIC, SAVE_MAGIC_LEN);
    b += SAVE_MAGIC_LEN;
    b = put(b, SAVE_TAG_VERSION, &ver, 1);
    if (s->name[0])
        b = put(b, SAVE_TAG_NAME, s->name, (uint8_t)strlen(s->name));
    for (i = 0; i < s->nservers && i < SAVE_SERVERS; i++)
        b = put(b, SAVE_TAG_SERVER, s->servers[i], (uint8_t)strlen(s->servers[i]));
    return (uint16_t)(b - buf);
}

void save_entry(char *out, const char *host, uint16_t port)
{
    size_t n = strlen(host);
    if (n > SAVE_HOST_MAX)
        n = SAVE_HOST_MAX;
    memcpy(out, host, n);
    out += n;
    *out++ = ':';
    out = fmt_u32(out, port);
    *out = '\0';
}

void save_remember(save_t *s, const char *host, uint16_t port, const char *name)
{
    char entry[SAVE_SERVER_MAX + 1];
    size_t n;
    uint8_t i, keep;

    save_entry(entry, host, port);
    /* drop a duplicate, else the oldest when full; shift the rest down */
    for (keep = 0; keep < s->nservers; keep++)
        if (!strcmp(s->servers[keep], entry))
            break;
    if (keep == s->nservers)
        keep = s->nservers < SAVE_SERVERS ? s->nservers++ : (uint8_t)(SAVE_SERVERS - 1);
    for (i = keep; i > 0; i--)
        memcpy(s->servers[i], s->servers[i - 1], sizeof s->servers[i]);
    memcpy(s->servers[0], entry, sizeof entry);
    if (name && name[0]) {
        n = strlen(name);
        if (n > PROTO_NAME_MAX)
            n = PROTO_NAME_MAX;
        memcpy(s->name, name, n);
        s->name[n] = '\0';
    }
}

void save_forget(save_t *s, uint8_t i)
{
    if (i >= s->nservers)
        return;
    for (; i + 1 < s->nservers; i++)
        memcpy(s->servers[i], s->servers[i + 1], sizeof s->servers[i]);
    s->nservers--;
    s->servers[s->nservers][0] = '\0';
}

bool save_server(const save_t *s, uint8_t i, char *host, uint16_t *port)
{
    const char *e, *colon;
    uint32_t v = 0;
    size_t n;

    if (i >= s->nservers)
        return false;
    e = s->servers[i];
    colon = strrchr(e, ':');
    if (!colon || colon == e || !colon[1])
        return false;
    n = (size_t)(colon - e);
    if (n > SAVE_HOST_MAX)
        return false;
    for (const char *d = colon + 1; *d; d++) {
        if (*d < '0' || *d > '9')
            return false;
        v = v * 10u + (uint32_t)(*d - '0');
        if (v > 65535u)
            return false;
    }
    if (!v)
        return false;
    memcpy(host, e, n);
    host[n] = '\0';
    *port = (uint16_t)v;
    return true;
}

#ifndef EXPANCE_HOST_TEST
void save_load(void)
{
    uint8_t h = ti_Open(SAVE_APPVAR, "r");
    if (!h) {
        memset(&save, 0, sizeof save);
        return;
    }
    save_parse((const uint8_t *)ti_GetDataPtr(h), ti_GetSize(h), &save);
    ti_Close(h);
}

bool save_store(bool archive)
{
    static uint8_t buf[SAVE_MAX_BYTES];   /* static: not on the small stack */
    uint16_t n = save_encode(&save, buf);
    uint8_t h = ti_Open(SAVE_APPVAR, "w");
    bool ok;

    if (!h)
        return false;
    ok = ti_Write(buf, n, 1, h) == 1;
    if (ok && archive)
        ti_SetArchiveStatus(true, h);   /* survives a RAM clear */
    ti_Close(h);
    return ok;
}
#endif
