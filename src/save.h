#ifndef EXPANCE_SAVE_H
#define EXPANCE_SAVE_H
/*
 * The game's save (AppVar EXPSAVE, archived): the callsign and up to five
 * servers the player connected to, most recent first.
 *
 * Layout: the ASCII magic "ExpanCESAVE" (11 bytes), then TLV entries
 * { u8 tag, u8 len, len bytes } to the end of the AppVar:
 *   tag 1  version (1 byte, = 1)
 *   tag 2  callsign (1..16 printable chars)
 *   tag 3  server "host:port" (repeated, most recent first, at most 5)
 * Unknown tags are skipped, so later versions can add fields; a bad entry
 * ends the parse (what came before it is kept).
 */
#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define SAVE_APPVAR      "EXPSAVE"
#define SAVE_MAGIC       "ExpanCESAVE"
#define SAVE_MAGIC_LEN   11
#define SAVE_VERSION     1
#define SAVE_TAG_VERSION 1
#define SAVE_TAG_NAME    2
#define SAVE_TAG_SERVER  3
#define SAVE_SERVERS     5
#define SAVE_HOST_MAX    40   /* host name or address */
#define SAVE_SERVER_MAX  (SAVE_HOST_MAX + 6)   /* "host:65535" */

typedef struct {
    char    name[PROTO_NAME_MAX + 1];
    uint8_t nservers;
    char    servers[SAVE_SERVERS][SAVE_SERVER_MAX + 1];
} save_t;

extern save_t save;

/* Read EXPSAVE into `save` (empty if missing or not ours). */
void save_load(void);
/* Parse a save body (host tests); returns the number of servers. */
uint8_t save_parse(const uint8_t *p, uint16_t size, save_t *out);
/* Encode `s` into buf (at least SAVE_MAX_BYTES); returns the length. */
#define SAVE_MAX_BYTES (SAVE_MAGIC_LEN + 3 + 2 + PROTO_NAME_MAX + \
                        SAVE_SERVERS * (2 + SAVE_SERVER_MAX))
uint16_t save_encode(const save_t *s, uint8_t *buf);
/* Write `save` to EXPSAVE, archiving it if `archive` (slow: a flash
 * write, so not mid-session). Returns false if it could not. */
bool save_store(bool archive);

/* Put "host:port" first in the server list (dropping a duplicate or the
 * oldest) and remember the callsign. Does not write. */
/* "host:port", as the server list keeps it (out: SAVE_SERVER_MAX + 1). */
void save_entry(char *out, const char *host, uint16_t port);
void save_remember(save_t *s, const char *host, uint16_t port, const char *name);
/* Remove server i from the list. */
void save_forget(save_t *s, uint8_t i);
/* Split "host:port" entry i into host (SAVE_HOST_MAX + 1) and port. */
bool save_server(const save_t *s, uint8_t i, char *host, uint16_t *port);

#endif
