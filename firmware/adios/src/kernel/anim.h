// LCD animations (phase 10): `anim list | play NAME | stop`. Each animation is a small frame function drawn through the gfx_* API
// by a scheduler task (TT_ANIM). The keyboard stays with the shell, so a running animation never takes input away; it owns only
// the LCD (gfx_begin) until `anim stop`, `kill`, or reboot.
#pragma once
#include <stdint.h>
#include "../config/config.h"

#if ADIOS_ARCADE
#include "sched.h"
#define ANIM_COUNT 8
const char* anim_name(uint8_t id);                 // PROGMEM string, or null
int8_t      anim_find(const char* name);           // id, or -1
void        anim_run(Tcb* t, uint32_t now);
int8_t      anim_start(Tcb* t, uint16_t id, uint16_t, uint32_t now);
void        anim_stop(Tcb* t);
uint32_t    anim_info(const Tcb* t);               // animation id (ps)
#endif
