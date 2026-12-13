// External-memory peripheral glue (phase 3): owns the framed link to the laptop, the baud-rate
// negotiation with 9600 fallback, the keep-alive, framed keyboard input, and the virtual-memory cache
// that sits on top of the link. Compiled only when ADIOS_VM is 1.
//
// Everything here runs on the Arduino. The laptop answers "read N bytes at A" / "write these bytes at A".
#pragma once
#include <stdint.h>
#include "../config/config.h"

#if ADIOS_VM
#include "link.h"

enum { XM_OK = 0, XM_E_NOLINK = -1, XM_E_NEGOTIATE = -2, XM_E_HELLO = -3, XM_E_NOMEM = -4 };

int8_t   xmem_link_up(void);               // negotiate LINK_FAST_BAUD, say hello, create the page cache
void     xmem_link_down(void);             // back to 9600 raw mode; dirty cached pages are KEPT (pinned) in the cache
bool     xmem_linked(void);
bool     xmem_ready(void);                 // the page cache exists (a link was up at least once)
uint32_t xmem_baud(void);
uint32_t xmem_capacity(void);
void     xmem_request_sync(void);          // write modified pages back and drop the cached ones at the next kernel_poll (a CPU program ended)
void     xmem_poll(void);                  // keep-alive and recovery; called from kernel_poll()
int16_t  xmem_getc(void);                  // shell input: raw UART when not linked, KEY frames when linked
void     xmem_yield(void);                 // called while a transaction waits and by long operations
const LinkClient* xmem_client(void);
#endif
