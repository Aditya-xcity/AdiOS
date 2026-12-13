// LCD terminal renderer with two modes.
//   ENTRY (DISP_TERMINAL): row 0 = output line, row 1 = "> " + editable input with hardware cursor.
//   VIEWER (DISP_VIEW):    both rows show output lines (like `less`); manual scrolling only.
// Output comes from a small line ring (short commands) or a resumable line generator
// (long commands), so unread output is never discarded. Only changed cells are written.
#pragma once
#include <Arduino.h>
#include "../config/config.h"

// A generator prints logical line `idx` (no newline) and returns true, or returns false
// WITHOUT printing when idx is past the end. `lcd` selects the compact LCD form (each line
// should fit in 15 columns) instead of the full serial form. Must be a pure function of
// idx, lcd and a snapshot taken when the command ran.
typedef bool (*LineGen)(uint8_t idx, Print& out, bool lcd);

enum DispMode : uint8_t { DISP_BOOT = 0, DISP_TERMINAL, DISP_VIEW, DISP_STATUS, DISP_MESSAGE, DISP_APP };
enum ViewKey  : uint8_t { VK_UP = 0, VK_DOWN, VK_PGUP, VK_PGDN, VK_HOME, VK_END };

void     display_init(void);                 // call after hal_lcd_init()
void     display_poll(void);
void     display_render_now(void);
DispMode display_mode(void);

// Input line owned by the shell; the LCD renders it in place (no copy).
void     display_attach_input(const char* buf, const uint8_t* len, const uint8_t* cursor);
void     display_input_event(void);          // entry-mode key: redraw, dismiss boot/overlays

// Viewer.
bool     display_view_active(void);
bool     display_view_open(void);            // false if there is no output to view
void     display_select_next(uint8_t start); // the viewer that opens after this command is a selector, starting at item `start`
bool     display_view_selecting(void);
uint8_t  display_view_top(void);             // the selected item while selecting (row 0)
void     display_view_key(ViewKey k);
void     display_view_close(void);

// Output capture (console mirror while a command runs) and generator source.
void     display_out_begin(void);
void     display_out_char(uint8_t c);
void     display_out_end(void);              // opens the viewer if output has >= 2 lines
void     display_set_generator(LineGen g);

// Explicit full-screen views.
void     display_show_status(void);
uint8_t  display_show_message(const char* text);   // chars kept (<= DISP_MSG_MAX)
void     display_clear_output(void);

#if ADIOS_GFX
// ---- Graphics for applications (games, animations). One owner at a time: while gfx_active() the shell renderer is
// silent and the application draws into the same 16x2 cell buffer; only changed cells go to the LCD, and glyphs
// 0..7 are the HD44780 custom characters. gfx_end() gives the screen back to the shell (terminal repainted).
bool     gfx_begin(void);                    // false if the LCD is absent or an application already owns it
void     gfx_end(void);
bool     gfx_active(void);
void     gfx_clear(void);                    // fill the buffer with spaces (nothing is sent until gfx_flush)
void     gfx_cell(uint8_t col, uint8_t row, uint8_t ch);
void     gfx_text(uint8_t col, uint8_t row, const char* s);
void     gfx_glyph(uint8_t slot, const uint8_t* rows_progmem);   // defines custom character `slot` now (~3.3 ms)
void     gfx_flush_row(uint8_t row);         // the changed cells of one row only (a full flush is about 13 ms, too long for one task callback)
bool     gfx_flush(void);                    // writes the changed cells; true if anything was sent
#endif

#if ADIOS_DEBUG
// Diagnostic builds: what the firmware last wrote to the LCD (not a camera!), plus counters
// of renders and written cells so tests can prove the LCD is idle when nothing happens.
void     display_dump(Print& p);
void     display_invalidate(void);   // forget what is on the LCD so the next render repaints everything
#endif
