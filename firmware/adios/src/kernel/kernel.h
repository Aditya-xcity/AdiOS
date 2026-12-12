#pragma once

void kernel_boot(void);   // POST + start shell
void kernel_poll(void);   // one bounded pass of every cooperative service
