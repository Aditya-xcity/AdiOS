// Host-side tests for the framed link protocol: codec, resynchronisation, transactions, timeouts,
// retries, late/duplicate replies, session restart, and write confirmation. The bridge is a simulated
// peer with a virtual clock and fault injection; no real serial port is involved.
// SOURCES: ../../firmware/adios/src/kernel/link.cpp
// DEFINES: ADIOS_VM=1
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>
#include <algorithm>
#include "link.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// ---------------------------------------------------------------- simulated bridge + wire
struct Sim {
  uint32_t clock = 1000;
  struct Out { uint32_t at; uint8_t b; };
  std::deque<Out> wire;                       // bytes travelling bridge -> device
  std::vector<uint8_t> mem = std::vector<uint8_t>(4096, 0);
  uint16_t session = 0x1111;
  LinkRx rx;                                  // bridge-side parser
  // reply cache: a retried request must not be applied twice
  bool have_last = false; uint8_t last_seq = 0, last_type = 0; std::vector<uint8_t> last_reply;
  unsigned applied_writes = 0, requests_seen = 0;
  // fault injection
  int drop_req = 0, drop_reply = 0, corrupt_reply = 0, dup_reply = 0, silent = 0;
  uint32_t reply_delay = 0;
  bool restart_next = false;
  bool lie_crc = false, wrong_baud_echo = false;
  int force_status = -1;                      // reply to the next MEM request with only this status byte
  std::vector<uint8_t> garbage_before;        // junk injected before the next reply
  Sim() { link_rx_init(&rx); }

  void send_frame(uint8_t type, uint8_t seq, const std::vector<uint8_t>& p) {
    uint8_t f[64]; uint8_t n = link_encode(type, seq, p.data(), (uint8_t)p.size(), f);
    std::vector<uint8_t> fr(f, f + n);
    if (corrupt_reply > 0) { corrupt_reply--; fr[fr.size() / 2] ^= 0x40; }
    if (drop_reply > 0) { drop_reply--; return; }
    int copies = 1; if (dup_reply > 0) { dup_reply--; copies = 2; }
    for (int c = 0; c < copies; c++) {
      for (uint8_t g : garbage_before) wire.push_back({clock + reply_delay, g});
      for (uint8_t b : fr) wire.push_back({clock + reply_delay, b});
    }
    garbage_before.clear();
  }
  void handle(uint8_t type, uint8_t seq, const uint8_t* p, uint8_t) {
    requests_seen++;
    if (silent > 0) { silent--; return; }
    if (have_last && seq == last_seq && type == last_type) {          // retry of the last request: replay, never re-apply
      send_frame(type == LT_HELLO ? LT_HELLO_ACK : type == LT_PING ? LT_PONG : type == LT_BAUD ? LT_BAUD_ACK : (type == LT_READ ? LT_DATA : LT_WACK), seq, last_reply);
      return;
    }
    std::vector<uint8_t> r; uint8_t rt = LT_ERR;
    if (type == LT_HELLO) {
      rt = LT_HELLO_ACK; r = {(uint8_t)session, (uint8_t)(session >> 8), 0x00, 0x10, 0x00, 0x00, 1};   // capacity 0x1000
    } else if (type == LT_PING) {
      rt = LT_PONG;
    } else if (type == LT_BAUD) {
      rt = LT_BAUD_ACK; r.assign(p, p + 4); if (wrong_baud_echo) r[0] ^= 1;
    } else if (type == LT_READ || type == LT_WRITE) {
      rt = type == LT_READ ? LT_DATA : LT_WACK;
      uint16_t s = (uint16_t)(p[0] | (p[1] << 8));
      uint32_t a = p[2] | (p[3] << 8) | (p[4] << 16) | ((uint32_t)p[5] << 24); uint8_t n = p[6];
      if (force_status >= 0) { r = {(uint8_t)force_status}; force_status = -1; }
      else if (s != session) r = {LS_SESSION};
      else if (a + n > mem.size()) r = {LS_RANGE};
      else if (type == LT_READ) { r.push_back(LS_OK); r.insert(r.end(), mem.begin() + a, mem.begin() + a + n); }
      else {
        std::memcpy(&mem[a], p + 7, n); applied_writes++;
        uint16_t c = 0xFFFF; for (uint8_t i = 0; i < n; i++) c = link_crc16(c, mem[a + i]);
        if (lie_crc) c ^= 1;
        r = {LS_OK, (uint8_t)c, (uint8_t)(c >> 8)};
      }
    }
    have_last = true; last_seq = seq; last_type = type; last_reply = r;
    send_frame(rt, seq, r);
  }
  void from_device(const uint8_t* d, uint8_t n) {
    if (restart_next) { restart_next = false; session++; have_last = false; }
    for (uint8_t i = 0; i < n; i++) {
      if (link_rx_feed(&rx, d[i])) {
        if (drop_req > 0) { drop_req--; continue; }
        handle(rx.type, rx.seq, rx.payload, rx.len);
      }
    }
  }
};
static void s_tx(void* c, const uint8_t* d, uint8_t n) { ((Sim*)c)->from_device(d, n); }
static int16_t s_rx(void* c) {
  Sim* s = (Sim*)c;
  if (!s->wire.empty() && (int32_t)(s->clock - s->wire.front().at) >= 0) { uint8_t b = s->wire.front().b; s->wire.pop_front(); return b; }
  return -1;
}
static uint32_t s_now(void* c) { return ((Sim*)c)->clock; }
static void s_wait(void* c) { ((Sim*)c)->clock++; }
static LinkIo io(Sim* s) { return LinkIo{s_tx, s_rx, s_now, s_wait, s}; }

static void make(LinkClient* c, Sim& s, uint16_t to = 2000, uint8_t att = 3) {
  LinkIo i = io(&s);
  link_client_init(c, &i, to, att);
}

static std::vector<uint8_t> frame(uint8_t t, uint8_t seq, std::vector<uint8_t> p) {
  uint8_t f[64]; uint8_t n = link_encode(t, seq, p.data(), (uint8_t)p.size(), f);
  return std::vector<uint8_t>(f, f + n);
}
static bool feed_all(LinkRx* rx, const std::vector<uint8_t>& v, int* frames = nullptr) {
  bool any = false;
  for (uint8_t b : v) { bool g = link_rx_feed(rx, b); while (g) { any = true; if (frames) (*frames)++; g = link_rx_feed(rx, -1); } }
  return any;
}

static void test_codec() {
  CHECK(link_crc16(0xFFFF, '1') != 0);
  uint16_t c = 0xFFFF; for (const char* p = "123456789"; *p; p++) c = link_crc16(c, (uint8_t)*p);
  CHECK(c == 0x29B1);                                        // CRC-16/CCITT-FALSE check value

  auto f = frame(LT_READ, 7, {1, 2, 3});
  CHECK(f.size() == 4 + 3 + 2 && f[0] == LINK_SYNC && f[1] == LT_READ && f[2] == 7 && f[3] == 3);
  { // golden vector, asserted identically by tests/host/test_bridge.py (both ends agree on the wire format)
    const uint8_t gold[] = {0x1e, 0x20, 0x07, 0x03, 0x01, 0x02, 0x03, 0x21, 0xa6};
    CHECK(f.size() == sizeof(gold) && !std::memcmp(f.data(), gold, sizeof(gold)));
  }
  LinkRx rx; link_rx_init(&rx);
  int n = 0; CHECK(feed_all(&rx, f, &n) && n == 1);
  CHECK(rx.type == LT_READ && rx.seq == 7 && rx.len == 3 && rx.payload[2] == 3);

  auto e = frame(LT_PING, 0, {});                            // empty payload
  link_rx_init(&rx); n = 0; CHECK(feed_all(&rx, e, &n) && n == 1 && rx.len == 0);

  std::vector<uint8_t> big(LINK_MAX_PAYLOAD, 0x1E);          // payload full of sync bytes
  auto g = frame(LT_DATA, 9, big);
  link_rx_init(&rx); n = 0; CHECK(feed_all(&rx, g, &n) && n == 1 && rx.len == LINK_MAX_PAYLOAD);
  CHECK(rx.payload[0] == 0x1E && rx.payload[LINK_MAX_PAYLOAD - 1] == 0x1E);

  std::vector<uint8_t> over(LINK_MAX_PAYLOAD + 1, 1);        // encoder clamps
  uint8_t buf[80]; CHECK(link_encode(LT_DATA, 1, over.data(), (uint8_t)over.size(), buf) == 4 + LINK_MAX_PAYLOAD + 2);
}

static void test_resync() {
  LinkRx rx; link_rx_init(&rx); int n = 0;
  auto f = frame(LT_DATA, 3, {5, 6, 7});
  std::vector<uint8_t> v = {0x00, 0xFF, 0x41};               // line noise first
  v.insert(v.end(), f.begin(), f.end());
  CHECK(feed_all(&rx, v, &n) && n == 1 && rx.seq == 3 && rx.stray >= 3);

  // a stray sync byte directly in front of a real frame must not swallow it
  link_rx_init(&rx); n = 0;
  v = {LINK_SYNC}; v.insert(v.end(), f.begin(), f.end());
  CHECK(feed_all(&rx, v, &n) && n == 1 && rx.seq == 3);

  // corrupted frame followed by a good one: bad one counted, good one delivered
  auto bad = f; bad[5] ^= 0x01;
  link_rx_init(&rx); n = 0;
  v = bad; auto g = frame(LT_DATA, 4, {9}); v.insert(v.end(), g.begin(), g.end());
  CHECK(feed_all(&rx, v, &n) && n == 1 && rx.seq == 4 && rx.crc_err == 1);

  // a frame hidden inside the tail of a corrupted longer frame
  link_rx_init(&rx); n = 0;
  std::vector<uint8_t> lead = {LINK_SYNC, LT_DATA, 1, 30};   // claims 30 payload bytes, then a real frame follows
  v = lead; v.insert(v.end(), g.begin(), g.end());
  for (int i = 0; i < 40; i++) v.push_back(0);               // padding so the bogus frame completes (bad crc)
  CHECK(feed_all(&rx, v, &n) && n == 1 && rx.seq == 4);

  // illegal length is rejected immediately
  link_rx_init(&rx); n = 0;
  v = {LINK_SYNC, LT_DATA, 1, 200}; v.insert(v.end(), g.begin(), g.end());
  CHECK(feed_all(&rx, v, &n) && n == 1 && rx.seq == 4);

  // truncated frame abandoned by timeout, next frame still parses
  link_rx_init(&rx); n = 0;
  v = std::vector<uint8_t>(f.begin(), f.begin() + 4);
  CHECK(!feed_all(&rx, v, &n));
  link_rx_timeout(&rx); CHECK(rx.partial == 1);
  CHECK(feed_all(&rx, g, &n) && n == 1 && rx.seq == 4);

  // two frames back to back
  link_rx_init(&rx); n = 0;
  v = f; v.insert(v.end(), g.begin(), g.end());
  feed_all(&rx, v, &n); CHECK(n == 2);

  // single-bit flips anywhere in the frame are never accepted as the original
  for (size_t i = 1; i < f.size(); i++) for (int b = 0; b < 8; b++) {
    auto m = f; m[i] ^= (uint8_t)(1 << b);
    link_rx_init(&rx); n = 0; feed_all(&rx, m, &n);
    CHECK(n == 0 || !(rx.type == LT_DATA && rx.seq == 3 && rx.len == 3 && rx.payload[0] == 5));
  }
}

static void test_basic() {
  Sim s; LinkClient c; make(&c, s);
  CHECK(link_hello(&c) == BE_OK && c.session == 0x1111);
  CHECK(c.capacity == 0x1000);
  uint8_t w[32], r[32]; for (int i = 0; i < 32; i++) w[i] = (uint8_t)(i * 3 + 1);
  CHECK(link_write(&c, 64, w, 32) == BE_OK);
  CHECK(link_read(&c, 64, r, 32) == BE_OK && !std::memcmp(w, r, 32));
  CHECK(link_read(&c, 0xFFFFF, r, 4) == BE_E_IO);            // range error from the bridge
  CHECK(link_read(&c, 0, r, 0) == BE_E_IO && link_read(&c, 0, r, 33) == BE_E_IO);
  CHECK(c.stats.retries == 0 && c.stats.timeouts == 0);
  CHECK(s.requests_seen == c.stats.transactions);
}

static void test_timeouts_retries() {
  // request lost once: one retry, applied once
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    uint8_t w[4] = {1, 2, 3, 4};
    s.drop_req = 1;
    uint32_t t0 = s.clock;
    CHECK(link_write(&c, 8, w, 4) == BE_OK);
    CHECK(s.clock - t0 >= 2000 && s.clock - t0 < 2100);       // exactly one timeout elapsed
    CHECK(c.stats.retries == 1 && c.stats.timeouts == 1 && s.applied_writes == 1 && s.mem[10] == 3); }

  // reply lost: the retry reaches the bridge, which replays the cached reply; the write is NOT applied twice
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    uint8_t w[4] = {9, 9, 9, 9};
    s.drop_reply = 1;
    CHECK(link_write(&c, 8, w, 4) == BE_OK);
    CHECK(s.applied_writes == 1 && c.stats.retries == 1 && s.requests_seen == 3); }       // hello + write + retry

  // everything lost: gives up after exactly `attempts` tries, never hangs
  { Sim s; LinkClient c; make(&c, s, 500, 3); link_hello(&c);
    s.silent = 1000; uint32_t t0 = s.clock; uint8_t r[4];
    CHECK(link_read(&c, 0, r, 4) == BE_E_IO);
    CHECK(s.clock - t0 >= 1500 && s.clock - t0 < 1600);
    CHECK(c.stats.timeouts == 3 && c.stats.retries == 2); }

  // configurable timeout and attempts
  { Sim s; LinkClient c; make(&c, s, 100, 1); s.silent = 100; uint32_t t0 = s.clock;
    CHECK(link_hello(&c) == BE_E_IO && s.clock - t0 >= 100 && s.clock - t0 < 150 && c.stats.retries == 0); }

  // recovery after an outage: next call works
  { Sim s; LinkClient c; make(&c, s, 200, 2); link_hello(&c); uint8_t r[4];
    s.silent = 2; CHECK(link_read(&c, 0, r, 4) == BE_E_IO);
    CHECK(link_read(&c, 0, r, 4) == BE_OK); }

  // clock wraparound in the middle of a wait
  { Sim s; s.clock = 0xFFFFFF00u; LinkClient c; make(&c, s, 500, 2); link_hello(&c);
    s.drop_req = 1; uint8_t r[2];
    CHECK(link_read(&c, 0, r, 2) == BE_OK && c.stats.timeouts == 1); }
}

static void test_late_and_duplicate() {
  // duplicated reply: the second copy is discarded and does not satisfy the NEXT request
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    uint8_t w[2] = {5, 6}, r[2];
    s.dup_reply = 1;
    CHECK(link_write(&c, 0, w, 2) == BE_OK);
    CHECK(link_read(&c, 0, r, 2) == BE_OK && r[0] == 5 && r[1] == 6);
    CHECK(c.stats.late_discarded >= 1); }

  // a reply that arrives after the timeout (slower than 2 s) is the answer to the retry's number: accepted once
  { Sim s; LinkClient c; make(&c, s, 300, 3); link_hello(&c);
    s.mem[0] = 42; s.reply_delay = 400; uint8_t r[1];
    CHECK(link_read(&c, 0, r, 1) == BE_OK && r[0] == 42);
    CHECK(c.stats.timeouts >= 1); }

  // a duplicated reply of the SAME type must not answer the next request (only the sequence number tells them apart)
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    s.mem[0] = 11; s.mem[1] = 22; uint8_t r[1];
    s.dup_reply = 1;
    CHECK(link_read(&c, 0, r, 1) == BE_OK && r[0] == 11);
    CHECK(link_read(&c, 1, r, 1) == BE_OK && r[0] == 22);
    CHECK(c.stats.late_discarded == 1); }

  // a stale reply from an earlier, timed-out transaction must never answer a newer request
  { Sim s; LinkClient c; make(&c, s, 200, 1); link_hello(&c);
    s.mem[0] = 11; s.mem[1] = 22; s.reply_delay = 500; uint8_t r[1];
    CHECK(link_read(&c, 0, r, 1) == BE_E_IO);                  // reply to this is in flight, too late
    s.reply_delay = 0; s.clock += 400;                         // the stale reply is now on the wire ahead of the next one
    CHECK(link_read(&c, 1, r, 1) == BE_OK && r[0] == 22);      // must be the NEW data, not 11
    CHECK(c.stats.late_discarded >= 1); }
}

static void test_corruption() {
  // corrupted reply: treated as lost, retried, correct data
  { Sim s; LinkClient c; make(&c, s, 300, 3); link_hello(&c);
    s.mem[5] = 77; s.corrupt_reply = 1; uint8_t r[1];
    CHECK(link_read(&c, 5, r, 1) == BE_OK && r[0] == 77 && c.stats.retries == 1); }

  // noise in front of the reply does not break it
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    s.mem[5] = 78; s.garbage_before = {0x00, LINK_SYNC, 0xFF, LINK_SYNC}; uint8_t r[1];
    CHECK(link_read(&c, 5, r, 1) == BE_OK && r[0] == 78 && c.stats.retries == 0); }

  // bridge lies about what it stored: the write is NOT confirmed
  { Sim s; LinkClient c; make(&c, s); link_hello(&c);
    s.lie_crc = true; uint8_t w[3] = {1, 2, 3};
    CHECK(link_write(&c, 0, w, 3) == BE_E_IO && c.stats.ack_mismatch == 1); }
}

static void test_session() {
  Sim s; LinkClient c; make(&c, s); link_hello(&c);
  uint16_t first = c.session;
  uint8_t w[2] = {1, 2}; CHECK(link_write(&c, 0, w, 2) == BE_OK);
  s.restart_next = true;                                    // the bridge was restarted behind our back
  uint8_t r[2];
  CHECK(link_read(&c, 0, r, 2) == BE_OK);                    // re-hello'd transparently
  CHECK(c.session == first + 1 && c.stats.session_changes == 1);
  // after a restart the bridge does not have the old data (fresh memory) - the device is told via the data it reads
  CHECK(r[0] == 1 && r[1] == 2);                             // simulated bridge keeps memory; real one reports LOST
}

static void test_status_mapping() {
  Sim s; LinkClient c; make(&c, s); link_hello(&c); uint8_t r[2];
  s.force_status = LS_LOST;  CHECK(link_read(&c, 0, r, 2) == BE_E_LOST);     // page never stored / bridge restarted
  s.force_status = LS_RANGE; CHECK(link_read(&c, 0, r, 2) == BE_E_IO);
  s.force_status = LS_BAD;   CHECK(link_read(&c, 0, r, 2) == BE_E_IO);
  CHECK(link_read(&c, 0, r, 2) == BE_OK);                                   // link still healthy afterwards
}

static void test_not_connected() {
  Sim s; LinkClient c; make(&c, s, 100, 2); s.silent = 1000;
  uint8_t r[1], w[1] = {1};
  CHECK(link_read(&c, 0, r, 1) == BE_E_IO && !c.hello_done);
  CHECK(link_write(&c, 0, w, 1) == BE_E_IO);
  s.silent = 0;
  CHECK(link_read(&c, 0, r, 1) == BE_OK && c.hello_done);   // reconnects on its own
}

static void test_keys_baud_ping() {
  { // keys that arrive while a transaction waits are queued, not lost, and do not disturb the reply
    Sim s; LinkClient c; make(&c, s); link_hello(&c);
    auto k1 = frame(LT_KEY, 0, {'a', 'b', 3}); for (uint8_t b : k1) s.wire.push_back({s.clock, b});
    uint8_t r[2];
    CHECK(link_read(&c, 0, r, 2) == BE_OK);
    CHECK(link_key_pop(&c) == 'a' && link_key_pop(&c) == 'b' && link_key_pop(&c) == 3 && link_key_pop(&c) == -1);
  }
  { // idle pump: KEY frames fill the queue; replies that nobody waits for and line junk are dropped
    Sim s; LinkClient c; make(&c, s);
    std::vector<uint8_t> v = {0x03, 0x0D, 0x00};                       // junk that would be Ctrl+C / Enter as bare keys
    auto late = frame(LT_DATA, 9, {0, 3, 3, 3});                       // a late reply: its payload bytes must NEVER become keys
    v.insert(v.end(), late.begin(), late.end());
    auto k = frame(LT_KEY, 0, {'h', 'i'}); v.insert(v.end(), k.begin(), k.end());
    for (uint8_t b : v) s.wire.push_back({s.clock, b});
    CHECK(link_pump(&c, 200) == v.size());
    CHECK(link_key_pop(&c) == 'h' && link_key_pop(&c) == 'i' && link_key_pop(&c) == -1);
    CHECK(c.stats.late_discarded == 1);
  }
  { // bounded pump work
    Sim s; LinkClient c; make(&c, s);
    for (int i = 0; i < 50; i++) s.wire.push_back({s.clock, 0});
    CHECK(link_pump(&c, 16) == 16 && link_pump(&c, 200) == 34);
  }
  { // queue overflow keeps the oldest keys, never overruns
    Sim s; LinkClient c; make(&c, s);
    std::vector<uint8_t> big; for (int i = 0; i < 30; i++) big.push_back((uint8_t)i);
    for (int part = 0; part < 4; part++) {
      std::vector<uint8_t> chunk(big.begin() + part * 8, big.begin() + std::min<size_t>(30, part * 8 + 8));
      auto f = frame(LT_KEY, 0, chunk); for (uint8_t b : f) s.wire.push_back({s.clock, b});
    }
    link_pump(&c, 255);
    int got = 0; int16_t k, last = -1;
    while ((k = link_key_pop(&c)) >= 0) { CHECK(k == last + 1); last = k; got++; }
    CHECK(got == LINK_KEYQ - 1);
  }
  { // baud negotiation and ping
    Sim s; LinkClient c; make(&c, s, 100, 1);
    CHECK(link_request_baud(&c, 250000));
    s.wrong_baud_echo = true; CHECK(!link_request_baud(&c, 250000)); s.wrong_baud_echo = false;
    s.silent = 5; CHECK(!link_request_baud(&c, 250000));               // a plain terminal never answers
    s.silent = 0; CHECK(link_ping(&c));
    s.silent = 1; CHECK(!link_ping(&c));
  }
}

// fault soak: random faults, data must stay consistent with a shadow copy and no write may be double-applied
static void test_soak() {
  Sim s; LinkClient c; make(&c, s, 150, 4); link_hello(&c);
  std::vector<uint8_t> shadow(4096, 0);
  uint32_t rng = 12345; auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return rng >> 16; };
  unsigned ok = 0, failed = 0, wrote = 0;
  for (int i = 0; i < 600; i++) {
    switch (rnd() % 8) { case 0: s.drop_req = 1; break; case 1: s.drop_reply = 1; break; case 2: s.corrupt_reply = 1; break;
                         case 3: s.dup_reply = 1; break; default: break; }
    uint32_t a = (rnd() % 120) * 32; uint8_t buf[32];
    if (rnd() & 1) {
      for (int k = 0; k < 32; k++) buf[k] = (uint8_t)rnd();
      unsigned before = s.applied_writes;
      if (link_write(&c, a, buf, 32) == BE_OK) { std::memcpy(&shadow[a], buf, 32); ok++; wrote++; CHECK(s.applied_writes == before + 1); }
      else { failed++; std::memcpy(&shadow[a], &s.mem[a], 32); }   // unconfirmed: bridge may or may not have it; resync shadow
    } else {
      if (link_read(&c, a, buf, 32) == BE_OK) { ok++; CHECK(!std::memcmp(buf, &shadow[a], 32)); } else failed++;
    }
    s.drop_req = s.drop_reply = s.corrupt_reply = s.dup_reply = 0;
    s.wire.clear();
  }
  CHECK(ok > 500 && wrote > 100);
  CHECK(failed < 20);
}

int main() {
  test_codec(); test_resync(); test_basic(); test_timeouts_retries();
  test_late_and_duplicate(); test_corruption(); test_session(); test_status_mapping(); test_not_connected(); test_keys_baud_ping(); test_soak();
  std::printf("link: %d checks, %d failed\n", total, fails);
  return fails ? 1 : 0;
}
