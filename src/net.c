#include "net.h"
#include "proto.h"
#include "util.h"

#include <stddef.h>
#include <string.h>

#include <lwip.h>

/* Inactivity watchdog for service wait / DNS / TCP connect (ms). It stops
 * once connected; the session layer enforces the 10 s server silence rule. */
#define NET_CONNECT_TIMEOUT_MS 30000u

#define RX_RING_SIZE 2048u /* power of two, > PROTO_MAX_FRAME */
#define RX_RING_MASK (RX_RING_SIZE - 1u)
#define TX_QUEUE_SIZE 128u
#define NET_BIG_TIMEOUT_MS 3000u /* net_send_big: give up after this */

static struct lwip_socket *sock;
static bool stack_running;
static net_state_t state = NET_OFF;
static const char *error_text = "";

static uint8_t rx_ring[RX_RING_SIZE];
static uint16_t rx_head; /* write index */
static uint16_t rx_tail; /* read index */
static uint8_t frame_buf[PROTO_MAX_LEN];

static bool rx_full;     /* the last pump stopped because the ring was full */
static uint8_t tx_queue[TX_QUEUE_SIZE];
static uint8_t tx_len;

static char ip_text[16];
#ifdef EXPANCE_PROBE
static uint32_t probe_rx;
uint32_t net_probe_rx(void) { return probe_rx; }
unsigned net_probe_tx(void) { return tx_len; }
#endif

/* ---- stack lifecycle ------------------------------------------------ */

bool net_stack_start(void)
{
    if (stack_running)
        return true;
    if (!lwip_start()) {
        error_text = "lwIP start failed (lwIP installed?)";
        return false;
    }
    if (!lwip_network_up()) {
        switch (lwip_start_last_error()) {
        case 2:  error_text = "No USB network adapter"; break;
        default: error_text = "lwIP network bring-up failed"; break;
        }
        lwip_stop();
        return false;
    }
    stack_running = true;
    return true;
}

void net_stack_stop(void)
{
    if (sock)
        net_close(false);
    if (stack_running) {
        stack_running = false;
        lwip_stop();
    }
}

bool net_stack_running(void)
{
    return stack_running;
}

/* ---- helpers -------------------------------------------------------- */

static uint16_t rx_used(void)
{
    return (uint16_t)((rx_head - rx_tail) & RX_RING_MASK);
}

static uint8_t rx_peek(uint16_t offset)
{
    return rx_ring[(rx_tail + offset) & RX_RING_MASK];
}

static const char *lwip_err_text(lwip_error_t err)
{
    switch (err) {
    case LWIP_ERR_NETIF:    return "No network interface";
    case LWIP_ERR_DNS:      return "Host name lookup failed";
    case LWIP_ERR_CONNECT:  return "Connection refused";
    case LWIP_ERR_SERVICES: return "Network timeout (DHCP/DNS)";
    case LWIP_ERR_MEM:      return "Out of memory";
    case LWIP_ERR_CLOSED:   return "Connection closed";
    default:                return "Connection failed";
    }
}

static void flush_tx(void)
{
    lwip_error_t err;

    if (!tx_len || !sock || state != NET_CONNECTED)
        return;
    err = lwip_socket_write(sock, tx_queue, tx_len);
    if (err == LWIP_OK)
        tx_len = 0;
    else if (err != LWIP_ERR_MEM) /* ERR_MEM: retry on the next pump */
        net_fail(lwip_err_text(err));
}

static void update_state(void)
{
    lwip_status_t st;

    if (!sock || state == NET_FAILED || state == NET_CLOSED)
        return;
    st = lwip_socket_status(sock);
    switch (st) {
    case LWIP_STATUS_INIT:
    case LWIP_STATUS_WAITING_SERVICES:
        state = NET_WAITING;
        break;
    case LWIP_STATUS_RESOLVING:
        state = NET_RESOLVING;
        break;
    case LWIP_STATUS_CONNECTING:
        state = NET_CONNECTING;
        break;
    case LWIP_STATUS_CONNECTED:
    case LWIP_STATUS_CLOSING:
        state = NET_CONNECTED;
        break;
    case LWIP_STATUS_CLOSED:
        state = NET_CLOSED;
        error_text = "Server closed the connection";
        break;
    case LWIP_STATUS_RESET:
        state = NET_CLOSED;
        error_text = "Connection reset by server";
        break;
    default:
        state = NET_FAILED;
        error_text = lwip_err_text(lwip_socket_last_error(sock));
        break;
    }
}

/* ---- connection ----------------------------------------------------- */

bool net_open(const char *host, uint16_t port)
{
    lwip_error_t err;

    if (!stack_running) {
        error_text = "Network stack not running";
        return false;
    }
    if (sock)
        net_close(false);
    rx_head = rx_tail = 0;
    tx_len = 0;
    error_text = "";

    sock = lwip_socket_create(LWIP_SOCKET_TCP, LWIP_NETIF_EXT, NULL,
                              NET_CONNECT_TIMEOUT_MS);
    if (!sock) {
        state = NET_FAILED;
        error_text = "Socket create failed";
        return false;
    }
    err = lwip_socket_connect(sock, host, port);
    if (err != LWIP_OK) {
        state = NET_FAILED;
        error_text = lwip_err_text(err);
        lwip_socket_destroy(sock);
        sock = NULL;
        return false;
    }
    state = NET_WAITING;
    return true;
}

static uint32_t pumped_ms;       /* when net_pump last ran */

bool net_pump_due(uint32_t ms)
{
    return stack_running && lwip_now_ms() - pumped_ms >= ms;
}

uint16_t net_pump(void)
{
    uint16_t total = 0;

#ifdef EXPANCE_PROBE
    uint32_t t0 = probe_ticks(), t1, ts = t0;
#define PT_LAP(i) do { t1 = probe_ticks(); probe_tk[i] += t1 - ts; probe_n[i]++; ts = t1; } while (0)
#else
#define PT_LAP(i) do { } while (0)
#endif
    if (!stack_running)
        return 0;
    lwip_service_events();
    PT_LAP(PT_SVC);
    if (!sock)
        return 0;
    update_state();
    PT_LAP(PT_STATE);
    rx_full = false;

    /* Pull everything the ring can take. Data queued before a peer close
     * (e.g. REJECT) is still readable after the status turns CLOSED. */
    for (;;) {
        uint16_t free_bytes = (uint16_t)(RX_RING_SIZE - 1u - rx_used());
        uint16_t contiguous = (uint16_t)(RX_RING_SIZE - rx_head);
        size_t got;

        if (!free_bytes) {
            rx_full = true;
            break;
        }
        if (contiguous > free_bytes)
            contiguous = free_bytes;
        got = lwip_socket_read(sock, rx_ring + rx_head, contiguous);
        if (!got)
            break;
        rx_head = (uint16_t)((rx_head + got) & RX_RING_MASK);
        total = (uint16_t)(total + got);
#ifdef EXPANCE_PROBE
        probe_rx += got;
#endif
    }
    PT_LAP(PT_READ);
    flush_tx();
    PT_LAP(PT_TX);
#ifdef EXPANCE_PROBE
    probe_tk[total ? PT_BUSY : PT_IDLE] += ts - t0;
    probe_n[total ? PT_BUSY : PT_IDLE]++;
#endif
#undef PT_LAP
    pumped_ms = lwip_now_ms();
    return total;
}

net_frame_result_t net_next_frame(uint8_t *type, const uint8_t **payload,
                                  uint16_t *len)
{
    uint16_t avail = rx_used();
    uint16_t flen, i;

    if (avail < PROTO_HDR_LEN)
        return NET_FRAME_NONE;
    flen = (uint16_t)(rx_peek(0) | ((uint16_t)rx_peek(1) << 8));
    if (flen == 0 || flen > PROTO_MAX_LEN)
        return NET_FRAME_ERROR;
    if (avail < (uint16_t)(PROTO_HDR_LEN + flen))
        return NET_FRAME_NONE;

    /* Borrow contiguous bytes until the next pump. Only wrapped frames
     * need a linear copy for the decoder. */
    const uint8_t *frame;
    i = (uint16_t)((rx_tail + PROTO_HDR_LEN) & RX_RING_MASK);
    if ((uint16_t)(RX_RING_SIZE - i) >= flen) {
        frame = rx_ring + i;
    } else {
        uint16_t first = (uint16_t)(RX_RING_SIZE - i);
        memcpy(frame_buf, rx_ring + i, first);
        memcpy(frame_buf + first, rx_ring, (uint16_t)(flen - first));
        frame = frame_buf;
    }
    rx_tail = (uint16_t)((rx_tail + PROTO_HDR_LEN + flen) & RX_RING_MASK);

    *type = frame[0];
    *payload = frame + 1;
    *len = (uint16_t)(flen - 1u);
    return NET_FRAME_READY;
}

bool net_rx_backlog(void)
{
    return rx_full;
}

bool net_send(const uint8_t *frame, uint8_t len)
{
    if (!sock || state != NET_CONNECTED || !len)
        return false;
    if ((unsigned)tx_len + len > TX_QUEUE_SIZE)
        flush_tx();
    if ((unsigned)tx_len + len > TX_QUEUE_SIZE) {
        /* Backed up: drop this frame (INPUT is resent on change and on the
         * 2 s keepalive, so the server converges). */
        return false;
    }
    memcpy(tx_queue + tx_len, frame, len);
    tx_len = (uint8_t)(tx_len + len);
    return true;              /* sent by net_flush (or the next net_pump) */
}

void net_flush(void)
{
    flush_tx();
}

/* Write a whole buffer, servicing lwIP while it reports ERR_MEM (send
 * buffer full). False if the connection failed or it timed out. */
static bool write_all(const uint8_t *buf, uint16_t len, uint32_t start)
{
    for (;;) {
        lwip_error_t err;
        if (!sock || state != NET_CONNECTED)
            return false;
        err = lwip_socket_write(sock, buf, len);
        if (err == LWIP_OK)
            return true;
        if (err != LWIP_ERR_MEM) {
            net_fail(lwip_err_text(err));
            return false;
        }
        if (lwip_now_ms() - start >= NET_BIG_TIMEOUT_MS) {
            net_fail("Send timed out");
            return false;
        }
        lwip_service_events();
        update_state();
    }
}

bool net_send_big(const uint8_t *hdr, uint8_t hlen, const uint8_t *body,
                  uint16_t blen)
{
    uint32_t start = lwip_now_ms();

    if (!sock || state != NET_CONNECTED)
        return false;
    /* keep frame order: whatever is queued goes first */
    while (tx_len) {
        if (state != NET_CONNECTED)
            return false;
        if (lwip_now_ms() - start >= NET_BIG_TIMEOUT_MS) {
            net_fail("Send timed out");
            return false;
        }
        lwip_service_events();
        update_state();
        flush_tx();
    }
    return write_all(hdr, hlen, start) && (!blen || write_all(body, blen, start));
}

void net_close(bool graceful)
{
    uint32_t start;

    if (!sock)
        return;
    if (graceful && state == NET_CONNECTED) {
        start = lwip_now_ms();
        while (tx_len && state == NET_CONNECTED &&
               lwip_now_ms() - start < 1000u) {
            lwip_service_events();
            update_state();
            flush_tx();
        }
        lwip_socket_close(sock);
        start = lwip_now_ms();
        while (lwip_socket_is_active(sock) && lwip_now_ms() - start < 2000u)
            lwip_service_events();
    } else {
        lwip_socket_abort(sock);
        lwip_service_events();
    }
    lwip_socket_destroy(sock);
    sock = NULL;
    tx_len = 0;
    rx_head = rx_tail = 0;
    if (state != NET_FAILED && state != NET_CLOSED)
        state = NET_OFF;
}

void net_fail(const char *why)
{
    state = NET_FAILED;
    error_text = why;
}

net_state_t net_state(void)
{
    return state;
}

const char *net_error(void)
{
    return error_text;
}

bool net_link_up(void)
{
    lwip_netif_info_t info;
    return stack_running && lwip_default_netif_info(&info) && info.link_up;
}

const char *net_local_ip(void)
{
    lwip_netif_info_t info;
    char *p = ip_text;
    uint8_t i;

    ip_text[0] = '\0';
    if (!stack_running || !lwip_default_netif_info(&info) || !info.has_ipv4)
        return ip_text;
    for (i = 0; i < 4; i++) {
        unsigned v = info.ipv4_addr[i];
        if (v >= 100) *p++ = (char)('0' + v / 100);
        if (v >= 10) *p++ = (char)('0' + v / 10 % 10);
        *p++ = (char)('0' + v % 10);
        if (i < 3) *p++ = '.';
    }
    *p = '\0';
    return ip_text;
}
