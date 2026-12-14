# Serial protocol

One UART carries two modes. **Raw mode** (9600 baud, 8N1) is the default after every reset and works with any terminal. **Framed mode** (250000 baud) is entered only by a handshake with `tools/terminal.py` and carries keystrokes, memory transfers and control messages in CRC-protected frames. The PC is a keyboard, a display and a byte store; every byte is interpreted by the Arduino.

## 1. Raw mode
### PC to Arduino
Single bytes, no escape sequences. `terminal.py` translates Windows extended keys into these.

| Byte | Key | Entry mode | Viewer mode |
|---|---|---|---|
| 0x20-0x7E | printable | insert at cursor | leaves the viewer, key kept |
| 0x0D / 0x0A | Enter | execute (CRLF counts once) | close viewer |
| 0x08 / 0x7F | Backspace | delete before cursor | |
| 0x02 / 0x06 | Left / Right | move cursor | |
| 0x01 / 0x05 | Home / End | start / end of line | top / bottom |
| 0x10 | Up | open viewer | up 1 line |
| 0x0E | Down | | down 1 line |
| 0x19 / 0x16 | PageUp / PageDown | PageUp opens viewer | up / down 2 lines |
| 0x1B | Esc | erase the line | close viewer |
| 0x15 | Ctrl+U | erase the line | |
| 0x03 | Ctrl+C | cancel line, `^C`, new prompt | close viewer |
| 0x0C | Ctrl+L | clear the display, keep typed text | same |
| 0x1F | debug build only | print the LCD contents to serial | same |
| 0x1E | reserved | frame start (ignored in raw mode) | |

Ctrl+] exits `terminal.py` and sends nothing. There is no PC-side history. Input over 63 characters is dropped and Enter reports `INPUT TOO LONG`.

### Arduino to PC
Text with CRLF endings: boot lines, echo, command output, the prompt `adi@uno:/> `. Output never contains 0x1E, so a frame start is unambiguous. In raw mode the Arduino never emits memory frames, so a plain terminal (PuTTY, Serial Monitor) is always safe.

## 2. Framed mode
```
0x1E | type | seq | len | payload[len] | crc16 (little-endian)
```
CRC-16/CCITT-FALSE (polynomial 0x1021, initial value 0xFFFF) over `type|seq|len|payload`; `len` is at most 40. A golden frame (`READ`, seq 7, payload 01 02 03 gives `1e20070301020321a6`) is asserted by both `tests/host/test_link.cpp` and `tests/host/test_bridge.py`.

| Type | Name | Payload |
|---|---|---|
| 0x10 / 0x90 | HELLO / HELLO_ACK | `ver` / `session(2) capacity(4) ver` |
| 0x11 / 0x91 | BAUD / BAUD_ACK | `baud(4)` / the same bytes; the ACK is sent at the old rate, then both sides switch. A BAUD request for 9600 ends the link politely |
| 0x40 | KEY (PC to Arduino, no reply) | 1 to 8 keystroke bytes |
| 0x20 / 0xA0 | READ / DATA | `session(2) addr(4) n` / `status [data]` |
| 0x21 / 0xA1 | WRITE / WACK | `session(2) addr(4) n data` / `status crc16(stored bytes)` |
| 0x30 / 0xB0 | PING / PONG | |
| 0xFF | ERR | `status` |

Status: 0 OK, 1 RANGE, 2 LOST (page not stored in this session), 3 SESSION (bridge restarted), 4 BAD.

### Session lifecycle
1. `link up` sends a BAUD request and waits 400 ms. A plain terminal never answers; the board prints `NO BRIDGE (stay 9600)` and nothing changes.
2. The bridge acknowledges, both sides switch to 250000 and stay quiet for 60 ms, the Arduino sends HELLO (capacity, session id) and creates the page cache.
3. While linked, keystrokes are accepted **only** inside KEY frames, so a late reply or a binary payload can never act as Ctrl+C or Enter. The host paces KEY frames (one per 8 ms) so the Arduino's 15-byte key queue cannot overflow. The Arduino pings when idle for 1 s.
4. Loss: three missed pings (300 ms each) return the Arduino to 9600 (`LINK LOST`). The host returns to 9600 after 4 s without a frame, or at once when it reads a run of framing garbage (eight 0x00 or 0xFF bytes with no valid frame) from a board that reset. `link down` is polite. See [MEMORY.md](MEMORY.md) for what the cache does meanwhile.

### Transaction rules
- The Arduino starts every transaction; one request is outstanding at a time. Replies must carry the request's sequence number; others are discarded as late or duplicate.
- Timeout 1 s per attempt, 3 attempts, the same sequence number on each retry. The bridge replays its cached reply and never applies a request twice.
- A write counts as stored only if the bridge returns the CRC of the bytes it holds.
- **Resynchronisation:** after a bad frame the receiver drops one byte and re-scans. A partial frame is abandoned only after **20 ms of line silence** (firmware `link_rx_timeout`, `Parser.idle`, and `HostLink.poll` with `IDLE_S`). A USB-serial adapter can deliver a 40-byte frame in several reads a millisecond or more apart, so the PC must not abandon on the first empty read; `tests/host/test_bridge.py::HostLinkFramingTest` covers this.

## 3. Link qualification (summary)
A standalone sketch (`firmware/linktest/`) and `tools/linktest.py` exchanged CRC-framed echoes with the production polled-TWI LCD driver running. One MiB each way at 115200 and 250000, 64 KB at 9600, one Windows host and one cable.

| Baud | Undetected corrupt | CRC errors | Missing | Median round trip (76 B) |
|---|---|---|---|---|
| 9600 | 0 | 0 | 0 | 80.8 ms |
| 115200 (2 runs) | 0 | 0 | 1 in run 1 (host stall of 1.4 s) | 7.6 ms |
| 250000 (2 runs) | 0 | 0 | 0 | 4.2 ms |

250000 was chosen for its exact AVR divider (115200 is +2.1%) and throughput. This is not evidence that 250000 is more reliable than 115200: with two runs per rate the single 115200 loss is a host stall that would affect either rate. Findings that shaped the design: the "one request outstanding" rule is necessary and is not self-enforcing (sending 2 to 8 requests at once lost frames at both high rates); host latency has a heavy tail (spikes of 100 ms to 1.4 s), so timeouts must be at least 1 s and one missed deadline is a retry, not a link failure; an LCD update blocks the loop for about 13 ms while the 64-byte RX ring fills in 2.6 ms at 250000, so correctness rests on the protocol and not on loop latency. Limits: one host, one USB-serial chip, no heavy host CPU load, no long soak. Raw results: `docs/data/linktest/`. Reproduce with `python tools/upload.py --sketch linktest` and `python tools/linktest.py --baud 250000 --mb 1`, then reflash AdiOS.
