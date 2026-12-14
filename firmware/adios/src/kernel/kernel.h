#pragma once
#include <stdint.h>

void kernel_boot(void);   // POST + start shell
void kernel_poll(void);   // one bounded pass of every cooperative service

// Critical failure: red LED steady, tasks stopped, reported by `status`. Cleared only by reboot.
enum { KF_NONE = 0, KF_POOL = 1 };
void    kernel_fault(uint8_t code);
uint8_t kernel_fault_code(void);
