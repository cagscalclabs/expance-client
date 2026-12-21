/*
 * Player assets: the optional AppVar EXPASSET (PROTOCOL.md "Assets").
 *
 *   "ExpanCEASSETS" magic, then TLV entries {u8 tag, u16 len, value}
 *   value[0] = format: 1 wireframe model, 2 texture, 3 solid mesh.
 *   All are uploaded to the server, which renders them into sprites.
 *
 * The AppVar is read in place (RAM or archive); nothing is copied.
 */
#ifndef EXPANCE_ASSETS_H
#define EXPANCE_ASSETS_H

#include <stdbool.h>
#include <stdint.h>

#define ASSETS_APPVAR "EXPASSET"
#define ASSETS_MAGIC  "ExpanCEASSETS"

/* Find and index the AppVar. Returns the number of usable assets (0 if
 * there is none). Safe to call again. */
uint8_t assets_load(void);
uint8_t assets_count(void);
/* Entries skipped: malformed, or a tag players cannot customise. */
uint8_t assets_rejected(void);

/* Send ASSET_MANIFEST, then every asset as ASSET chunks. Call once per
 * session, after WELCOME. Returns false if the connection failed meanwhile. */
bool assets_send(void);

#endif
