// Framed memory-transfer protocol, device side (phase 3a preparation; compiled only when ADIOS_VM is 1).
// Pure C++: bytes in and out through a small I/O table, so it is host-tested with a fake bridge and
// injected faults; the firmware links it through kernel/xmem.cpp.
//
// Frame:  0x1E | type | seq | len | payload[len] | crc16-CCITT(type|seq|len|payload), little-endian.
// Rules (approved 2026-12-12): the Arduino starts every transaction; ONE request outstanding; each
// request has a sequence number; replies must carry the same number (anything else is a late or
// duplicate reply and is discarded); timeout LINK_TIMEOUT_MS = 1000 ms (config.h) with a bounded number of
// attempts; a retry reuses the SAME sequence number, which is safe because the bridge keeps the last
// reply per sequence number and never applies a request twice; a write is only confirmed when the
// bridge returns the CRC of the bytes it actually stored.
#pragma once
#include <stdint.h>
#include "../config/config.h"
#include "vm.h"

#define LINK_SYNC         0x1E
#define LINK_MAX_PAYLOAD  40

enum : uint8_t {
  LT_HELLO = 0x10, LT_BAUD = 0x11, LT_READ = 0x20, LT_WRITE = 0x21, LT_PING = 0x30, LT_KEY = 0x40,
  LT_HELLO_ACK = 0x90, LT_BAUD_ACK = 0x91, LT_DATA = 0xA0, LT_WACK = 0xA1, LT_PONG = 0xB0, LT_ERR = 0xFF
};
enum : uint8_t { LS_OK = 0, LS_RANGE = 1, LS_LOST = 2, LS_SESSION = 3, LS_BAD = 4 };   // status byte in replies

uint16_t link_crc16(uint16_t crc, uint8_t byte);                      // CCITT-FALSE, init 0xFFFF
uint8_t  link_encode(uint8_t type, uint8_t seq, const uint8_t* payload, uint8_t n, uint8_t* out);   // returns frame length

// ---- incremental receiver (re-scans after a bad frame; abandons a stalled partial frame) ----
struct LinkRx {
  uint8_t  fb[4 + LINK_MAX_PAYLOAD + 2];     // frame being assembled
  uint8_t  pend[4 + LINK_MAX_PAYLOAD + 3];   // bytes waiting to be (re)parsed
  uint8_t  fn, pn;
  uint8_t  type, seq, len;                   // the last complete frame; its payload is fb+4:
  const uint8_t* payload;                    // valid until the next link_rx_feed()
  uint16_t crc_err, stray, partial;                     // counters
};
void link_rx_init(LinkRx* rx);
// Feeds one byte (or -1 for none) and continues parsing queued bytes. Returns true when a complete,
// valid frame is in rx->type/seq/len/payload. Call again (with -1) to drain further queued bytes.
bool link_rx_feed(LinkRx* rx, int16_t byte);
void link_rx_timeout(LinkRx* rx);                     // call after ~20 ms of silence inside a frame

// ---- transport hooks and the transaction client ----
struct LinkIo {
  void     (*tx)(void* ctx, const uint8_t* data, uint8_t n);
  int16_t  (*rx)(void* ctx);                          // next received byte, or -1 if none
  uint32_t (*now)(void* ctx);                         // milliseconds, wrapping
  void     (*wait)(void* ctx);                        // called when idle (the kernel would yield here)
  void*    ctx;
};

struct LinkStats { uint16_t transactions, retries, timeouts, late_discarded, bad_frames, session_changes, ack_mismatch; };

#define LINK_KEYQ 16                                  // keystrokes received inside KEY frames, waiting for the shell

struct LinkClient {
  LinkIo   io;
  LinkRx   rx;
  uint16_t timeout_ms;
  uint8_t  attempts;
  uint8_t  seq;
  uint16_t session;
  uint32_t capacity;
  bool     hello_done;
  uint8_t  keyq[LINK_KEYQ], kh, kt;                   // key queue (ring)
  LinkStats stats;
};

void   link_client_init(LinkClient* c, const LinkIo* io, uint16_t timeout_ms, uint8_t attempts);
int8_t link_hello(LinkClient* c);                                       // BE_OK, or BE_E_IO if unreachable
// VmBackend-compatible (pass the LinkClient as ctx): BE_OK / BE_E_IO / BE_E_LOST.
int8_t link_read(void* ctx, uint32_t addr, uint8_t* dst, uint8_t n);
int8_t link_write(void* ctx, uint32_t addr, const uint8_t* src, uint8_t n);

// ---- framed input (keystrokes travel only inside KEY frames while the link is up) ----
// Feeds up to `max` waiting bytes through the parser: KEY frames fill the key queue, anything else
// (late replies, junk) is dropped and counted. Returns the number of bytes consumed.
uint8_t link_pump(LinkClient* c, uint8_t max);
int16_t link_key_pop(LinkClient* c);                  // next queued key byte, or -1
// Baud negotiation request (answered by LT_BAUD_ACK echoing the rate). The caller switches the UART
// after this returns true, then calls link_hello().
bool    link_request_baud(LinkClient* c, uint32_t baud);
bool    link_ping(LinkClient* c);                     // PING/PONG liveness check (single transaction)
