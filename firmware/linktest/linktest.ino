// AdiOS Phase 1.2: serial link qualification spike. NOT part of AdiOS; flash it, run
// `python tools\linktest.py`, then restore the production firmware (tools\upload.py).
//
// Own UART driver (the Arduino core's RX interrupt discards the overrun/framing flags, so it
// cannot count them) with the same 64-byte RX ring as the production core. TX is polled.
// Frame: 0x1E | type | seq | len | payload[len] | crc16-CCITT(type|seq|len|payload) little-endian.
// The parser re-scans consumed bytes after a bad frame so a stray 0x1E cannot swallow real frames.
//
// The LCD (the production polled-TWI driver, included textually) is exercised concurrently,
// because LCD updates block the main loop for up to ~13 ms: exactly the load that threatens RX.
#include <Arduino.h>
#include <avr/interrupt.h>
#include <hal/hal_lcd.cpp>          // found via -I firmware/adios/src (added by tools/build.py)

#define SYNC        0x1E
#define MAXP        48
#define RXN         64                 // same size as the production Serial RX ring
#define IBT_MS      20                 // inter-byte timeout inside a frame

enum : uint8_t {
  T_ECHO = 0x01, T_STATS = 0x02, T_RESET = 0x03, T_SETBAUD = 0x04, T_LCDLOAD = 0x05,
  T_SINK = 0x06, T_SOURCE = 0x07, T_KEY = 0x08, T_PING = 0x09,
  R_ECHO = 0x81, R_STATS = 0x82, R_RESET = 0x83, R_SETBAUD = 0x84, R_LCDLOAD = 0x85,
  R_SOURCE = 0x87, R_SOURCE_DONE = 0x88, R_PING = 0x89,
};

// ------------------------------------------------------------------ UART
static volatile uint8_t  rxb[RXN];
static volatile uint8_t  rxh, rxt;
static volatile uint32_t c_overrun, c_ferr, c_drops, c_rxbytes;

ISR(USART_RX_vect) {
  uint8_t st = UCSR0A;                   // flags are valid until UDR0 is read
  uint8_t d = UDR0;
  if (st & _BV(DOR0)) c_overrun++;
  if (st & _BV(FE0))  c_ferr++;
  c_rxbytes++;
  uint8_t n = (uint8_t)((rxh + 1) & (RXN - 1));
  if (n == rxt) c_drops++;               // ring full: this byte is lost
  else { rxb[rxh] = d; rxh = n; }
}

static void uart_begin(uint32_t baud) {
  uint16_t ub = (uint16_t)(((F_CPU + 4UL * baud) / (8UL * baud)) - 1);
  cli();
  UCSR0A = _BV(U2X0);
  UBRR0H = (uint8_t)(ub >> 8);
  UBRR0L = (uint8_t)ub;
  UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);
  UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);
  rxh = rxt = 0;
  sei();
}

static inline void tx(uint8_t b) { while (!(UCSR0A & _BV(UDRE0))) { } UDR0 = b; }
// TXC0 is sticky: clear it BEFORE a frame so that waiting for it means "this frame has left the shifter".
static void tx_flush(void) { while (!(UCSR0A & _BV(TXC0))) { } UCSR0A = _BV(U2X0) | _BV(TXC0); }

// ------------------------------------------------------------------ counters
static uint32_t k_frames_ok, k_crc_err, k_stray, k_timeouts, k_tx_frames, k_keys, k_lcd_writes;
static uint8_t  lcd_mode;                // 0 off, 1 light (16 cells / 50 ms), 2 heavy (full frame / 100 ms)
static uint32_t revert_at;               // baud auto-revert deadline (0 = none)

static uint16_t crc16(uint16_t c, uint8_t b) {
  c ^= (uint16_t)b << 8;
  for (uint8_t i = 0; i < 8; i++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
  return c;
}

static void send_frame(uint8_t type, uint8_t seq, const uint8_t* p, uint8_t n) {
  uint16_t c = 0xFFFF;
  UCSR0A = _BV(U2X0) | _BV(TXC0);      // clear the sticky transmit-complete flag (write 1 to clear)
  tx(SYNC);
  tx(type); c = crc16(c, type);
  tx(seq);  c = crc16(c, seq);
  tx(n);    c = crc16(c, n);
  for (uint8_t i = 0; i < n; i++) { tx(p[i]); c = crc16(c, p[i]); }
  tx((uint8_t)c);
  tx((uint8_t)(c >> 8));
  k_tx_frames++;
}

static void put32(uint8_t* d, uint32_t v) { d[0] = v; d[1] = v >> 8; d[2] = v >> 16; d[3] = v >> 24; }

// ------------------------------------------------------------------ frame handling
static void handle(uint8_t type, uint8_t seq, const uint8_t* p, uint8_t n) {
  revert_at = 0;                         // a valid frame confirms the current baud rate
  uint8_t out[MAXP];
  switch (type) {
    case T_ECHO:  send_frame(R_ECHO, seq, p, n); break;
    case T_PING:  send_frame(R_PING, seq, p, 0); break;
    case T_KEY:   k_keys++; break;
    case T_SINK:  break;
    case T_RESET:
      k_frames_ok = 1; k_crc_err = k_stray = k_timeouts = k_tx_frames = k_keys = k_lcd_writes = 0;
      cli(); c_overrun = c_ferr = c_drops = c_rxbytes = 0; sei();
      send_frame(R_RESET, seq, p, 0);
      break;
    case T_STATS: {
      uint32_t ov, fe, dr, rb;
      cli(); ov = c_overrun; fe = c_ferr; dr = c_drops; rb = c_rxbytes; sei();
      put32(out + 0, rb);          put32(out + 4, k_frames_ok);  put32(out + 8, k_crc_err);
      put32(out + 12, ov);         put32(out + 16, fe);          put32(out + 20, dr);
      put32(out + 24, k_stray);    put32(out + 28, k_timeouts);  put32(out + 32, k_tx_frames);
      put32(out + 36, k_keys);     put32(out + 40, k_lcd_writes);
      out[44] = hal_lcd_present() ? 1 : 0;
      send_frame(R_STATS, seq, out, 45);
      break;
    }
    case T_LCDLOAD:
      lcd_mode = n ? p[0] : 0;
      send_frame(R_LCDLOAD, seq, p, 0);
      break;
    case T_SETBAUD: {
      if (n < 4) break;
      uint32_t baud = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
      send_frame(R_SETBAUD, seq, p, 4);   // acknowledged at the OLD rate
      tx_flush();
      uart_begin(baud);
      revert_at = millis() + 2000;        // no valid frame at the new rate within 2 s -> back to 9600
      break;
    }
    case T_SOURCE: {                      // send n back-to-back frames: payload[k] = (i*7 + k) & 0xFF
      if (n < 3) break;
      uint16_t cnt = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
      uint8_t len = p[2] > MAXP ? MAXP : p[2];
      for (uint16_t i = 0; i < cnt; i++) {
        for (uint8_t k = 0; k < len; k++) out[k] = (uint8_t)(i * 7 + k);
        send_frame(R_SOURCE, (uint8_t)i, out, len);
      }
      send_frame(R_SOURCE_DONE, seq, p, 0);
      break;
    }
  }
}

// Parser with re-scan: after a bad frame the first byte is dropped and the rest is parsed again.
static uint8_t  fb[4 + MAXP + 2];
static uint8_t  fn;
static uint32_t last_byte_ms;

static void parse(uint8_t first) {
  uint8_t q[sizeof(fb) + 2];
  uint8_t qn = 1, qi = 0;
  q[0] = first;
  while (qi < qn) {
    uint8_t b = q[qi++];
    bool bad = false;
    if (fn == 0) {
      if (b == SYNC) fb[fn++] = b; else k_stray++;
    } else {
      fb[fn++] = b;
      if (fn == 4 && fb[3] > MAXP) bad = true;                       // impossible length
      else if (fn >= 4 && fn == (uint8_t)(4 + fb[3] + 2)) {
        uint16_t c = 0xFFFF;
        for (uint8_t i = 1; i < fn - 2; i++) c = crc16(c, fb[i]);
        uint16_t got = (uint16_t)fb[fn - 2] | ((uint16_t)fb[fn - 1] << 8);
        if (c == got) {
          k_frames_ok++;
          uint8_t type = fb[1], seq = fb[2], n = fb[3];
          uint8_t pl[MAXP];
          memcpy(pl, fb + 4, n);
          fn = 0;
          handle(type, seq, pl, n);
        } else { k_crc_err++; bad = true; }
      }
    }
    if (bad) {                                                       // re-scan fb[1..] for a new SYNC
      uint8_t i = 1;
      while (i < fn && fb[i] != SYNC) i++;
      k_stray += i;
      uint8_t rest = fn - i;
      uint8_t nq[sizeof(q)];
      memcpy(nq, fb + i, rest);
      memcpy(nq + rest, q + qi, qn - qi);
      qn = rest + (qn - qi);
      memcpy(q, nq, qn);
      qi = 0;
      fn = 0;
    }
  }
}

// ------------------------------------------------------------------ LCD load
static uint32_t lcd_next;
static uint8_t  lcd_phase;

static void lcd_load(void) {
  if (!lcd_mode || !hal_lcd_present()) return;
  uint32_t now = millis();
  if ((int32_t)(now - lcd_next) < 0) return;
  char row[16];
  lcd_phase ^= 1;
  if (lcd_mode == 1) {
    for (uint8_t k = 0; k < 16; k++) row[k] = (char)(lcd_phase ? 'A' + k : 'a' + k);
    hal_lcd_write(0, 0, row, 16);
    lcd_next = now + 50;
    k_lcd_writes++;
  } else {
    for (uint8_t k = 0; k < 16; k++) row[k] = (char)(lcd_phase ? 'A' + k : 'a' + k);
    hal_lcd_write(0, 0, row, 16);
    for (uint8_t k = 0; k < 16; k++) row[k] = (char)(lcd_phase ? '0' + (k % 10) : '9' - (k % 10));
    hal_lcd_write(0, 1, row, 16);
    lcd_next = now + 100;
    k_lcd_writes += 2;
  }
}

void setup() {
  uart_begin(9600);
  hal_i2c_init();
  if (hal_lcd_init()) {
    hal_lcd_write(0, 0, "LINKTEST SPIKE  ", 16);
    hal_lcd_write(0, 1, "not AdiOS       ", 16);
  }
}

void loop() {
  while (rxh != rxt) {
    uint8_t b = rxb[rxt];
    rxt = (uint8_t)((rxt + 1) & (RXN - 1));
    last_byte_ms = millis();
    parse(b);
  }
  if (fn && (uint32_t)(millis() - last_byte_ms) > IBT_MS) {          // stalled partial frame
    k_timeouts++;
    k_crc_err += 0;
    uint8_t i = 1;
    while (i < fn && fb[i] != SYNC) i++;
    uint8_t rest = fn - i;
    uint8_t tmp[sizeof(fb)];
    memcpy(tmp, fb + i, rest);
    k_stray += i;
    fn = 0;
    for (uint8_t k = 0; k < rest; k++) parse(tmp[k]);
  }
  if (revert_at && (int32_t)(millis() - revert_at) >= 0) { revert_at = 0; uart_begin(9600); }
  lcd_load();
}
