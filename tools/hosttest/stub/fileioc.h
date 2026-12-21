/* Host stub of fileioc for tools/hosttest: AppVars in malloc'd memory.
 * Every reopen moves the data to a fresh block (as the OS may move RAM
 * variables), so code that keeps a stale data pointer fails under ASan or
 * reads garbage. */
#ifndef HOST_FILEIOC_H
#define HOST_FILEIOC_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EOF (-1)
#define SEEK_SET 0

typedef struct { char name[9]; uint8_t *data; size_t size; } host_var_t;
typedef struct { host_var_t *v; size_t pos; int write; } host_handle_t;
static host_var_t host_vars[4];
static host_handle_t host_handles[5];

static host_var_t *host_find(const char *name)
{
    for (int i = 0; i < 4; i++)
        if (host_vars[i].name[0] && !strcmp(host_vars[i].name, name))
            return &host_vars[i];
    return NULL;
}

static inline int ti_Delete(const char *name)
{
    host_var_t *v = host_find(name);
    if (!v) return 0;
    free(v->data);
    memset(v, 0, sizeof *v);
    return 1;
}

static inline uint8_t ti_Open(const char *name, const char *mode)
{
    host_var_t *v;
    if (mode[0] == 'w') {
        ti_Delete(name);
        for (v = host_vars; v < host_vars + 4 && v->name[0]; v++) {}
        if (v == host_vars + 4) return 0;
        strncpy(v->name, name, 8);
        v->data = malloc(1);
        v->size = 0;
    } else if (!(v = host_find(name))) {
        return 0;
    } else {                                /* the OS may have moved it */
        uint8_t *moved = malloc(v->size ? v->size : 1);
        memcpy(moved, v->data, v->size);
        memset(v->data, 0xA5, v->size);
        free(v->data);
        v->data = moved;
    }
    for (int h = 1; h < 5; h++)
        if (!host_handles[h].v) {
            host_handles[h].v = v;
            host_handles[h].pos = 0;
            host_handles[h].write = mode[0] == 'w' || mode[1] == '+';
            return (uint8_t)h;
        }
    return 0;
}

static inline int ti_Close(uint8_t h) { host_handles[h].v = NULL; return 1; }

static inline int ti_Resize(size_t size, uint8_t h)
{
    host_var_t *v = host_handles[h].v;
    if (!v || !host_handles[h].write) return -1;
    free(v->data);
    v->data = malloc(size ? size : 1);
    v->size = size;
    return (int)size;
}

static inline int ti_Seek(int off, unsigned origin, uint8_t h)
{
    (void)origin;
    if (off < 0 || (size_t)off > host_handles[h].v->size) return EOF;
    host_handles[h].pos = (size_t)off;
    return 0;
}

static inline size_t ti_Write(const void *d, size_t size, size_t count, uint8_t h)
{
    host_handle_t *hh = &host_handles[h];
    if (!hh->write || hh->pos + size * count > hh->v->size) return 0;
    memcpy(hh->v->data + hh->pos, d, size * count);
    hh->pos += size * count;
    return count;
}

static inline void *ti_GetDataPtr(uint8_t h) { return host_handles[h].v->data + host_handles[h].pos; }
#endif
