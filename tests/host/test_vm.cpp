// Host-side tests for the virtual-memory manager, using a synthetic backend (no real link involved).
// The backend is a test double: it only stores bytes and can fail, disconnect or lose its session.
// SOURCES: ../../firmware/adios/src/kernel/vm.cpp ../../firmware/adios/src/kernel/pool.cpp
// DEFINES: ADIOS_VM=1
#include <cstdio>
#include <cstring>
#include <vector>
#include "vm.h"
#include "pool.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

struct Synth {
  std::vector<uint8_t> mem;
  std::vector<uint8_t> present;            // page has been written since the "session" began
  bool down = false, lost_mode = false;
  int fail_reads = 0, fail_writes = 0;
  unsigned reads = 0, writes = 0;
  std::vector<uint32_t> write_log;
  explicit Synth(size_t cap) : mem(cap, 0), present(cap / VM_PAGE_SIZE + 1, 0) {}
};
static int8_t be_read(void* c, uint32_t a, uint8_t* d, uint8_t n) {
  Synth* s = (Synth*)c; s->reads++;
  if (s->down) return BE_E_IO;
  if (s->fail_reads > 0) { s->fail_reads--; return BE_E_IO; }
  if (s->lost_mode && !s->present[a / VM_PAGE_SIZE]) return BE_E_LOST;
  std::memcpy(d, &s->mem[a], n);
  return BE_OK;
}
static int8_t be_write(void* c, uint32_t a, const uint8_t* d, uint8_t n) {
  Synth* s = (Synth*)c; s->writes++; s->write_log.push_back(a);
  if (s->down) return BE_E_IO;
  if (s->fail_writes > 0) { s->fail_writes--; return BE_E_IO; }
  std::memcpy(&s->mem[a], d, n);                        // all-or-nothing
  s->present[a / VM_PAGE_SIZE] = 1;
  return BE_OK;
}
static VmBackend backend(Synth* s) { return VmBackend{be_read, be_write, s}; }

static void touch_pages(const std::vector<int>& pages) {
  uint8_t b;
  for (int p : pages) vm_read((uint32_t)p * VM_PAGE_SIZE, &b, 1);
}
static uint32_t faults_for(uint8_t policy, uint8_t frames, const std::vector<int>& trace) {
  pool_init();
  Synth s(64 * 1024); VmBackend be = backend(&s);
  CHECK(vm_init(&be, s.mem.size(), policy, frames) == VM_OK);
  touch_pages(trace);
  VmStats st; vm_stats(&st);
  CHECK(st.hits + st.faults == trace.size());                   // every access is a hit or a fault, never both
  vm_shutdown();
  return st.faults;
}

static void replacement_policies() {
  // Belady's classic trace: the textbook fault counts are FIFO 3 frames = 9, FIFO 4 frames = 10
  // (more memory, more faults), LRU 3 frames = 10, LRU 4 frames = 8.
  std::vector<int> belady = {1, 2, 3, 4, 1, 2, 5, 1, 2, 3, 4, 5};
  CHECK(faults_for(VM_FIFO, 3, belady) == 9);
  CHECK(faults_for(VM_FIFO, 4, belady) == 10);
  CHECK(faults_for(VM_LRU, 3, belady) == 10);
  CHECK(faults_for(VM_LRU, 4, belady) == 8);

  // 1 2 3 4 1 5 then 1 again: LRU keeps the recently used page 1, FIFO evicted it as the oldest arrival
  std::vector<int> t = {1, 2, 3, 4, 1, 5};
  auto again = [&](uint8_t policy) {
    pool_init();
    Synth s(64 * 1024); VmBackend be = backend(&s);
    vm_init(&be, s.mem.size(), policy, 4);
    touch_pages(t);
    VmStats a; vm_stats(&a);
    touch_pages({1});
    VmStats b; vm_stats(&b);
    vm_shutdown();
    return b.faults - a.faults;
  };
  CHECK(again(VM_FIFO) == 1);
  CHECK(again(VM_LRU) == 0);

  // sequential scan larger than the cache: every access to a new page faults, under both policies
  std::vector<int> scan; for (int i = 0; i < 50; i++) scan.push_back(i);
  CHECK(faults_for(VM_FIFO, 8, scan) == 50 && faults_for(VM_LRU, 8, scan) == 50);
  // working set that fits: only the first pass faults
  std::vector<int> loop; for (int r = 0; r < 5; r++) for (int i = 0; i < 8; i++) loop.push_back(i);
  CHECK(faults_for(VM_FIFO, 8, loop) == 8 && faults_for(VM_LRU, 8, loop) == 8);
  // cyclic scan of frames+1 pages defeats both (every access misses)
  std::vector<int> cyc; for (int r = 0; r < 6; r++) for (int i = 0; i < 9; i++) cyc.push_back(i);
  CHECK(faults_for(VM_LRU, 8, cyc) == 54 && faults_for(VM_FIFO, 8, cyc) == 54);
}

static void dirty_tracking() {
  pool_init();
  Synth s(64 * 1024); VmBackend be = backend(&s);
  vm_init(&be, s.mem.size(), VM_LRU, 4);
  uint8_t b = 0x5A;
  CHECK(vm_write(5, &b, 1) == VM_OK);                          // page 0 dirty
  VmStats st; vm_stats(&st);
  CHECK(st.dirty == 1 && st.writebacks == 0 && s.writes == 0); // write-back, not write-through
  touch_pages({1, 2, 3});                                      // fills the 4 frames
  CHECK(s.writes == 0);
  touch_pages({4});                                            // evicts page 0 (dirty): exactly one write-back
  CHECK(s.writes == 1 && s.write_log[0] == 0 && s.mem[5] == 0x5A);
  touch_pages({5, 6, 7, 8});                                   // evicting clean pages writes nothing
  CHECK(s.writes == 1);
  vm_write(100, &b, 1); vm_write(200, &b, 1);                  // pages 3 and 6: two dirty frames
  CHECK(vm_sync() == VM_OK);
  CHECK(s.writes == 3);                                        // each dirty frame once
  vm_stats(&st); CHECK(st.dirty == 0);
  CHECK(vm_sync() == VM_OK && s.writes == 3);                  // a second sync has nothing to do
  vm_shutdown();
}

static void model_based(uint8_t policy) {
  pool_init();
  const size_t CAP = 8 * 1024;
  Synth s(CAP); VmBackend be = backend(&s);
  std::vector<uint8_t> shadow(CAP, 0);
  CHECK(vm_init(&be, CAP, policy, 8) == VM_OK);
  unsigned x = 4242 + policy;
  auto rnd = [&]() { x = x * 1664525u + 1013904223u; return x >> 8; };
  int bad = 0;
  for (int i = 0; i < 40000; i++) {
    unsigned op = rnd() % 100;
    uint32_t addr = rnd() % CAP;
    uint16_t n = 1 + rnd() % 100;
    if (addr + n > CAP) n = (uint16_t)(CAP - addr);
    if (op < 40) {
      uint8_t buf[100]; for (int k = 0; k < n; k++) buf[k] = (uint8_t)rnd();
      if (vm_write(addr, buf, n) != VM_OK) bad++;
      std::memcpy(&shadow[addr], buf, n);
    } else if (op < 90) {
      uint8_t buf[100];
      if (vm_read(addr, buf, n) != VM_OK) bad++;
      else if (std::memcmp(buf, &shadow[addr], n) != 0) bad++;
    } else if (op < 93) { if (vm_sync() != VM_OK) bad++; }
    else if (op < 96) vm_drop_clean();
    else if (op < 98) { if (vm_set_frames(1 + rnd() % 8) != VM_OK) bad++; }
    else vm_set_policy(rnd() % 2);
  }
  CHECK(bad == 0);
  CHECK(vm_set_frames(8) == VM_OK);
  CHECK(vm_sync() == VM_OK);
  CHECK(std::memcmp(s.mem.data(), shadow.data(), CAP) == 0);   // nothing lost, nothing corrupted
  vm_shutdown();
}

static void boundaries_and_args() {
  pool_init();
  Synth s(1000); VmBackend be = backend(&s);                   // capacity not a multiple of the page size
  uint8_t b[64];
  CHECK(vm_init(nullptr, 1000, VM_LRU, 4) == VM_E_ARG);
  CHECK(vm_init(&be, 1000, VM_LRU, 0) == VM_E_ARG);
  CHECK(vm_init(&be, 1000, VM_LRU, 9) == VM_E_ARG);
  CHECK(vm_init(&be, 0, VM_LRU, 4) == VM_E_ARG);
  CHECK(vm_init(&be, 1000, 2, 4) == VM_E_ARG);
  CHECK(vm_init(&be, (uint32_t)65536 * VM_PAGE_SIZE, VM_LRU, 4) == VM_E_ARG);   // beyond 16-bit page tags
  CHECK(vm_init(&be, 1000, VM_LRU, 4) == VM_OK);
  CHECK(vm_read(1000, b, 1) == VM_E_RANGE);
  CHECK(vm_read(999, b, 1) == VM_OK);
  CHECK(vm_read(999, b, 2) == VM_E_RANGE);
  CHECK(vm_read(0xFFFFFFFFu, b, 2) == VM_E_RANGE);
  CHECK(vm_write(990, b, 11) == VM_E_RANGE && s.writes == 0);
  CHECK(vm_read(5000, b, 0) == VM_OK);                          // empty access is a no-op
  CHECK(vm_read(0, nullptr, 4) == VM_E_ARG && vm_write(0, nullptr, 4) == VM_E_ARG);
  for (int i = 0; i < 64; i++) b[i] = (uint8_t)(i + 1);
  CHECK(vm_write(20, b, 64) == VM_OK);                          // spans three pages (20..83)
  uint8_t r[64] = {0};
  CHECK(vm_read(20, r, 64) == VM_OK && std::memcmp(b, r, 64) == 0);
  vm_shutdown();

  pool_init();                                                   // pool cannot supply the frames
  uint8_t keep[8];
  for (int i = 0; i < 6; i++) pool_alloc(0, 32, &keep[i]);
  CHECK(vm_init(&be, 1000, VM_LRU, 4) == VM_E_NOMEM);
  PoolStats ps; pool_stats(&ps);
  CHECK(ps.used == 6);                                           // the partial attempt released what it took
  CHECK(vm_init(&be, 1000, VM_LRU, 2) == VM_OK);
  pool_stats(&ps); CHECK(ps.used == 8);
  vm_shutdown();
  pool_stats(&ps); CHECK(ps.used == 6);
}

static void failures_and_recovery() {
  // a failed write-back must keep the data: the frame is pinned, still readable, and saved by a later sync
  pool_init();
  Synth s(64 * 1024); VmBackend be = backend(&s);
  vm_init(&be, s.mem.size(), VM_LRU, 2);
  uint8_t v1 = 11, v2 = 22, r = 0;
  vm_write(0, &v1, 1); vm_write(32, &v2, 1);                    // two dirty frames, cache full
  s.fail_writes = 1000;                                         // the store still answers reads but refuses writes
  CHECK(vm_read(64, &r, 1) != VM_OK);                           // needs a frame; both victims fail to write back
  VmStats st; vm_stats(&st);
  CHECK(st.wb_failures >= 1 && st.pinned >= 1);
  CHECK(vm_read(0, &r, 1) == VM_OK && r == 11);                 // the data is still served from the cache
  CHECK(vm_read(32, &r, 1) == VM_OK && r == 22);
  uint8_t v3 = 33;
  CHECK(vm_write(1, &v3, 1) == VM_OK);                          // writing a resident page works while offline
  s.fail_writes = 0; vm_set_online(true);
  CHECK(vm_sync() == VM_OK);
  CHECK(s.mem[0] == 11 && s.mem[1] == 33 && s.mem[32] == 22);   // nothing was lost
  vm_stats(&st); CHECK(st.pinned == 0 && st.dirty == 0);
  vm_shutdown();

  // reads: a failed fetch changes nothing; repeated failures turn the manager offline and stop stalling
  pool_init();
  Synth s2(64 * 1024); VmBackend be2 = backend(&s2);
  vm_init(&be2, s2.mem.size(), VM_LRU, 4);
  s2.mem[40] = 77;
  s2.fail_reads = 1;
  CHECK(vm_read(40, &r, 1) == VM_E_OFFLINE);
  vm_stats(&st); CHECK(st.resident == 0 && !st.offline);        // one failure: not offline yet, nothing resident
  CHECK(vm_read(40, &r, 1) == VM_OK && r == 77);
  s2.down = true;
  for (int i = 0; i < 3; i++) vm_read(1000 + 32 * i, &r, 1);    // three consecutive misses fail
  vm_stats(&st); CHECK(st.offline && st.io_errors == 4);
  unsigned before = s2.reads;
  CHECK(vm_read(5000, &r, 1) == VM_E_OFFLINE);
  CHECK(s2.reads == before);                                    // offline: no further backend calls
  CHECK(vm_read(40, &r, 1) == VM_OK && r == 77);                // hits still work offline
  s2.down = false; vm_set_online(true);
  CHECK(vm_read(1000, &r, 1) == VM_OK);                         // recovers
  vm_shutdown();

  // a failed fetch into a full cache may drop the victim from the cache but never loses its data
  pool_init();
  Synth s4(64 * 1024); VmBackend be4 = backend(&s4);
  vm_init(&be4, s4.mem.size(), VM_LRU, 2);
  { uint8_t d1 = 0x11, d2 = 0x22; vm_write(0, &d1, 1); vm_write(32, &d2, 1); }   // two dirty frames, cache full
  s4.fail_reads = 1;
  CHECK(vm_read(5 * 32, &r, 1) == VM_E_OFFLINE);                // victim (page 0, the LRU) written back, then the fetch failed
  CHECK(s4.mem[0] == 0x11);                                     // its data reached the store before the frame was reused
  CHECK(vm_sync() == VM_OK && s4.mem[32] == 0x22);              // the other dirty page is still cached and still saved
  CHECK(vm_read(0, &r, 1) == VM_OK && r == 0x11);               // and reads back
  vm_shutdown();

  // all frames pinned: a miss reports an error, nothing is dropped
  pool_init();
  Synth s3(64 * 1024); VmBackend be3 = backend(&s3);
  vm_init(&be3, s3.mem.size(), VM_FIFO, 1);
  uint8_t a = 5;
  vm_write(0, &a, 1);
  s3.fail_writes = 100;
  CHECK(vm_read(64, &r, 1) != VM_OK);
  CHECK(vm_read(0, &r, 1) == VM_OK && r == 5);
  s3.fail_writes = 0;
  vm_set_online(true);
  CHECK(vm_read(64, &r, 1) == VM_OK);                           // after the link is back the miss succeeds
  CHECK(s3.mem[0] == 5);                                        // and the earlier write reached the store
  vm_shutdown();
}

static void lost_session() {
  pool_init();
  Synth s(64 * 1024); VmBackend be = backend(&s);
  vm_init(&be, s.mem.size(), VM_LRU, 4);
  uint8_t a = 9, r = 0;
  vm_write(0, &a, 1);                                           // page 0 resident and dirty
  s.lost_mode = true;                                           // the host lost everything (bridge restarted)
  uint8_t sentinel = 0xEE;
  CHECK(vm_read(500, &sentinel, 1) == VM_E_LOST);               // never zero-filled
  CHECK(sentinel == 0xEE);
  VmStats st; vm_stats(&st); CHECK(!st.offline && st.io_errors == 0);   // the link itself is fine
  CHECK(vm_read(0, &r, 1) == VM_OK && r == 9);                  // resident data survives
  CHECK(vm_write(500, &a, 1) == VM_E_LOST);                     // a partial write cannot invent the rest
  uint8_t page[VM_PAGE_SIZE]; std::memset(page, 0xC3, sizeof(page));
  unsigned reads_before = s.reads;
  CHECK(vm_write(480, page, VM_PAGE_SIZE) == VM_OK);            // a full page can be re-created
  CHECK(s.reads == reads_before);                               // ... without fetching what is about to be overwritten
  { uint8_t part = 7; unsigned r0 = s.reads; s.lost_mode = false; vm_write(1000, &part, 1); CHECK(s.reads == r0 + 1); s.lost_mode = true; }   // a partial write still fetches
  uint8_t back[VM_PAGE_SIZE];
  CHECK(vm_read(480, back, VM_PAGE_SIZE) == VM_OK && std::memcmp(back, page, VM_PAGE_SIZE) == 0);
  CHECK(vm_sync() == VM_OK && s.mem[480] == 0xC3 && s.mem[0] == 9);
  vm_shutdown();
}

static void metadata_budget() {
  unsigned b = vm_metadata_bytes();
  std::printf("      (VM manager metadata on AVR: %u bytes; frames' data live in the shared pool)\n", b);
  CHECK(b <= 100);
}

// phase 8: the inspection API behind `vmstat` / `swap` (policy getter, frame count, per-frame info, stats reset)
static void inspection_api() {
  pool_init();
  Synth s(64 * 1024); VmBackend be = backend(&s);
  CHECK(vm_init(&be, s.mem.size(), VM_LRU, 4) == VM_OK);
  CHECK(vm_policy() == VM_LRU && vm_frames() == 4);
  vm_set_policy(VM_FIFO); CHECK(vm_policy() == VM_FIFO);
  uint8_t v = 0x77; CHECK(vm_write(3 * VM_PAGE_SIZE, &v, 1) == VM_OK);       // page 3: resident and dirty
  uint8_t b; CHECK(vm_read(9 * VM_PAGE_SIZE, &b, 1) == VM_OK);               // page 9: resident and clean
  VmFrameInfo fi; int dirty = 0, clean = 0, valid = 0;
  for (uint8_t i = 0; i < vm_frames(); i++) {
    vm_frame_info(i, &fi);
    if (!fi.valid) continue;
    valid++;
    if (fi.vpage == 3) { CHECK(fi.dirty == 1 && fi.pinned == 0); dirty++; }
    if (fi.vpage == 9) { CHECK(fi.dirty == 0); clean++; }
  }
  CHECK(valid == 2 && dirty == 1 && clean == 1);
  vm_frame_info(7, &fi); CHECK(fi.valid == 0 && fi.vpage == 0);               // a slot beyond the frames in use reads as empty
  VmStats st; vm_stats(&st); CHECK(st.faults == 2 && st.resident == 2 && st.dirty == 1);
  vm_reset_stats(); vm_stats(&st); CHECK(st.hits == 0 && st.faults == 0 && st.evictions == 0 && st.resident == 2);   // counters reset, cache contents kept
  CHECK(vm_set_frames(2) == VM_OK && vm_frames() == 2);
  vm_shutdown();
}

int main() {
  replacement_policies();
  dirty_tracking();
  model_based(VM_FIFO);
  model_based(VM_LRU);
  boundaries_and_args();
  failures_and_recovery();
  lost_session();
  metadata_budget();
  inspection_api();
  std::printf("%d/%d vm checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
