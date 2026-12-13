#include "display.h"
#include "../hal/hal.h"
#include "../utils/fmt.h"
#include "../utils/wrap.h"
#include <string.h>

#ifndef OUT_LINES
#define OUT_LINES         8     // ring depth for short outputs
#endif
#define VCOLS             15    // output text width; column 16 holds ^ v + markers
#define VIEW_LINE_MAX     63    // longest logical line a generator may produce
#define BOOT_ANIM_MS      900
#define BOOT_TOTAL_MS     1500
#define OVERLAY_STATUS_MS 10000
#define OVERLAY_MSG_MS    6000

static char frame[LCD_ROWS][LCD_COLS];
static char shadow[LCD_ROWS][LCD_COLS];

static DispMode mode;
static uint32_t mode_start;
static uint32_t last_update;
static bool     force;

#if ADIOS_DEBUG
static uint16_t stat_renders;            // render passes that reached the compose stage
static uint16_t stat_cells;              // LCD cells actually written
#endif

// ---- input line (owned by the shell) ----
static const char*    in_buf;
static const uint8_t* in_len;
static const uint8_t* in_cur;
static uint8_t ws;                       // first visible input character
static uint8_t cur_col;                  // hardware cursor column wanted
static uint8_t shown_col;
static bool    cur_shown;

// ---- output source: ring (short) or generator (long) ----
static char    out[OUT_LINES][VCOLS];
static uint8_t out_head, out_count, out_col;
static bool    out_open, out_trunc, out_cont;   // out_cont: current line is a wrap continuation
static uint8_t esc;                      // 0 none, 1 saw ESC, 2 inside CSI
static LineGen gen;
static bool    sel_mode, sel_pending;        // selector: row 0 is the chosen item, marked with '>'
static uint8_t sel_start;
static uint8_t src_total;                // LCD lines available (cached at end of command)
static uint8_t top;                      // line shown on row 0

// ---- message overlay ----
static char    msg[DISP_MSG_MAX + 1];
static uint8_t msg_len, scroll_pos;
static bool    msg_wrapped;

// Collects one generated logical line. A line longer than the buffer ends with '~'
// so that loss is visible instead of silent.
class LineBuf : public Print {
 public:
  char    b[VIEW_LINE_MAX + 1];
  uint8_t n = 0;
  bool    over = false;
  size_t write(uint8_t c) override {
    if (c < 0x20 || c > 0x7E) return 1;
    if (n < VIEW_LINE_MAX) b[n++] = (char)c; else over = true;
    return 1;
  }
  void reset() { n = 0; over = false; }
  uint8_t finish() { if (over) b[VIEW_LINE_MAX - 1] = '~'; return n; }
};

// ============================================================ output source access
static uint8_t line_index(uint8_t k) {   // ring: k = 0 oldest ... out_count-1 newest
  return (uint8_t)((out_head + OUT_LINES - (out_count - 1) + k) % OUT_LINES);
}

// Fetches LCD line k (VCOLS chars, space padded). Generators are re-run from the start;
// a logical line wider than VCOLS is word-wrapped, never truncated.
static bool get_line(uint8_t k, char* dst) {
  memset(dst, ' ', VCOLS);
  if (!gen) {
    if (k >= out_count) return false;
    memcpy(dst, out[line_index(k)], VCOLS);
    return true;
  }
  LineBuf lb;
  for (uint8_t idx = 0; idx < 250; idx++) {
    lb.reset();
    if (!gen(idx, lb, true)) return false;
    uint8_t n = lb.finish();
    uint8_t chunks = wrap_count(lb.b, n, VCOLS);
    if (k < chunks) return wrap_line(lb.b, n, VCOLS, k, dst);
    k -= chunks;
  }
  return false;
}

static uint8_t count_lines(void) {
  if (!gen) return out_count;
  LineBuf lb;
  uint16_t t = 0;
  for (uint8_t idx = 0; idx < 250; idx++) {
    lb.reset();
    if (!gen(idx, lb, true)) break;
    t += wrap_count(lb.b, lb.finish(), VCOLS);
  }
  return t > 250 ? 250 : (uint8_t)t;
}

// ================================================================ output capture
static void out_clear(void) {
  out_count = 0; out_col = 0; out_head = 0;
  out_open = false; out_trunc = false; esc = 0;
  gen = nullptr; src_total = 0; top = 0; sel_pending = false;
}

static bool out_start_line(void) {
  if (out_count >= OUT_LINES) { out_trunc = true; return false; }
  out_head = out_count ? (uint8_t)((out_head + 1) % OUT_LINES) : 0;
  memset(out[out_head], ' ', VCOLS);
  out_count++;
  out_col = 0;
  out_open = true;
  out_cont = false;
  return true;
}

void display_out_begin(void) { out_clear(); }
void display_set_generator(LineGen g) { gen = g; }

void display_out_char(uint8_t c) {
  if (!hal_lcd_present()) return;
  if (esc == 1) { esc = (c == '[') ? 2 : 0; return; }
  if (esc == 2) {                                    // CSI: swallow until final byte
    if (c >= '@' && c <= '~') {
      esc = 0;
      if (c == 'J') { out_count = 0; out_open = false; out_col = 0; out_head = 0; out_trunc = false; }
    }
    return;
  }
  if (c == 0x1B) { esc = 1; return; }
  if (c == '\n') { out_open = false; return; }
  if (c < 0x20 || c > 0x7E || out_trunc) return;

  if (!out_open) {
    if (!out_start_line()) return;
  } else if (out_col >= VCOLS) {                     // line is full: wrap at a word boundary
    if (out_count >= OUT_LINES) { out_trunc = true; return; }
    if (c == ' ') { if (out_start_line()) out_cont = true; return; }   // the space at a wrap point is dropped
    char tail[VCOLS];
    uint8_t tl = 0;
    for (uint8_t i = VCOLS - 1; i > 0; i--) {
      if (out[out_head][i] == ' ') {                 // move the unfinished word down
        tl = (uint8_t)(VCOLS - 1 - i);
        memcpy(tail, &out[out_head][i + 1], tl);
        memset(&out[out_head][i], ' ', VCOLS - i);
        break;
      }
    }
    out_start_line();
    out_cont = true;
    memcpy(out[out_head], tail, tl);
    out_col = tl;
  }
  if (out_cont && out_col == 0 && c == ' ') return;   // no leading spaces on a continuation line
  out[out_head][out_col++] = (char)c;
}

// ======================================================================== helpers
static void clear_frame(void) { memset(frame, ' ', sizeof(frame)); }

static void put(uint8_t row, uint8_t col, const char* s) {
  while (*s && col < LCD_COLS) frame[row][col++] = *s++;
}

static void put_P(uint8_t row, uint8_t col, const char* s) {      // literal in flash: a RAM literal costs flash AND SRAM
  for (char ch; (ch = (char)pgm_read_byte(s++)) && col < LCD_COLS;) frame[row][col++] = ch;
}

static bool frame_differs(void) { return memcmp(frame, shadow, sizeof(frame)) != 0; }

// Writes only the changed cells. Runs separated by a single unchanged cell are merged,
// because re-sending one character is cheaper than a separate cursor-address command.
static void flush_row(uint8_t r) {
  {
    uint8_t c = 0;
    while (c < LCD_COLS) {
      if (frame[r][c] == shadow[r][c]) { c++; continue; }
      uint8_t s = c;
      for (;;) {
        while (c < LCD_COLS && frame[r][c] != shadow[r][c]) c++;
        if (c + 1 < LCD_COLS && frame[r][c + 1] != shadow[r][c + 1]) { c++; continue; }
        break;
      }
      hal_lcd_write(s, r, &frame[r][s], c - s);
      memcpy(&shadow[r][s], &frame[r][s], c - s);
#if ADIOS_DEBUG
      stat_cells += c - s;
#endif
    }
  }
}
static void flush(void) { for (uint8_t r = 0; r < LCD_ROWS; r++) flush_row(r); }

static void set_mode(DispMode m) {
  mode = m;
  mode_start = hal_millis();
  force = true;
}

static void enter_terminal(bool seed) {
  sel_mode = false;
  if (seed) {
    out_clear();
    for (const char* s = PSTR("AdiOS v" ADIOS_VERSION_SHORT); pgm_read_byte(s); s++) display_out_char(pgm_read_byte(s));
    src_total = out_count;
  }
  set_mode(DISP_TERMINAL);
}

// ===================================================================== public API
void display_init(void) {
  memset(shadow, 0, sizeof(shadow));   // differs from any printable -> first flush paints all
  out_clear();
  set_mode(DISP_BOOT);
}

DispMode display_mode(void) { return mode; }

void display_attach_input(const char* buf, const uint8_t* len, const uint8_t* cursor) {
  in_buf = buf; in_len = len; in_cur = cursor;
}

void display_input_event(void) {
  if (!hal_lcd_present()) return;
#if ADIOS_GFX
  if (mode == DISP_APP) return;               // typing in the shell must not take the LCD away from an animation (found by tools/arcadedev.py)
#endif
  if (mode == DISP_TERMINAL) force = true;
  else if (mode != DISP_VIEW) enter_terminal(mode == DISP_BOOT);
}

void display_out_end(void) {
  if (!hal_lcd_present()) return;
  if (!gen && out_trunc && out_count) {          // never silently drop: mark the cut
    memset(out[out_head], ' ', VCOLS);
    memcpy(out[out_head], "...(cut)", 8);
  }
  src_total = count_lines();
  top = (sel_pending && sel_start < src_total) ? sel_start : 0;
  if (mode == DISP_TERMINAL && (src_total >= 2 || (sel_pending && src_total))) { sel_mode = sel_pending; set_mode(DISP_VIEW); }
  else force = true;
  sel_pending = false;
}

void display_select_next(uint8_t start) { sel_pending = true; sel_start = start; }
bool display_view_selecting(void) { return mode == DISP_VIEW && sel_mode; }
uint8_t display_view_top(void) { return top; }

bool display_view_active(void) { return mode == DISP_VIEW; }

bool display_view_open(void) {
  if (!hal_lcd_present() || mode != DISP_TERMINAL || src_total == 0) return false;
  set_mode(DISP_VIEW);
  return true;
}

void display_view_close(void) { if (mode == DISP_VIEW) { sel_mode = false; set_mode(DISP_TERMINAL); } }

void display_view_key(ViewKey k) {
  uint8_t max_top = sel_mode ? (src_total ? (uint8_t)(src_total - 1) : 0) : (src_total > 2 ? (uint8_t)(src_total - 2) : 0);
  uint8_t before = top;
  switch (k) {
    case VK_UP:   if (top) top--; break;
    case VK_DOWN: if (top < max_top) top++; break;
    case VK_PGUP: top = top > 2 ? (uint8_t)(top - 2) : 0; break;
    case VK_PGDN: top = (top + 2 > max_top) ? max_top : (uint8_t)(top + 2); break;
    case VK_HOME: top = 0; break;
    case VK_END:  top = max_top; break;
  }
  if (top != before) force = true;               // nothing moved -> nothing is redrawn
}

void display_show_status(void) { set_mode(DISP_STATUS); }

void display_clear_output(void) {
  out_clear();
#if ADIOS_GFX
  if (mode == DISP_APP) return;               // Ctrl+L in the shell leaves a running animation alone
#endif
  enter_terminal(false);
}

uint8_t display_show_message(const char* text) {
  uint8_t n = 0;
  while (text[n] && n < DISP_MSG_MAX) { msg[n] = text[n]; n++; }
  msg[n] = 0;
  msg_len = n;
  scroll_pos = 0;
  msg_wrapped = false;
  set_mode(DISP_MESSAGE);
  return n;
}

#if ADIOS_DEBUG
void display_invalidate(void) { memset(shadow, 0, sizeof(shadow)); force = true; }

void display_dump(Print& p) {
  for (uint8_t r = 0; r < LCD_ROWS; r++) {
    p.print('[');
    for (uint8_t c = 0; c < LCD_COLS; c++) p.print(shadow[r][c] ? shadow[r][c] : ' ');
    p.println(']');
  }
  p.print(F("renders=")); p.print(stat_renders);
  p.print(F(" cells=")); p.print(stat_cells);
  p.print(F(" top=")); p.print(top);
  p.print(F(" total=")); p.println(src_total);
}
#endif

// ====================================================================== composing
static void compose_boot(uint32_t t) {
  put_P(0, 0, PSTR("AdiOS v" ADIOS_VERSION_SHORT));
  if (t < BOOT_ANIM_MS) {
    put_P(1, 0, PSTR("BOOT "));
    uint8_t bars = (uint8_t)(t / 80);
    if (bars > 11) bars = 11;
    for (uint8_t i = 0; i < bars; i++) frame[1][5 + i] = '#';
  } else {
    put_P(1, 0, PSTR("SYSTEM READY"));
  }
}

static void compose_terminal(void) {
  char b[VCOLS];
  if (src_total && get_line(top, b)) memcpy(frame[0], b, VCOLS);
  if (src_total > 1) frame[0][LCD_COLS - 1] = '+';       // more output: press Up

  uint8_t n = in_len ? *in_len : 0;
  uint8_t c = in_cur ? *in_cur : 0;
  const uint8_t W = LCD_COLS - 3;                        // 13 text cells (cols 2..14)
  if (n == 0) ws = 0;
  if (c < ws) ws = c;
  else if (c > ws + W - 1) ws = (uint8_t)(c - (W - 1));
  frame[1][0] = ws ? '<' : '>';
  for (uint8_t i = 0; i < W && (uint8_t)(ws + i) < n; i++) frame[1][2 + i] = in_buf[ws + i];
  if ((uint8_t)(ws + W) < n) frame[1][LCD_COLS - 1] = '>';
  cur_col = (uint8_t)(2 + c - ws);
}

static void compose_view(void) {
  char b[VCOLS];
  for (uint8_t r = 0; r < LCD_ROWS; r++)
    if (get_line((uint8_t)(top + r), b)) memcpy(frame[r], b, VCOLS);
  if (sel_mode) frame[0][0] = '>';                       // lines of a selector reserve column 0 for this mark
  frame[0][LCD_COLS - 1] = top ? '^' : ' ';
  frame[1][LCD_COLS - 1] = (top + 2 < src_total) ? 'v' : ' ';
}

static void compose_status(void) {
  char b[16];
  char* p;
  put_P(0, 0, PSTR("UP:"));
  p = fmt_u32(b, hal_uptime_s());
  *p++ = 's'; *p = 0;
  put(0, 3, b);
  put_P(1, 0, PSTR("FREE:"));
  p = fmt_u32(b, hal_mem_gap_now());
  *p++ = 'B'; *p = 0;
  put(1, 5, b);
}

static void compose_message(void) {
  if (msg_len <= LCD_COLS) {
    put(0, 0, msg);
  } else if (msg_len <= 2 * LCD_COLS) {
    for (uint8_t i = 0; i < msg_len; i++) frame[i / LCD_COLS][i % LCD_COLS] = msg[i];
  } else {
    put_P(0, 0, PSTR("MESSAGE:"));
    uint8_t span = msg_len + LCD_COLS;
    for (uint8_t i = 0; i < LCD_COLS; i++) {
      uint8_t idx = (uint8_t)((scroll_pos + i) % span);
      frame[1][i] = idx < msg_len ? msg[idx] : ' ';
    }
  }
}

// ========================================================================== poll
void display_poll(void) {
  if (!hal_lcd_present()) return;
#if ADIOS_GFX
  if (mode == DISP_APP) return;               // an application owns the LCD (gfx_*)
#endif
  uint32_t now = hal_millis();
  uint32_t interval = 0xFFFFFFFFUL;          // terminal/viewer redraw only when forced

  switch (mode) {
    case DISP_BOOT:
      if (time_elapsed(now, mode_start, BOOT_TOTAL_MS)) enter_terminal(true);
      else interval = 100;
      break;
    case DISP_TERMINAL:
    case DISP_VIEW:
      break;
    case DISP_STATUS:
      if (time_elapsed(now, mode_start, OVERLAY_STATUS_MS)) enter_terminal(false);
      else interval = 500;
      break;
    case DISP_MESSAGE:
      if (msg_len > 2 * LCD_COLS ? msg_wrapped : time_elapsed(now, mode_start, OVERLAY_MSG_MS))
        enter_terminal(false);
      else interval = msg_len > 2 * LCD_COLS ? 300 : 1000;
      break;
  }

  if (!force && !time_elapsed(now, last_update, interval)) return;
  force = false;
  last_update = now;

  clear_frame();
  switch (mode) {
    case DISP_BOOT:     compose_boot(now - mode_start); break;
    case DISP_TERMINAL: compose_terminal(); break;
    case DISP_VIEW:     compose_view(); break;
    case DISP_STATUS:   compose_status(); break;
    case DISP_MESSAGE:
      compose_message();
      if (msg_len > 2 * LCD_COLS && ++scroll_pos >= msg_len + LCD_COLS) { scroll_pos = 0; msg_wrapped = true; }
      break;
  }
#if ADIOS_DEBUG
  stat_renders++;
#endif

  bool wrote = frame_differs();
  if (wrote) {
    if (cur_shown) { hal_lcd_cursor(false, 0, 0); cur_shown = false; }   // no cursor hopping while writing
    flush();
  }

  // Hardware cursor: only in entry mode. Writing moves the LCD address, so re-place it.
  if (mode == DISP_TERMINAL) {
    if (wrote || !cur_shown || shown_col != cur_col) {
      hal_lcd_cursor(true, cur_col, 1);
      cur_shown = true;
      shown_col = cur_col;
    }
  } else if (cur_shown) {
    hal_lcd_cursor(false, 0, 0);
    cur_shown = false;
  }
}

#if ADIOS_GFX
static uint8_t gfx_rows[8];
bool gfx_begin(void) {
  if (!hal_lcd_present() || mode == DISP_APP) return false;
  if (cur_shown) { hal_lcd_cursor(false, 0, 0); cur_shown = false; }
  memset(frame, ' ', sizeof(frame));
  memset(shadow, 0xFF, sizeof(shadow));      // custom character 0 must not look "already shown"
  mode = DISP_APP;
  return true;
}
void gfx_end(void) {
  if (mode != DISP_APP) return;
  enter_terminal(false);                     // terminal repaints on the next display_poll
}
bool gfx_active(void) { return mode == DISP_APP; }
void gfx_clear(void) { memset(frame, ' ', sizeof(frame)); }
void gfx_cell(uint8_t col, uint8_t row, uint8_t ch) { if (col < LCD_COLS && row < LCD_ROWS) frame[row][col] = (char)ch; }
void gfx_text(uint8_t col, uint8_t row, const char* s) { while (*s && col < LCD_COLS) gfx_cell(col++, row, (uint8_t)*s++); }
void gfx_glyph(uint8_t slot, const uint8_t* rows_progmem) {
  for (uint8_t i = 0; i < 8; i++) gfx_rows[i] = pgm_read_byte(&rows_progmem[i]);
  hal_lcd_glyph(slot, gfx_rows);
}
void gfx_flush_row(uint8_t r) { if (mode == DISP_APP && r < LCD_ROWS) flush_row(r); }   // one LCD row (<= ~6.5 ms): lets a task spread a full repaint over two scheduler turns
bool gfx_flush(void) {
  if (mode != DISP_APP || !frame_differs()) return false;
  flush();
  return true;
}
#endif

void display_render_now(void) {
  force = true;
  display_poll();
}
