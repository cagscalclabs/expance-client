#ifndef EXPANCE_AUTH_H
#define EXPANCE_AUTH_H

/*
 * Saved sign-in (protocol 1.14): the session ID and key a server sent in
 * TOKENS after a sign-in with the code. The next HELLO to that server names
 * the ID; the server answers CHALLENGE and auth_prove answers it with an
 * HMAC of the key, so the key itself crosses the wire only once. One
 * archived AppVar per server, "EXPA" + 4 hex digits of a hash of its
 * "host:port" save entry.
 *
 * Layout: the magic "ExpanCEAUT2" (11 bytes), u8 n + n bytes of the entry
 * (checked on read: a hash collision is just no saved sign-in),
 * SESSION_ID_LEN bytes ID, SESSION_KEY_LEN bytes key. (1.9-1.13 records,
 * "ExpanCEAUTH", are ignored: those servers' tokens no longer sign in.)
 *
 * The key is a secret: never drawn on screen or sent. Forgetting a server
 * deletes its AppVar.
 */

#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

#define AUTH_MAGIC     "ExpanCEAUT2"
#define AUTH_MAGIC_LEN 11
#define AUTH_REC_MAX   (AUTH_MAGIC_LEN + 1 + 64 + SESSION_ID_LEN + SESSION_KEY_LEN)

/* The AppVar name for a save entry (out: 9 bytes, NUL-terminated). */
void auth_varname(char *out, const char *entry);
/* The whole record (buf: AUTH_REC_MAX); 0 if the entry is too long. */
uint8_t auth_encode(uint8_t *buf, const char *entry, const uint8_t *id,
                    const uint8_t *key);
/* Parse an AppVar body for `entry`: the pointers go into p. */
bool auth_parse(const uint8_t *p, uint16_t size, const char *entry,
                const uint8_t **id, const uint8_t **key);

/* Device only (fileioc, lwIP's HMAC). The pointers of auth_find stay valid
 * until the next variable is written (they point into the archived AppVar). */
bool auth_find(const char *entry, const uint8_t **id, const uint8_t **key);
bool auth_store(const char *entry, const uint8_t *id, const uint8_t *key);
void auth_forget(const char *entry);
/* PROOF's mac (PROOF_LEN bytes) for a CHALLENGE nonce from the server of
 * `entry`, signing in as `name`; false if there is no saved sign-in. */
bool auth_prove(const char *entry, const uint8_t *nonce, const char *name,
                uint8_t *mac);

#endif
