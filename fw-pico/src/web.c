// SPDX-License-Identifier: Apache-2.0
// http://NAME.local/ serves craftcore's console (console/index.html, gzipped into the image at build time), and
// ws://NAME.local/ws is a line link like the TCP socket: lines in, replies out, one client at a time, the newest wins.
// Nothing that changes the device itself is accepted on it (craft_trusted() is false), as on the TCP socket.
#include "web.h"

#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "craft_page.h"     // craft_page_gz[], generated from console/index.html
#include "line.h"
#include "lwip/tcp.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"

#define WEB_PORT 80
#define MAX_CONN 4

typedef struct {
    struct tcp_pcb *pcb;
    char req[768];          // the request head, up to the empty line
    size_t req_len;
    const uint8_t *body;    // what is left of the page to send
    size_t body_left;
} conn_t;

static struct tcp_pcb *listener;
static conn_t conns[MAX_CONN];

// The WebSocket client: frames are taken apart in the receive callback, their payload queued for the main loop
static struct tcp_pcb *ws;
static uint8_t ws_rx[1024];
static volatile size_t ws_head, ws_tail;
static craft_input_t ws_in;
static uint8_t frame[8 + 125];      // a frame's head (and its payload of up to 125 bytes) still coming in pieces
static size_t frame_len;
static bool ws_unsent;

static void conn_close(conn_t *c) {
    if (!c->pcb) return;
    tcp_arg(c->pcb, NULL);
    tcp_recv(c->pcb, NULL);
    tcp_sent(c->pcb, NULL);
    tcp_err(c->pcb, NULL);
    if (tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
    c->pcb = NULL;
}

static void ws_drop(void) {
    if (!ws) return;
    tcp_arg(ws, NULL);
    tcp_recv(ws, NULL);
    tcp_err(ws, NULL);
    if (tcp_close(ws) != ERR_OK) tcp_abort(ws);
    ws = NULL;
}

// ---- the page ----

static void send_body(conn_t *c) {
    while (c->body_left) {
        size_t room = tcp_sndbuf(c->pcb);
        size_t k = c->body_left < room ? c->body_left : room;
        if (k > TCP_MSS) k = TCP_MSS;
        if (!k || tcp_write(c->pcb, c->body, (u16_t)k, 0) != ERR_OK) break;    // the page is in flash: no copy
        c->body += k;
        c->body_left -= k;
    }
    tcp_output(c->pcb);
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {
    conn_t *c = arg;
    if (c->body_left) send_body(c);
    else if (!tcp_sndqueuelen(pcb)) conn_close(c);
    return ERR_OK;
}

static void reply(conn_t *c, const char *status, const char *headers, const uint8_t *body, size_t n) {
    char head[256];
    int k = snprintf(head, sizeof head, "HTTP/1.1 %s\r\n%sContent-Length: %u\r\nConnection: close\r\n\r\n", status, headers, (unsigned)n);
    tcp_write(c->pcb, head, (u16_t)k, TCP_WRITE_FLAG_COPY);
    c->body = body;
    c->body_left = n;
    tcp_sent(c->pcb, on_sent);
    send_body(c);
}

// ---- WebSocket ----

static void ws_frame_out(const void *data, size_t n) {
    // One binary frame per piece of output; the console joins them into lines
    const uint8_t *p = data;
    absolute_time_t deadline = make_timeout_time_ms(2000);
    while (n && ws) {
        size_t k = n > 1024 ? 1024 : n;
        uint8_t h[4] = { 0x82, 0 };
        size_t hn = 2;
        if (k < 126) h[1] = (uint8_t)k;
        else { h[1] = 126; h[2] = (uint8_t)(k >> 8); h[3] = (uint8_t)k; hn = 4; }
        if (tcp_sndbuf(ws) < hn + k) {          // wait for acknowledgements to free room
            if (time_reached(deadline)) return;
            tcp_output(ws);
            cyw43_arch_poll();
            continue;
        }
        if (tcp_write(ws, h, (u16_t)hn, TCP_WRITE_FLAG_COPY | TCP_WRITE_FLAG_MORE) != ERR_OK) return;
        if (tcp_write(ws, p, (u16_t)k, TCP_WRITE_FLAG_COPY) != ERR_OK) return;
        p += k;
        n -= k;
        ws_unsent = true;
    }
}

static void ws_control(uint8_t op, const uint8_t *payload, size_t n) {
    if (!ws) return;
    uint8_t h[2] = { (uint8_t)(0x80 | op), (uint8_t)n };
    tcp_write(ws, h, 2, TCP_WRITE_FLAG_COPY);
    if (n) tcp_write(ws, payload, (u16_t)n, TCP_WRITE_FLAG_COPY);
    tcp_output(ws);
}

// Takes complete frames out of `frame`; returns false when the client is to be dropped.
static bool ws_frames(void) {
    for (;;) {
        if (frame_len < 2) return true;
        uint8_t op = frame[0] & 0x0f;
        bool masked = frame[1] & 0x80;
        size_t n = frame[1] & 0x7f, head = 2;
        if (!masked || n > 125) return false;    // a browser masks every frame; lines are short
        head += 4;
        if (frame_len < head + n) return true;
        const uint8_t *mask = frame + 2;
        uint8_t payload[125];
        for (size_t i = 0; i < n; i++) payload[i] = frame[head + i] ^ mask[i & 3];
        if (op == 0x8) { ws_control(0x8, NULL, 0); return false; }
        if (op == 0x9) ws_control(0xA, payload, n);
        else if (op == 0x1 || op == 0x2 || op == 0x0) {
            for (size_t i = 0; i < n; i++) {
                size_t next = (ws_head + 1) % sizeof ws_rx;
                if (next == ws_tail) break;
                ws_rx[ws_head] = payload[i];
                ws_head = next;
            }
        }
        memmove(frame, frame + head + n, frame_len - head - n);
        frame_len -= head + n;
    }
}

static err_t ws_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    if (!p) { ws_drop(); return ERR_OK; }
    for (struct pbuf *q = p; q; q = q->next) {
        const uint8_t *d = q->payload;
        for (u16_t i = 0; i < q->len; i++) {
            if (frame_len == sizeof frame) { pbuf_free(p); ws_drop(); return ERR_ABRT; }
            frame[frame_len++] = d[i];
            if (frame_len >= 2 && !ws_frames()) { tcp_recved(pcb, p->tot_len); pbuf_free(p); ws_drop(); return ERR_OK; }
        }
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void ws_err(void *arg, err_t err) { ws = NULL; }

static bool header(const char *req, const char *name, char *out, size_t n) {
    // case-insensitive "\r\nName: value"
    size_t ln = strlen(name);
    for (const char *s = strstr(req, "\r\n"); s; s = strstr(s + 2, "\r\n")) {
        if (strncasecmp(s + 2, name, ln) == 0 && s[2 + ln] == ':') {
            const char *v = s + 3 + ln;
            while (*v == ' ') v++;
            size_t k = strcspn(v, "\r\n");
            if (k >= n) k = n - 1;
            memcpy(out, v, k);
            out[k] = 0;
            return true;
        }
    }
    return false;
}

static void upgrade(conn_t *c, const char *key) {
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char both[64 + sizeof guid];
    snprintf(both, sizeof both, "%s%s", key, guid);
    uint8_t sha[20];
    mbedtls_sha1((const uint8_t *)both, strlen(both), sha);
    uint8_t accept[32];
    size_t an = 0;
    mbedtls_base64_encode(accept, sizeof accept, &an, sha, sizeof sha);
    char head[192];
    int k = snprintf(head, sizeof head, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: %.*s\r\n\r\n", (int)an, accept);
    ws_drop();                              // one client at a time; the newest wins
    ws = c->pcb;
    c->pcb = NULL;                          // the connection is the WebSocket's now
    tcp_arg(ws, NULL);
    tcp_sent(ws, NULL);
    tcp_recv(ws, ws_recv);
    tcp_err(ws, ws_err);
    tcp_nagle_disable(ws);
    ws_head = ws_tail = 0;
    frame_len = 0;
    ws_in.len = 0;
    ws_in.escape = false;
    tcp_write(ws, head, (u16_t)k, TCP_WRITE_FLAG_COPY);
    tcp_output(ws);
}

// ---- requests ----

static void request(conn_t *c) {
    char method[8] = "", path[64] = "", key[64];
    sscanf(c->req, "%7s %63s", method, path);
    if (strcmp(method, "GET")) {
        reply(c, "405 Method Not Allowed", "", NULL, 0);
    } else if (!strcmp(path, "/ws") && header(c->req, "Sec-WebSocket-Key", key, sizeof key)) {
        upgrade(c, key);
    } else if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
        reply(c, "200 OK", "Content-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\nCache-Control: no-cache\r\n",
              craft_page_gz, sizeof craft_page_gz);
    } else {
        reply(c, "404 Not Found", "", NULL, 0);
    }
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    conn_t *c = arg;
    if (!p) { conn_close(c); return ERR_OK; }
    size_t room = sizeof c->req - 1 - c->req_len;
    size_t k = p->tot_len < room ? p->tot_len : room;
    pbuf_copy_partial(p, c->req + c->req_len, (u16_t)k, 0);
    c->req_len += k;
    c->req[c->req_len] = 0;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    if (strstr(c->req, "\r\n\r\n")) {
        tcp_recv(pcb, NULL);                // the rest of the connection's input is not read
        request(c);
    } else if (c->req_len == sizeof c->req - 1) {
        conn_close(c);
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) { if (arg) ((conn_t *)arg)->pcb = NULL; }

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || !pcb) return ERR_VAL;
    conn_t *c = NULL;
    for (int i = 0; i < MAX_CONN && !c; i++) if (!conns[i].pcb) c = &conns[i];
    if (!c) { tcp_abort(pcb); return ERR_ABRT; }
    memset(c, 0, sizeof *c);
    c->pcb = pcb;
    tcp_arg(pcb, c);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    return ERR_OK;
}

void web_start(void) {
    if (listener) return;
    ws_in.sink = ws_frame_out;
    ws_in.trusted = false;
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, WEB_PORT) != ERR_OK) return;
    listener = tcp_listen_with_backlog(pcb, MAX_CONN);
    tcp_accept(listener, on_accept);
}

void web_poll(void) {
    while (ws_tail != ws_head) {
        uint8_t c = ws_rx[ws_tail];
        ws_tail = (ws_tail + 1) % sizeof ws_rx;
        craft_feed(&ws_in, c);
    }
    if (ws_unsent) {
        ws_unsent = false;
        if (ws) tcp_output(ws);
    }
}
