#include "shell.h"
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../drivers/display.h"
#include "../kernel/arcade.h"
#include "../kernel/tasks.h"
#include "../utils/tokenize.h"
#include <string.h>
#include <avr/pgmspace.h>
#if ADIOS_MUSIC
#include "../kernel/music.h"
#endif
#if ADIOS_VM
#include "../kernel/xmem.h"
#endif

#define CON (hal_console())

// The one and only input buffer. The LCD renders it directly.
static char    line[SHELL_LINE_MAX];
static uint8_t len;
static uint8_t cur;                      // cursor position, 0..len
static bool    overflow;
static bool    last_was_cr;
static bool    alerts = ALERTS_DEFAULT;

static void prompt(void) { CON.print(F("adi@uno:/> ")); }

bool shell_alerts(void) { return alerts; }
void shell_alerts_set(bool on) { alerts = on; }

void shell_init(void) {
  len = 0; cur = 0;
  overflow = false;
  last_was_cr = false;
  display_attach_input(line, &len, &cur);
  prompt();
}

void shell_error_notify(void) {
  if (!alerts) return;
  led_pulse(HAL_LED_RED, 300);
  buzzer_play(BZ_ERROR);
}

// ---- line editing; the serial echo mirrors every edit so any terminal stays in sync ----
static void redraw_line(void) {          // prompt + text, cursor back at its position
  prompt();
  for (uint8_t i = 0; i < len; i++) CON.write(line[i]);
  for (uint8_t i = cur; i < len; i++) CON.write('\b');
}

static const char note_msgs[] PROGMEM = "TIMER DONE\0SONG DONE\0LINK LOST, 9600\0PROGRAM DONE\0GAME ENDED";

// While a command runs (it may yield to the scheduler during a memory transfer) a notification would
// land inside the command's output, so up to two are held and delivered after the command.
static bool    in_exec;
static uint8_t pend_pid[2], pend_code[2], npend;

// Prints on the serial console only (output capture is off outside commands), then restores the
// prompt and the half-typed line so the user's editing is not lost.
void shell_notify(uint8_t pid, uint8_t code) {
  if (code >= NOTE_COUNT) return;
  if (in_exec) {
    if (npend < 2) { pend_pid[npend] = pid; pend_code[npend] = code; npend++; }
    return;
  }
  CON.println();
  CON.print('['); CON.print(pid); CON.print(F("] "));
  const char* m = note_msgs;
  for (uint8_t i = 0; i < code; i++) m += strlen_P(m) + 1;
  CON.println((const __FlashStringHelper*)m);
  redraw_line();
}

// Bytes a task line needs on the serial TX ring: CRLF + text + CRLF + prompt (+ the half-typed line when it is redrawn).
static uint8_t task_print_bytes(uint8_t n) { return (uint8_t)(2 + n + 2 + 11 + len + (len - cur)); }
static bool    task_print_redraws(uint8_t n) { return task_print_bytes(n) < 60; }

// True when printing n characters now cannot block (the UART ring has room). A task that is told no simply tries again on its next turn.
bool shell_task_can_print(uint8_t n) {
  if (in_exec) return false;
  uint8_t need = task_print_redraws(n) ? task_print_bytes(n) : (uint8_t)(2 + n + 2 + 11);
  return uart.availableForWrite() >= need;
}

void shell_task_print(const char* text, uint8_t n) {
  if (in_exec) return;                                   // tasks only run between commands, so this is only a guard
  CON.println();
  for (uint8_t i = 0; i < n; i++) CON.write(text[i]);
  CON.println();
  if (task_print_redraws(n)) redraw_line(); else prompt();   // a very long typed line is kept (and shown on the LCD) but not re-echoed
}

#if ADIOS_MUSIC
// Result of a selector action, shown like any command output (LCD row 0 + serial), then the prompt is restored.
static void song_feedback(bool stop, uint8_t idx) {
  CON.println();
  display_out_begin();
  hal_console_capture(true);
  if (stop) CON.println(music_stop() ? F("STOPPED") : F("NOT PLAYING"));
  else {
    int16_t r = music_play((uint8_t)(idx + 1), hal_millis());
    if (r > 0) { CON.print(F("PLAY ")); CON.println(idx + 1); } else commands_print_sched_error((int8_t)r);
  }
  hal_console_capture(false);
  display_out_end();
  redraw_line();
}
#endif

static void insert_char(char c) {
  if (len >= SHELL_LINE_MAX - 1 || overflow) { overflow = true; return; }   // never truncate silently
  memmove(&line[cur + 1], &line[cur], len - cur);
  line[cur++] = c;
  len++;
  CON.write(c);
  for (uint8_t i = cur; i < len; i++) CON.write(line[i]);
  for (uint8_t i = cur; i < len; i++) CON.write('\b');
}

static void backspace(void) {
  if (!cur) return;
  memmove(&line[cur - 1], &line[cur], len - cur);
  cur--; len--;
  CON.write('\b');
  for (uint8_t i = cur; i < len; i++) CON.write(line[i]);
  CON.write(' ');
  for (uint8_t i = cur; i <= len; i++) CON.write('\b');
}

static void go_home(void) { while (cur) { cur--; CON.write('\b'); } }
static void go_end(void)  { while (cur < len) CON.write(line[cur++]); }

static void erase_line(void) {
  go_end();
  while (len) { len--; CON.print(F("\b \b")); }
  cur = 0;
  overflow = false;
}

static void execute(void) {
  CON.println();
  in_exec = true;
  // Mirror everything the command prints to the LCD output area as well.
  display_out_begin();
  hal_console_capture(true);

  if (overflow) {
    CON.print(F("INPUT TOO LONG (max "));
    CON.print(SHELL_LINE_MAX - 1);
    CON.println(')');
    shell_error_notify();
  } else {
    line[len] = 0;
#if ADIOS_LANG
    if (commands_edit_line(line)) { /* a numbered line was stored (or refused with a message) */ } else
#endif
    {
    char* argv[SHELL_ARGV_MAX];
    uint8_t argc;
    int8_t t = tokenize_line(line, argv, SHELL_ARGV_MAX, &argc);
    if (t == TOK_TOO_MANY) {
      CON.print(F("TOO MANY ARGS (max "));
      CON.print(SHELL_ARGV_MAX);
      CON.println(')');
      shell_error_notify();
    } else if (t == TOK_UNTERMINATED) {
      CON.println(F("UNTERMINATED QUOTE"));
      shell_error_notify();
    } else if (argc > 0) {
      int8_t rc = commands_dispatch(argc, argv);
      if (rc == CMD_UNKNOWN) {
        CON.print(F("UNKNOWN: "));
        CON.println(argv[0]);
      }
      if (rc != 0) shell_error_notify();
    }
    }
  }

  hal_console_capture(false);
  display_out_end();                     // opens the viewer when output has >= 2 lines
  len = 0; cur = 0;
  overflow = false;
  in_exec = false;
  prompt();
  for (uint8_t i = 0; i < npend; i++) shell_notify(pend_pid[i], pend_code[i]);   // after the prompt, like any background event
  npend = 0;
}

static bool viewer_key(char c, ViewKey* k) {
  switch (c) {
    case K_UP:   *k = VK_UP;   return true;
    case K_DOWN: *k = VK_DOWN; return true;
    case K_PGUP: *k = VK_PGUP; return true;
    case K_PGDN: *k = VK_PGDN; return true;
    case K_HOME: *k = VK_HOME; return true;
    case K_END:  *k = VK_END;  return true;
  }
  return false;
}

void shell_poll(void) {
  Stream& con = CON;
  for (uint8_t n = 0; n < SHELL_BYTES_PER_POLL; n++) {
#if ADIOS_VM
    int16_t ci = xmem_getc();              // raw UART, or KEY frames once the link is up
    if (ci < 0) break;
    char c = (char)ci;
#else
    if (!con.available()) break;
    char c = (char)con.read();
#endif

    if (c == '\n' && last_was_cr) { last_was_cr = false; continue; }   // CRLF -> one EOL
    last_was_cr = (c == '\r');
#if ADIOS_GFX
    if (app_keys_active()) { app_key((uint8_t)c); continue; }          // a game owns the keyboard (Esc / Ctrl+C end it)
#endif

#if ADIOS_DEBUG
    if (c == K_DUMP) {                                                 // diagnostic builds only
      con.println();
      display_dump(con);
      redraw_line();
      continue;
    }
#endif

    // ---------------- viewer mode: manual scrolling only ----------------
    if (display_view_active()) {
#if ADIOS_MUSIC
      if (display_view_selecting()) {
        if (c == '\r' || c == '\n') { uint8_t sel = display_view_top(); display_view_close(); song_feedback(false, sel); continue; }
        if (c == K_CTRL_C) { display_view_close(); song_feedback(true, 0); continue; }
      }
#endif
      ViewKey vk;
      if (viewer_key(c, &vk)) { display_view_key(vk); continue; }
      if (c == K_ESC || c == K_CTRL_C || c == '\r' || c == '\n') { display_view_close(); continue; }
      if (c == K_CLEAR) { /* handled below */ }
      else if (c >= 0x20 && c <= 0x7E) display_view_close();           // typing leaves the viewer, key is kept
      else continue;
    }

    // ---------------- entry mode: command editing ----------------
    display_input_event();
    if (c == '\r' || c == '\n') {
      execute();
    } else if (c == K_BS || c == 0x7F) {
      backspace();
    } else if (c == K_LEFT)  { if (cur) { cur--; con.write('\b'); } }
    else if (c == K_RIGHT)   { if (cur < len) con.write(line[cur++]); }
    else if (c == K_HOME)    { go_home(); }
    else if (c == K_END)     { go_end(); }
    else if (c == K_UP || c == K_PGUP) { display_view_open(); }
    else if (c == K_KILL || c == K_ESC) { erase_line(); }
    else if (c == K_CLEAR) {
      display_clear_output();
      con.print(F("\x1b[2J\x1b[H"));
      redraw_line();
    } else if (c == K_CTRL_C) {
      con.println(F("^C"));
      len = 0; cur = 0; overflow = false;
      prompt();
    } else if (c >= 0x20 && c <= 0x7E) {
      insert_char(c);
    }
    // other control bytes (incl. K_DOWN/K_PGDN in entry mode and 0x1E) are ignored
  }
}
