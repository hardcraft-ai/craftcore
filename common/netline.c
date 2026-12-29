// SPDX-License-Identifier: Apache-2.0
// The line protocol on a network (netline.h). Received bytes are queued in lwIP's callback and handled from the main
// loop, so that no command runs inside lwIP.
#include "netline.h"

#include <string.h>

#include "craft.h"
#include "id.h"
#include "line.h"
#include "lwip/apps/mdns.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"

static struct tcp_pcb *listener, *client;
static void (*work)(void);
static craft_input_t in;                // not trusted: anyone on the network can open the socket
static struct pbuf *got;                // received and not handled yet; its room in the window is given back after
static uint16_t got_at;
static bool unsent, closing;

static void sink(const void *data, size_t n) {
    const uint8_t *p = data;
    const uint32_t t = craft_ms();
    while (n && client) {
        const size_t room = tcp_sndbuf(client), k = n < room ? n : room;
        const err_t err = k ? tcp_write(client, p, (u16_t)k, TCP_WRITE_FLAG_COPY) : ERR_MEM;
        if (err == ERR_MEM) {           // send what is queued and wait for acknowledgements to free memory
            if (craft_ms() - t > 2000) return;
            tcp_output(client);
            work();
            continue;
        }
        if (err != ERR_OK) return;
        p += k;
        n -= k;
        unsent = true;                  // no tcp_output here: the pieces of one reply share a segment
    }
}

static void forget(void) {
    if (got) pbuf_free(got);
    got = NULL;
    got_at = 0;
    closing = false;
    client = NULL;
}

static void drop(void) {
    struct tcp_pcb *const was = client;
    if (!was) return;
    tcp_recv(was, NULL);
    tcp_err(was, NULL);
    forget();
    if (tcp_close(was) != ERR_OK) tcp_abort(was);
}

static err_t received(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb != client) {
        if (p) pbuf_free(p);
        return ERR_OK;
    }
    if (!p) closing = true;             // the other end is done: what it sent before that is handled first
    else if (got) pbuf_cat(got, p);
    else got = p;
    return ERR_OK;
}

static void failed(void *arg, err_t err) {
    (void)arg;
    (void)err;
    forget();
}

static err_t accepted(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    drop();                             // one client at a time; the newest wins
    client = pcb;
    in.len = 0;
    in.escape = false;
    tcp_nagle_disable(pcb);
    ip_set_option(pcb, SOF_KEEPALIVE);
    tcp_recv(pcb, received);
    tcp_err(pcb, failed);
    return ERR_OK;
}

// A datagram "++id", usually sent to the broadcast address, is answered with the ++id line: a client finds every
// device on the network with one packet and no mDNS library.
static void asked(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *from, u16_t port) {
    (void)arg;
    char q[4], line[ID_LINE_MAX];
    const bool ask = p->tot_len >= sizeof q && p->tot_len <= 8 && pbuf_copy_partial(p, q, sizeof q, 0) == sizeof q
                  && !memcmp(q, "++id", 4);
    pbuf_free(p);
    if (!ask) return;
    const int n = id_line(line, sizeof line);
    struct pbuf *const r = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (!r) return;
    memcpy(r->payload, line, (size_t)n);
    udp_sendto(pcb, r, from, port);
    pbuf_free(r);
}

void netline_start(struct netif *netif, void (*moves)(void)) {
    work = moves;
    in.sink = sink;
    struct tcp_pcb *const pcb = tcp_new();
    if (pcb && tcp_bind(pcb, IP_ANY_TYPE, NETLINE_PORT) == ERR_OK && (listener = tcp_listen_with_backlog(pcb, 1))) {
        tcp_accept(listener, accepted);
    }
    struct udp_pcb *const u = udp_new();
    if (u && udp_bind(u, IP_ANY_TYPE, NETLINE_PORT) == ERR_OK) udp_recv(u, asked, NULL);
    mdns_resp_init();
    mdns_resp_add_netif(netif, id_name());
    if (craft_device()->service) {
        mdns_resp_add_service(netif, id_name(), craft_device()->service, DNSSD_PROTO_TCP, NETLINE_PORT, NULL, NULL);
    }
}

void netline_poll(void) {
    while (got) {                       // a command may take time, and lwIP may close the socket meanwhile
        const uint8_t c = pbuf_get_at(got, got_at);
        if (++got_at == got->len) {
            struct pbuf *const done = got;
            if (done->next) pbuf_ref(done->next);       // the rest of the chain stays
            got = done->next;
            got_at = 0;
            if (client) tcp_recved(client, done->len);
            pbuf_free(done);
        }
        craft_feed(&in, c);
    }
    if (client && unsent) tcp_output(client);
    unsent = false;
    if (client && closing) drop();
}

bool netline_client(void) { return client != NULL; }
