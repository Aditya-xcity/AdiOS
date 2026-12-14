#include "hal.h"

// Console = UART0 plus an optional mirror ("sink") that receives every byte
// written while capture is enabled. The shell enables capture only around
// command execution, so keystroke echo and prompts never reach the sink.
class ConsoleTee : public Stream {
 public:
  using Print::write;
  size_t write(uint8_t b) override {
    if (capture && sink) sink(b);
    return uart.write(b);
  }
  size_t write(const uint8_t* p, size_t n) override {
    if (capture && sink) for (size_t i = 0; i < n; i++) sink(p[i]);
    return uart.write(p, n);
  }
  int  available() override { return uart.available(); }
  int  read() override      { return uart.read(); }
  int  peek() override      { return uart.peek(); }
  void flush() override     { uart.flush(); }

  bool capture = false;
  void (*sink)(uint8_t) = nullptr;
};

static ConsoleTee tee;

Stream& hal_console(void) { return tee; }
void hal_console_set_sink(void (*sink)(uint8_t)) { tee.sink = sink; }
void hal_console_capture(bool on) { tee.capture = on; }
