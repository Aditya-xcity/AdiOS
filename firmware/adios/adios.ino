// AdiOS - OS-inspired runtime for the Arduino Uno. See docs/ARCHITECTURE.md.
#include "src/kernel/kernel.h"

void setup() { kernel_boot(); }
void loop()  { kernel_poll(); }
