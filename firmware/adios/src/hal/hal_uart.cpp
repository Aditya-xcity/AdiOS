#include "hal.h"
#include <avr/interrupt.h>

// UART0 driver (phase 8). Replaces the Arduino core's HardwareSerial: same behaviour (interrupt-driven
// 64-byte rings, 8N1, double-speed divisor), minus the multi-port generality that cost flash.
// The rings are single-producer/single-consumer, so no locking is needed except around the tx-enable bit.
#define UART_RING 64
#define UART_MASK (UART_RING - 1)

static volatile uint8_t rxb[UART_RING], txb[UART_RING];
static volatile uint8_t rx_h, rx_t, tx_h, tx_t;
static volatile bool written;               // something was sent since begin(): flush() must wait for the shifter

static void (*idle_fn)(void);               // called while a write waits for ring space (lets the scheduler run)
void hal_uart_set_idle(void (*fn)(void)) { idle_fn = fn; }

static uint8_t err_ovf, err_dor, err_fe;      // saturating: ring full / hardware overrun / framing error

ISR(USART_RX_vect) {
  uint8_t st = UCSR0A;                      // the error flags belong to the byte at the head of the receive FIFO: read them first
  uint8_t c = UDR0;
  if (st & _BV(DOR0)) { if (err_dor != 255) err_dor++; }   // an earlier byte was lost in the hardware (interrupts were off too long)
  if (st & _BV(FE0))  { if (err_fe != 255) err_fe++; }
  if (st & _BV(UPE0)) return;               // parity error flag (not used at 8N1; kept to match the core's behaviour)
  uint8_t n = (uint8_t)((rx_h + 1) & UART_MASK);
  if (n != rx_t) { rxb[rx_h] = c; rx_h = n; }
  else if (err_ovf != 255) err_ovf++;       // ring full: the byte is dropped (the link protocol recovers by CRC/retry)
}
uint8_t Uart::errors(uint8_t which) { return which == 0 ? err_ovf : which == 1 ? err_dor : err_fe; }

static inline void udre_body(void) {
  uint8_t t = tx_t;
  UDR0 = txb[t];
  UCSR0A |= _BV(TXC0);
  t = (uint8_t)((t + 1) & UART_MASK);
  tx_t = t;
  if (t == tx_h) UCSR0B &= (uint8_t)~_BV(UDRIE0);
}
ISR(USART_UDRE_vect) { udre_body(); }

void Uart::begin(uint32_t baud) {
  uint16_t s = (uint16_t)((F_CPU / 4 / baud - 1) / 2);     // double-speed divisor (250000 exactly; 9600 comes out as 9615, +0.16%)
  UCSR0A = _BV(U2X0);
  UBRR0H = (uint8_t)(s >> 8);
  UBRR0L = (uint8_t)s;
  written = false;
  rx_h = rx_t = tx_h = tx_t = 0;
  UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);                      // 8N1
  UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);
}

void Uart::end(void) {
  flush();
  UCSR0B &= (uint8_t)~(_BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0) | _BV(UDRIE0));
  rx_h = rx_t = 0;
}

int Uart::available(void) { return (int)((UART_RING + rx_h - rx_t) & UART_MASK); }
int Uart::peek(void) { return rx_h == rx_t ? -1 : rxb[rx_t]; }
int Uart::read(void) {
  if (rx_h == rx_t) return -1;
  uint8_t c = rxb[rx_t];
  rx_t = (uint8_t)((rx_t + 1) & UART_MASK);
  return c;
}
int Uart::availableForWrite(void) {
  uint8_t h = tx_h, t = tx_t;
  return (int)(UART_RING - 1 - ((UART_RING + h - t) & UART_MASK));
}

size_t Uart::write(uint8_t b) {
  written = true;
  if (tx_h == tx_t && (UCSR0A & _BV(UDRE0))) {             // idle: straight into the data register
    UDR0 = b;
    UCSR0A |= _BV(TXC0);
    return 1;
  }
  uint8_t n = (uint8_t)((tx_h + 1) & UART_MASK);
  while (n == tx_t) {                                      // ring full: wait for the ISR (or drain by hand if interrupts are off)
    if (!(SREG & _BV(SREG_I)) && (UCSR0A & _BV(UDRE0))) udre_body();
    if (idle_fn) idle_fn();
  }
  txb[tx_h] = b;
  tx_h = n;
  UCSR0B |= _BV(UDRIE0);
  return 1;
}

void Uart::flush(void) {
  if (!written) return;
  while ((UCSR0B & _BV(UDRIE0)) || !(UCSR0A & _BV(TXC0))) {
    if (!(SREG & _BV(SREG_I)) && (UCSR0B & _BV(UDRIE0)) && (UCSR0A & _BV(UDRE0))) udre_body();
  }
}

Uart uart;
