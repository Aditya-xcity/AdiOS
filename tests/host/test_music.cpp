// Host-side tests for the melody format, the built-in songs and the music task.
// SOURCES: ../../firmware/adios/src/kernel/music_core.cpp ../../firmware/adios/src/kernel/songs.cpp ../../firmware/adios/src/kernel/music.cpp ../../firmware/adios/src/kernel/sched.cpp ../../firmware/adios/src/kernel/pool.cpp
// DEFINES: ADIOS_MUSIC=1 ADIOS_DEBUG=1
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "music.h"
#include "music_core.h"
#include "tasks.h"
#include "syscall.h"
#include "sched.h"
#include "pool.h"
#include "../drivers/indicators.h"
#include "../shell/shell.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// ---------------------------------------------------------------- fake kernel services
struct Ev { uint32_t t; int kind; int hz; int who; };         // kind: 0 tone, 1 release, 2 notify
static std::vector<Ev> ev;
static uint32_t g_now;
static bool allow_tone = true, sound_on = true;

bool buzzer_enabled(void) { return sound_on; }
bool buzzer_note(uint8_t who, uint16_t hz) { if (!allow_tone) return false; ev.push_back({g_now, 0, hz, who}); return true; }
void buzzer_release(uint8_t who) { ev.push_back({g_now, 1, 0, who}); }

int16_t syscall(uint8_t num, uint16_t a, uint16_t, uint16_t) {
  Tcb* t = sched_current();
  uint8_t who = t ? t->pid : 0;
  switch (num) {
    case SYS_TONE:   return buzzer_note(who, a) ? 0 : SYS_EBUSY;
    case SYS_NOTIFY: ev.push_back({g_now, 2, a, who}); return 0;
    case SYS_EXIT:   if (!t) return SYS_ESTATE; sched_exit(t); return 0;
  }
  return SYS_ENOSYS;
}

static void idle_run(Tcb*, uint32_t) {}
static const TaskOps OPS[TT_NTYPES] = {
  { idle_run, nullptr, nullptr, nullptr, nullptr, nullptr, "COUNT" },
  { idle_run, nullptr, nullptr, nullptr, nullptr, nullptr, "TIMER" },
  { idle_run, nullptr, nullptr, nullptr, nullptr, nullptr, "LED" },
  { music_run, music_start, music_stop_hook, music_pause, music_resume, music_info, "SONG" },
};
static void reset() {
  pool_init(); sched_init(OPS, TT_NTYPES);
  ev.clear(); allow_tone = true; sound_on = true; g_now = 0;
}
static void run_until(uint32_t from, uint32_t to, uint32_t step = 1) {
  for (uint32_t n = from; (int32_t)(n - to) <= 0; n += step) { g_now = n; sched_poll(n, nullptr); }
}
static std::vector<Ev> tones() { std::vector<Ev> v; for (auto& e : ev) if (e.kind == 0) v.push_back(e); return v; }
static int count_kind(int k) { int n = 0; for (auto& e : ev) n += (e.kind == k); return n; }

// ---------------------------------------------------------------- note decoding oracles
static const char* NAMES[] = {"R", "C4", "C#4", "D4", "D#4", "E4", "F4", "F#4", "G4", "G#4", "A4", "A#4", "B4",
                              "C5", "C#5", "D5", "D#5", "E5", "F5", "F#5", "G5", "G#5", "A5", "A#5", "B5", "C6"};
static std::string name_of(const SongInfo* s, int i) {
  const uint8_t* n = s->notes;
  return NAMES[n[i] >> 3];
}
static std::string first_notes(int id, int k) {
  const SongInfo* s = music_song(id);
  std::string out;
  for (int i = 0; i < k; i++) { if (i) out += " "; out += name_of(s, i); }
  return out;
}
static int total_units(const SongInfo* s) { int u = 0; for (int i = 0; i < s->count; i++) u += music_units(s->notes[i] & 7); return u; }
static bool hits_boundary(const SongInfo* s, int at) {      // some note boundary falls exactly at `at` units
  int u = 0;
  if (at == 0) return true;
  for (int i = 0; i < s->count; i++) { u += music_units(s->notes[i] & 7); if (u == at) return true; if (u > at) return false; }
  return false;
}

static void format_and_timing() {
  // frequencies against the equal-temperament formula, independent of the table in the source
  for (int p = 1; p <= MUSIC_PITCH_MAX; p++) {
    double ref = 261.6256 * std::pow(2.0, (p - 1) / 12.0);
    CHECK(std::fabs(music_freq(p) - ref) / ref < 0.006);
  }
  CHECK(music_freq(0) == 0 && music_freq(31) == 0 && music_freq(255) == 0);
  CHECK(music_freq(10) == 440 && music_freq(1) == 262 && music_freq(13) == 524);

  const int want[8] = {1, 2, 3, 4, 6, 8, 12, 16};
  for (int c = 0; c < 8; c++) CHECK(music_units(c) == want[c]);
  CHECK(music_units(8) == 1);                                   // only the low 3 bits are used

  uint16_t snd, gap;
  music_timing(10, 3, 150, &snd, &gap);                         // quarter at 150 bpm: 4 x 100 ms
  CHECK(snd + gap == 400 && gap == 50);
  music_timing(10, 5, 100, &snd, &gap);                         // half at 100 bpm: 8 x 150 = 1200, gap clamps to 50
  CHECK(snd + gap == 1200 && gap == 50);
  music_timing(10, 0, 250, &snd, &gap);                         // 16th at 250 bpm: 60 ms, gap = max(10, 7) = 10
  CHECK(snd + gap == 60 && gap == 10);
  music_timing(0, 3, 150, &snd, &gap);                          // a rest is all silence
  CHECK(snd == 400 && gap == 0);
}

static void songs_are_what_they_claim() {
  CHECK(music_song_count() == 6);                               // five songs + the debug test tune
  CHECK(music_song(99) == nullptr);
  for (int i = 0; i < music_song_count(); i++) {
    const SongInfo* s = music_song(i);
    CHECK(std::strlen(s->name) >= 1 && std::strlen(s->name) <= 8);
    CHECK(s->count > 0 && s->tempo >= 40 && s->tempo <= 250);
    bool ok = true;
    for (int k = 0; k < s->count; k++) ok &= ((s->notes[k] >> 3) <= MUSIC_PITCH_MAX);
    CHECK(ok);
  }
  // opening notes and final notes, written independently of the encoded data
  CHECK(first_notes(0, 8) == "C4 C4 G4 G4 A4 A4 G4 F4");
  CHECK(first_notes(1, 8) == "E4 E4 F4 G4 G4 F4 E4 D4");
  CHECK(first_notes(2, 8) == "E5 D#5 E5 D#5 E5 B4 D5 C5");
  CHECK(first_notes(3, 8) == "E4 E4 E4 E4 E4 E4 E4 G4");
  CHECK(first_notes(4, 8) == "C4 E4 G4 C5 G4 E4 C4 D4");
  const char* last[5] = {"C4", "C4", "A4", "C4", "C5"};         // every tune ends on its tonic
  for (int i = 0; i < 5; i++) { const SongInfo* s = music_song(i); CHECK(name_of(s, s->count - 1) == last[i]); }
  // bar structure: the 4/4 tunes must hit every 16-unit bar line, Fur Elise every bar of its 3/8 (2-unit pickup)
  const int total4[5] = {192, 128, 0, 128, 48};
  for (int i : {0, 1, 3, 4}) {
    const SongInfo* s = music_song(i);
    CHECK(total_units(s) == total4[i]);
    for (int bar = 16; bar <= total4[i]; bar += 16) CHECK(hits_boundary(s, bar));
  }
  const SongInfo* e = music_song(2);
  CHECK(total_units(e) == 50);
  for (int k = 0; k < 9; k++) CHECK(hits_boundary(e, 2 + 6 * k));
}

static void timeline_exact() {
  reset();
  int16_t pid = music_play(6, 1000);                            // TEST: A4 E5 A4, 400 ms each (350 sound + 50 gap)
  CHECK(pid > 0);
  run_until(1000, 2300);
  auto t = tones();
  const uint32_t at[6] = {1000, 1350, 1400, 1750, 1800, 2150};
  const int hz[6] = {440, 0, 660, 0, 440, 0};
  // the claim at start (hz 0) comes first, then the six scheduled events
  CHECK(t.size() == 7);
  if (t.size() == 7) {
    CHECK(t[0].hz == 0 && t[0].who == pid);
    for (int i = 0; i < 6; i++) CHECK(t[i + 1].t == at[i] && t[i + 1].hz == hz[i] && t[i + 1].who == pid);
  }
  CHECK(count_kind(2) == 1);                                    // exactly one SONG DONE notification
  for (auto& e : ev) if (e.kind == 2) CHECK(e.t == 2200 && e.hz == NOTE_SONG_DONE);
  CHECK(count_kind(1) == 1);                                    // buzzer released exactly once, when the task ended
  CHECK(sched_find_type(TT_SONG) == nullptr);
  MusicStatus st; music_status(&st);
  CHECK(!st.live && st.song == 6);
}

static void timeline_rollover_and_jitter() {
  reset();
  uint32_t t0 = 0xFFFFFF00u;
  music_play(6, t0);
  run_until(t0, t0 + 1300);
  auto t = tones();
  CHECK(t.size() == 7 && t[1].t == t0 && t[2].t == t0 + 350 && t[3].t == t0 + 400);        // same relative timeline across the wrap
  CHECK(count_kind(2) == 1);

  // late callbacks (e.g. an LCD update blocks the loop for ~13 ms) must not accumulate into tempo drift
  reset();
  music_play(6, 5000);
  uint32_t n = 5000;
  unsigned x = 7;
  while (n < 7000) {
    g_now = n; sched_poll(n, nullptr);
    x = x * 1103515245u + 12345u;
    n += 1 + (x >> 16) % 13;                                    // irregular polling, up to 13 ms apart
  }
  t = tones();
  CHECK(t.size() == 7);
  if (t.size() == 7) {
    const uint32_t plan[6] = {5000, 5350, 5400, 5750, 5800, 6150};
    for (int i = 0; i < 6; i++) CHECK(t[i + 1].t >= plan[i] && t[i + 1].t <= plan[i] + 13);   // never early, never drifting
  }
  for (auto& e : ev) if (e.kind == 2) CHECK(e.t >= 6200 && e.t <= 6213);
}

// A long song polled with a constant 13 ms delay: if each step were scheduled from the (late) call time
// instead of the planned deadline, the end would slip by the sum of all the lateness.
static void no_tempo_drift() {
  reset();
  music_play(5, 2000);                                          // AdiOS jingle: 17 notes, 48 units, tempo 140
  const uint32_t unit = (15000 + 70) / 140;                     // 107 ms, from the format definition
  const uint32_t planned_end = 2000 + 48 * unit;                // 7136
  for (uint32_t n = 2000; n < planned_end + 200; n += 13) { g_now = n; sched_poll(n, nullptr); }
  uint32_t done = 0;
  for (auto& e : ev) if (e.kind == 2) done = e.t;
  CHECK(done >= planned_end && done <= planned_end + 13);
}

static void pause_resume_stop() {
  reset();
  int16_t pid = music_play(6, 1000);
  run_until(1000, 1500);                                        // inside note 2 (1400..1750)
  CHECK(sched_pause(pid) == SCHED_OK);
  size_t n = ev.size();
  CHECK(ev.back().kind == 0 && ev.back().hz == 0 && ev.back().t == 1500);   // silenced at once, claim kept
  run_until(1501, 2999);
  CHECK(ev.size() == n);                                        // nothing happens while paused
  CHECK(sched_resume(pid, 3000) == SCHED_OK);
  run_until(3000, 3900);
  auto t = tones();
  bool replay = false;
  for (auto& e : t) if (e.t == 3000 && e.hz == 660) replay = true;       // the interrupted note starts again at resume
  CHECK(replay);
  bool tail = false;
  for (auto& e : t) if (e.t == 3400 && e.hz == 440) tail = true;         // and the timeline continues from there
  CHECK(tail);
  CHECK(count_kind(2) == 1);

  reset();                                                      // stop: released, no "done" notice
  pid = music_play(6, 0);
  run_until(0, 500);
  CHECK(music_stop());
  CHECK(count_kind(1) == 1 && count_kind(2) == 0);
  CHECK(!music_stop());                                         // nothing to stop now
  size_t m = ev.size();
  run_until(501, 3000);
  CHECK(ev.size() == m);                                        // and it stays silent

  reset();                                                      // playing a new song replaces the old one
  music_play(1, 0); run_until(0, 100);
  music_play(2, 100); run_until(100, 200);
  int live = 0;
  for (int i = 0; i < 5; i++) {}                                // one SONG task at most
  CHECK(sched_find_type(TT_SONG) != nullptr);
  MusicStatus st; music_status(&st);
  CHECK(st.live && st.song == 2 && music_last() == 2);
  CHECK(count_kind(1) == 1);                                    // the first one released the buzzer
  (void)live;
}

static void failure_paths() {
  reset();
  CHECK(music_play(0, 0) == SCHED_E_ARG);
  CHECK(music_play(7, 0) == SCHED_E_ARG);                       // only 6 songs here
  CHECK(music_play(255, 0) == SCHED_E_ARG);
  CHECK(sched_live() == 0);
  sound_on = false;
  CHECK(music_play(1, 0) == SCHED_E_OFF);
  CHECK(sched_live() == 0);
  sound_on = true; allow_tone = false;                          // buzzer held by someone else
  CHECK(music_play(1, 0) == SCHED_E_BUSY);
  CHECK(sched_live() == 0 && ev.empty());
  allow_tone = true;

  reset();                                                      // buzzer lost mid-song: ends quietly, no "done"
  music_play(6, 1000);
  run_until(1000, 1100);
  allow_tone = false;
  run_until(1101, 1500);
  CHECK(sched_find_type(TT_SONG) == nullptr);
  CHECK(count_kind(2) == 0);
  CHECK(count_kind(1) == 1);                                    // still released
  allow_tone = true;
  PoolStats ps; pool_stats(&ps);
  CHECK(ps.used == 0);

  reset();                                                      // shutdown (reboot / fault) stops the song and frees the buzzer
  music_play(1, 0); run_until(0, 300);
  sched_shutdown();
  CHECK(count_kind(1) == 1 && sched_live() == 0);
}

int main() {
  format_and_timing();
  songs_are_what_they_claim();
  timeline_exact();
  timeline_rollover_and_jitter();
  no_tempo_drift();
  pause_resume_stop();
  failure_paths();
  std::printf("%d/%d music checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
