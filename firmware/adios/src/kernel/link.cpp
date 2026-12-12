#include "link.h"
#if ADIOS_VM
#include <string.h>

uint16_t link_crc16(uint16_t c, uint8_t b) {
  c ^= (uint16_t)b << 8;
  for (uint8_t i = 0; i < 8; i++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
  return c;
}

uint8_t link_encode(uint8_t type, uint8_t seq, const uint8_t* payload, uint8_t n, uint8_t* out) {
  if (n > LINK_MAX_PAYLOAD) n = LINK_MAX_PAYLOAD;
  uint8_t k = 0;
  uint16_t c = 0xFFFF;
  out[k++] = LINK_SYNC;
  out[k++] = type; c = link_crc16(c, type);
  out[k++] = seq;  c = link_crc16(c, seq);
  out[k++] = n;    c = link_crc16(c, n);
  for (uint8_t i = 0; i < n; i++) { out[k++] = payload[i]; c = link_crc16(c, payload[i]); }
  out[k++] = (uint8_t)c;
  out[k++] = (uint8_t)(c >> 8);
  return k;
}

// ------------------------------------------------------------------ receiver
void link_rx_init(LinkRx* rx) { memset(rx, 0, sizeof(*rx)); rx->payload = rx->fb + 4; }

// A frame attempt failed: drop its first byte and re-parse the rest, so a stray sync byte in front
// of a real frame cannot swallow it.
static void rescan(LinkRx* rx) {
  uint8_t i = 1;
  while (i < rx->fn && rx->fb[i] != LINK_SYNC) i++;
  rx->stray = (uint16_t)(rx->stray + i);
  uint8_t rest = (uint8_t)(rx->fn - i);
  memmove(rx->pend + rest, rx->pend, rx->pn);              // already-queued bytes stay behind the re-queued ones
  memcpy(rx->pend, rx->fb + i, rest);
  rx->pn = (uint8_t)(rest + rx->pn);
  rx->fn = 0;
}

bool link_rx_feed(LinkRx* rx, int16_t byte) {
  if (byte >= 0 && rx->pn < sizeof(rx->pend)) rx->pend[rx->pn++] = (uint8_t)byte;
  while (rx->pn) {
    uint8_t b = rx->pend[0];
    memmove(rx->pend, rx->pend + 1, --rx->pn);
    if (rx->fn == 0) {
      if (b == LINK_SYNC) rx->fb[rx->fn++] = b; else rx->stray++;
      continue;
    }
    rx->fb[rx->fn++] = b;
    if (rx->fn == 4 && rx->fb[3] > LINK_MAX_PAYLOAD) { rescan(rx); continue; }
    if (rx->fn >= 4 && rx->fn == (uint8_t)(4 + rx->fb[3] + 2)) {
      uint16_t c = 0xFFFF;
      for (uint8_t i = 1; i < rx->fn - 2; i++) c = link_crc16(c, rx->fb[i]);
      uint16_t got = (uint16_t)(rx->fb[rx->fn - 2] | (rx->fb[rx->fn - 1] << 8));
      if (c != got) { rx->crc_err++; rescan(rx); continue; }
      rx->type = rx->fb[1]; rx->seq = rx->fb[2]; rx->len = rx->fb[3];
      rx->payload = rx->fb + 4;
      rx->fn = 0;
      return true;
    }
  }
  return false;
}

void link_rx_timeout(LinkRx* rx) {
  if (!rx->fn) return;
  rx->partial++;
  rescan(rx);
}

// ------------------------------------------------------------------ client
void link_client_init(LinkClient* c, const LinkIo* io, uint16_t timeout_ms, uint8_t attempts) {
  memset(c, 0, sizeof(*c));
  c->io = *io;
  c->timeout_ms = timeout_ms;
  c->attempts = attempts ? attempts : 1;
  link_rx_init(&c->rx);
}

static void sat(uint16_t* x) { if (*x != 65535) (*x)++; }

static void key_frame(LinkClient* c) {
  for (uint8_t i = 0; i < c->rx.len; i++) {
    uint8_t n = (uint8_t)((c->kh + 1) % LINK_KEYQ);
    if (n == c->kt) break;                                  // queue full: drop the rest (the host paces keys)
    c->keyq[c->kh] = c->rx.payload[i]; c->kh = n;
  }
}

// One transaction: send the request (same sequence number on every attempt), wait for the reply with that
// number. Replies with any other number are late or duplicate: discarded. Returns true and leaves the
// reply in c->rx, or false after the last attempt timed out.
// The request is streamed (header, head bytes, data bytes, CRC) so no frame buffer is needed on the stack.
static void send_frame(LinkClient* c, uint8_t type, uint8_t seq, const uint8_t* head, uint8_t hn, const uint8_t* data, uint8_t dn) {
  uint8_t hdr[4] = { LINK_SYNC, type, seq, (uint8_t)(hn + dn) };
  uint16_t crc = 0xFFFF;
  for (uint8_t i = 1; i < 4; i++) crc = link_crc16(crc, hdr[i]);
  for (uint8_t i = 0; i < hn; i++) crc = link_crc16(crc, head[i]);
  for (uint8_t i = 0; i < dn; i++) crc = link_crc16(crc, data[i]);
  uint8_t tail[2] = { (uint8_t)crc, (uint8_t)(crc >> 8) };
  c->io.tx(c->io.ctx, hdr, 4);
  if (hn) c->io.tx(c->io.ctx, head, hn);
  if (dn) c->io.tx(c->io.ctx, data, dn);
  c->io.tx(c->io.ctx, tail, 2);
}

static bool transact(LinkClient* c, uint8_t type, const uint8_t* head, uint8_t hn, const uint8_t* data, uint8_t dn, uint8_t want) {
  uint8_t seq = ++c->seq;
  sat(&c->stats.transactions);
  for (uint8_t attempt = 0; attempt < c->attempts; attempt++) {
    if (attempt) sat(&c->stats.retries);
    send_frame(c, type, seq, head, hn, data, dn);
    uint32_t t0 = c->io.now(c->io.ctx);
    uint32_t last_byte = t0;
    for (;;) {
      uint32_t now = c->io.now(c->io.ctx);
      if ((uint32_t)(now - t0) >= c->timeout_ms) break;
      int16_t b = c->io.rx(c->io.ctx);
      bool got = false;
      if (b < 0) {
        if (c->rx.fn && (uint32_t)(now - last_byte) >= 20) {   // stalled partial frame: give up on it, re-parse what it swallowed
          link_rx_timeout(&c->rx);
          got = link_rx_feed(&c->rx, -1);
        } else {
          c->io.wait(c->io.ctx);
          continue;
        }
      } else {
        last_byte = now;
        got = link_rx_feed(&c->rx, b);
      }
      while (got) {
        if (c->rx.type == LT_KEY) { key_frame(c); got = link_rx_feed(&c->rx, -1); continue; }
        if (c->rx.seq == seq && (c->rx.type == want || c->rx.type == LT_ERR)) return true;
        sat(&c->stats.late_discarded);                      // reply to something else: ignore it
        got = link_rx_feed(&c->rx, -1);
      }
    }
    sat(&c->stats.timeouts);
  }
  return false;
}

int8_t link_hello(LinkClient* c) {
  uint8_t p[1] = {1};
  if (!transact(c, LT_HELLO, p, 1, 0, 0, LT_HELLO_ACK) || c->rx.type != LT_HELLO_ACK || c->rx.len < 7) return BE_E_IO;
  c->session = (uint16_t)(c->rx.payload[0] | (c->rx.payload[1] << 8));
  c->capacity = (uint32_t)c->rx.payload[2] | ((uint32_t)c->rx.payload[3] << 8) |
                ((uint32_t)c->rx.payload[4] << 16) | ((uint32_t)c->rx.payload[5] << 24);
  c->hello_done = true;
  return BE_OK;
}

static void put32(uint8_t* d, uint32_t v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); d[2] = (uint8_t)(v >> 16); d[3] = (uint8_t)(v >> 24); }

// Runs a MEM request; after a session change re-introduces itself once and repeats the request.
// Request body = session(2) addr(4) n(1) [data n bytes for a write].
static int8_t mem_request(LinkClient* c, uint8_t type, uint32_t addr, uint8_t n, const uint8_t* src, uint8_t want) {
  for (uint8_t round = 0; round < 2; round++) {
    if (!c->hello_done && link_hello(c) != BE_OK) return BE_E_IO;
    uint8_t p[7];
    p[0] = (uint8_t)c->session; p[1] = (uint8_t)(c->session >> 8);
    put32(p + 2, addr); p[6] = n;
    if (!transact(c, type, p, 7, src, src ? n : 0, want)) { c->hello_done = false; return BE_E_IO; }
    if (c->rx.type == LT_ERR || c->rx.len < 1) { sat(&c->stats.bad_frames); return BE_E_IO; }
    uint8_t st = c->rx.payload[0];
    if (st == LS_SESSION) {                                  // the bridge restarted: adopt its new session and ask again
      sat(&c->stats.session_changes);
      c->hello_done = false;
      continue;
    }
    if (st == LS_OK) return BE_OK;
    return st == LS_LOST ? BE_E_LOST : BE_E_IO;
  }
  return BE_E_IO;
}

int8_t link_read(void* ctx, uint32_t addr, uint8_t* dst, uint8_t n) {
  LinkClient* c = (LinkClient*)ctx;
  if (n == 0 || n > 32) return BE_E_IO;
  int8_t r = mem_request(c, LT_READ, addr, n, 0, LT_DATA);
  if (r != BE_OK) return r;
  if (c->rx.len != (uint8_t)(1 + n)) { sat(&c->stats.bad_frames); return BE_E_IO; }
  memcpy(dst, c->rx.payload + 1, n);
  return BE_OK;
}

int8_t link_write(void* ctx, uint32_t addr, const uint8_t* src, uint8_t n) {
  LinkClient* c = (LinkClient*)ctx;
  if (n == 0 || n > 32) return BE_E_IO;
  int8_t r = mem_request(c, LT_WRITE, addr, n, src, LT_WACK);
  if (r != BE_OK) return r;
  uint16_t mine = 0xFFFF;                                    // the bridge must report the CRC of what it STORED
  for (uint8_t i = 0; i < n; i++) mine = link_crc16(mine, src[i]);
  if (c->rx.len != 3 || (uint16_t)(c->rx.payload[1] | (c->rx.payload[2] << 8)) != mine) {
    sat(&c->stats.ack_mismatch);
    return BE_E_IO;                                          // not confirmed: the caller keeps the data
  }
  return BE_OK;
}

uint8_t link_pump(LinkClient* c, uint8_t max) {
  uint8_t used = 0;
  while (used < max) {
    int16_t b = c->io.rx(c->io.ctx);
    if (b < 0) break;
    used++;
    bool got = link_rx_feed(&c->rx, b);
    while (got) {
      if (c->rx.type == LT_KEY) key_frame(c); else sat(&c->stats.late_discarded);
      got = link_rx_feed(&c->rx, -1);
    }
  }
  return used;
}

int16_t link_key_pop(LinkClient* c) {
  if (c->kt == c->kh) return -1;
  uint8_t b = c->keyq[c->kt];
  c->kt = (uint8_t)((c->kt + 1) % LINK_KEYQ);
  return b;
}

bool link_request_baud(LinkClient* c, uint32_t baud) {
  uint8_t p[4];
  put32(p, baud);
  if (!transact(c, LT_BAUD, p, 4, 0, 0, LT_BAUD_ACK) || c->rx.type != LT_BAUD_ACK || c->rx.len != 4) return false;
  return memcmp(c->rx.payload, p, 4) == 0;
}

bool link_ping(LinkClient* c) { return transact(c, LT_PING, 0, 0, 0, 0, LT_PONG) && c->rx.type == LT_PONG; }

#endif  // ADIOS_VM
