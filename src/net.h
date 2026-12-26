/*
 * ExpanCE networking: lwIP-CE socket lifecycle, RX ring + frame
 * reassembly per PROTOCOL.md framing, and a small TX queue.
 */
#ifndef EXPANCE_NET_H
#define EXPANCE_NET_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    NET_OFF = 0,     /* no socket */
    NET_WAITING,     /* waiting for link / DHCP / DNS */
    NET_RESOLVING,   /* DNS lookup */
    NET_CONNECTING,  /* TCP handshake */
    NET_CONNECTED,   /* ready */
    NET_CLOSED,      /* peer closed or reset */
    NET_FAILED,      /* local error / timeout / protocol error */
} net_state_t;

typedef enum {
    NET_FRAME_NONE = 0,
    NET_FRAME_READY,
    NET_FRAME_ERROR, /* bad length field: connection must be closed */
} net_frame_result_t;

/* Bring up lwIP (lwip_start + lwip_network_up). Idempotent. Draws
 * nothing; on failure net_error() describes why. */
bool net_stack_start(void);
/* lwip_stop(), if the stack was started. Call once at program exit. */
void net_stack_stop(void);
bool net_stack_running(void);

/* Create a TCP socket and start connecting (non-blocking). */
bool net_open(const char *host, uint16_t port);
/* Service lwIP, pull received bytes into the ring, flush queued TX. */
uint16_t net_pump(void);   /* bytes taken into the RX ring */
bool net_pump_due(uint32_t ms); /* on the network, and that long since the last one */
/* True if the last net_pump stopped because the RX ring was full (lwIP
 * may still hold data: worth pumping again once frames are consumed). */
bool net_rx_backlog(void);
/* Pop the next complete frame. *payload points at the bytes after the
 * type and stays valid until the next net_next_frame/net_pump call. */
net_frame_result_t net_next_frame(uint8_t *type, const uint8_t **payload,
                                  uint16_t *len);
/* Queue a complete encoded frame for sending. */
bool net_send(const uint8_t *frame, uint8_t len);
/* Send what net_send queued, in one TCP write: lwIP and the USB link pay per
 * packet, so the main loop flushes once per pass rather than per frame. */
void net_flush(void);
/* Send one large frame (header + body, e.g. an ASSET upload) right away,
 * after anything already queued. Blocks (servicing lwIP) while the TCP send
 * buffer is full, up to a few seconds. */
bool net_send_big(const uint8_t *hdr, uint8_t hlen, const uint8_t *body,
                  uint16_t blen);
/* Close and free the socket. graceful: flush TX then FIN; else abort. */
void net_close(bool graceful);
/* Mark the connection failed with a reason (e.g. protocol violation). */
void net_fail(const char *why);

net_state_t net_state(void);
const char *net_error(void);
/* Calculator IPv4 address as text ("" if none yet). */
const char *net_local_ip(void);
bool net_link_up(void);

#ifdef EXPANCE_PROBE
uint32_t net_probe_rx(void);
unsigned net_probe_tx(void);
#endif

#endif
