#ifndef EXPANCE_AUTH_H
#define EXPANCE_AUTH_H

/*
 * Saved sign-in (protocol 1.9): the TOKENS a server sent after a sign-in,
 * sent back in the next HELLO to that server. One archived AppVar per
 * server, "EXPA" + 4 hex digits of a hash of its "host:port" save entry.
 *
 * Layout: the magic "ExpanCEAUTH" (11 bytes), u8 n + n bytes of the entry
 * (checked on read: a hash collision is just no tokens), SESSION_TOKEN_LEN
 * bytes session token, u16 rlen + rlen bytes refresh token.
 *
 * The tokens are secrets: never drawn on screen. Forgetting a server
 * deletes its AppVar.
 */

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define AUTH_MAGIC     "ExpanCEAUTH"
#define AUTH_MAGIC_LEN 11
#define AUTH_HEAD_MAX  (AUTH_MAGIC_LEN + 1 + 64 + SESSION_TOKEN_LEN + 2)

/* The AppVar name for a save entry (out: 9 bytes, NUL-terminated). */
void auth_varname(char *out, const char *entry);
/* Everything before the refresh token's bytes (buf: AUTH_HEAD_MAX); 0 if
 * the entry is too long. */
uint8_t auth_encode_head(uint8_t *buf, const char *entry, const uint8_t *session,
                         uint16_t rlen);
/* Parse an AppVar body for `entry`: the pointers go into p. */
bool auth_parse(const uint8_t *p, uint16_t size, const char *entry,
                const uint8_t **session, const uint8_t **refresh, uint16_t *rlen);

/* Device only (fileioc). The pointers of auth_find stay valid until the
 * next variable is written (they point into the archived AppVar). */
bool auth_find(const char *entry, const uint8_t **session, const uint8_t **refresh,
               uint16_t *rlen);
bool auth_store(const char *entry, const uint8_t *session, const uint8_t *refresh,
                uint16_t rlen);
void auth_forget(const char *entry);

#endif
