#pragma once
#include <stdint.h>

void shell_init(void);
void shell_poll(void);                 // bounded: handles at most SHELL_BYTES_PER_POLL bytes
void shell_error_notify(void);         // red pulse + error beep, only if alerts are enabled
bool shell_alerts(void);
void shell_alerts_set(bool on);

// Control bytes (single-byte events; documented in docs/SERIAL_PROTOCOL.md).
//   entry mode: edit the command line      viewer mode: scroll the output
#define K_HOME   0x01   // start of line                top
#define K_LEFT   0x02   // cursor left
#define K_CTRL_C 0x03   // cancel line, new prompt      close viewer
#define K_END    0x05   // end of line                  bottom
#define K_RIGHT  0x06   // cursor right
#define K_BS     0x08   // (0x7F too) delete before cursor
#define K_ENTER  0x0D   // (0x0A too) execute           close viewer
#define K_CLEAR  0x0C   // Ctrl+L: clear terminal display (keeps typed text)
#define K_DOWN   0x0E   // (ignored)                    down one line
#define K_UP     0x10   // open viewer on last output   up one line
#define K_PGDN   0x16   // (ignored)                    down two lines
#define K_KILL   0x15   // Ctrl+U: erase the line
#define K_PGUP   0x19   // open viewer                  up two lines
#define K_ESC    0x1B   // erase the line               close viewer
#define K_DUMP   0x1F   // diagnostic builds only (ADIOS_DEBUG): print the LCD contents
// 0x1E is reserved for future frame start; ignored.

// Background notifications (serial only, never the LCD, so they cannot disturb the editor or viewer).
enum { NOTE_TIMER_DONE = 0, NOTE_SONG_DONE, NOTE_LINK_LOST, NOTE_COUNT };
void shell_notify(uint8_t pid, uint8_t code);

void commands_print_sched_error(int8_t r);          // shared message text for task/song start errors

// commands.cpp
#define CMD_UNKNOWN 127
int8_t commands_dispatch(uint8_t argc, char** argv);   // 0 = ok, CMD_UNKNOWN = no such command
