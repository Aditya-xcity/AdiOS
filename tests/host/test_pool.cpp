// Host-side unit tests for the real allocator source (firmware/adios/src/kernel/pool.cpp).
// SOURCES: ../../firmware/adios/src/kernel/pool.cpp
// DEFINES: POOL_TEST_HOOKS
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "pool.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint8_t A(uint8_t owner, uint16_t size, int8_t* rc = nullptr) {
  uint8_t h = 0xEE;
  int8_t r = pool_alloc(owner, size, &h);
  if (rc) *rc = r;
  return h;
}

static void sizes_and_exhaustion() {
  pool_init();
  uint8_t h; PoolStats s;
  CHECK(pool_alloc(0, 0, &h) == POOL_E_SIZE);
  CHECK(pool_alloc(0, 257, &h) == POOL_E_SIZE);
  CHECK(pool_alloc(0, 65535, &h) == POOL_E_SIZE);
  CHECK(pool_alloc(16, 8, &h) == POOL_E_SIZE);                 // owner out of range
  CHECK(pool_alloc(0, 8, nullptr) == POOL_E_SIZE);
  CHECK(pool_alloc(0, 1, &h) == POOL_OK);
  pool_stats(&s); CHECK(s.used == 1);
  CHECK(pool_alloc(0, 32, &h) == POOL_OK);                     // exactly one block
  pool_stats(&s); CHECK(s.used == 2);
  CHECK(pool_alloc(0, 33, &h) == POOL_OK);                     // two blocks
  pool_stats(&s); CHECK(s.used == 4);
  pool_init();
  CHECK(pool_alloc(1, 256, &h) == POOL_OK);                    // whole pool
  pool_stats(&s); CHECK(s.used == 8 && s.free_blocks == 0 && s.largest_free == 0);
  CHECK(pool_alloc(1, 1, &h) == POOL_E_NOMEM);
  pool_stats(&s); CHECK(s.alloc_fail == 1);
  CHECK(pool_free(1, h) == POOL_OK);                           // h is the whole-pool handle? re-check below
  pool_init();
  uint8_t hs[8];
  for (int i = 0; i < 8; i++) { CHECK(pool_alloc(2, 32, &hs[i]) == POOL_OK); }
  CHECK(pool_alloc(2, 1, &h) == POOL_E_NOMEM);
  pool_stats(&s); CHECK(s.used == 8 && s.peak_used == 8 && s.alloc_ok == 8);
  CHECK(pool_check());
}

static void reuse_and_fragmentation() {
  pool_init();
  uint8_t a = A(0, 32), b = A(0, 32), c = A(0, 32);
  (void)a; (void)c;
  CHECK(pool_free(0, b) == POOL_OK);
  uint8_t d = A(0, 32);
  CHECK((d & 7) == (b & 7));                                   // first fit reuses the hole
  CHECK(d != b);                                               // ... under a new generation

  pool_init();
  uint8_t h[8];
  for (int i = 0; i < 8; i++) h[i] = A(0, 32);
  CHECK(pool_free(0, h[1]) == POOL_OK);
  CHECK(pool_free(0, h[3]) == POOL_OK);
  CHECK(pool_free(0, h[5]) == POOL_OK);
  PoolStats s; pool_stats(&s);
  CHECK(s.free_blocks == 3 && s.largest_free == 1);
  uint8_t x; CHECK(pool_alloc(0, 64, &x) == POOL_E_NOMEM);     // enough free blocks, no contiguous run
  CHECK(pool_free(0, h[2]) == POOL_OK);
  pool_stats(&s); CHECK(s.largest_free == 3);
  CHECK(pool_alloc(0, 96, &x) == POOL_OK);                     // blocks 1..3
  CHECK((x & 7) == 1);
  CHECK(pool_check());
}

static void handles_and_ownership() {
  pool_init();
  uint8_t h1 = A(1, 40);                                       // 2 blocks (0,1)
  CHECK(pool_free(1, h1) == POOL_OK);
  CHECK(pool_free(1, h1) == POOL_E_DOUBLE);                    // block is free again
  uint8_t h2 = A(1, 8);                                        // reuses block 0, new generation
  CHECK((h2 & 7) == (h1 & 7) && h2 != h1);
  CHECK(pool_free(1, h1) == POOL_E_HANDLE);                    // stale handle after reuse
  CHECK(pool_free(1, h2) == POOL_OK);

  pool_init();
  uint8_t big = A(1, 64);                                      // blocks 0-1
  CHECK(pool_free(1, (uint8_t)(big + 1)) == POOL_E_HANDLE);    // inside a run, not a head
  CHECK(pool_free(1, 64) == POOL_E_HANDLE);
  CHECK(pool_free(1, 255) == POOL_E_HANDLE);
  CHECK(pool_free(1, 7) == POOL_E_DOUBLE);                     // never allocated
  CHECK(pool_free(2, big) == POOL_E_OWNER);                    // someone else's
  CHECK(pool_owner_of(big) == 1);
  CHECK(pool_owner_of(7) == 0xFF && pool_owner_of(200) == 0xFF);
  uint8_t buf[4] = {1, 2, 3, 4};
  CHECK(pool_write(2, big, 0, buf, 4) == POOL_E_OWNER);
  CHECK(pool_read(2, big, 0, buf, 4) == POOL_E_OWNER);
  CHECK(pool_write(1, big, 0, buf, 4) == POOL_OK);
  CHECK(pool_free(1, big) == POOL_OK);
}

static void bounds_and_zeroing() {
  pool_init();
  uint8_t h = A(3, 40);                                        // capacity is 2 blocks = 64 bytes
  uint8_t b[8], w[8];
  for (int i = 0; i < 8; i++) w[i] = (uint8_t)(0xA0 + i);
  CHECK(pool_write(3, h, 63, w, 1) == POOL_OK);                // last byte
  CHECK(pool_write(3, h, 64, w, 1) == POOL_E_RANGE);           // one past the end
  CHECK(pool_write(3, h, 60, w, 5) == POOL_E_RANGE);           // straddles the end
  CHECK(pool_write(3, h, 56, w, 8) == POOL_OK);
  CHECK(pool_write(3, h, 65535, w, 1) == POOL_E_RANGE);
  CHECK(pool_read(3, h, 64, b, 0) == POOL_OK);                 // empty read at the end is fine
  CHECK(pool_read(3, h, 63, b, 1) == POOL_OK);                 // last byte is readable
  CHECK(pool_read(3, h, 64, b, 1) == POOL_E_RANGE);            // reads have the same bounds as writes
  CHECK(pool_read(3, h, 60, b, 5) == POOL_E_RANGE);
  CHECK(pool_read(3, h, 0, b, 8) == POOL_OK);
  CHECK(pool_read(3, h, 65535, b, 1) == POOL_E_RANGE);
  CHECK(pool_read(3, h, 65, b, 0) == POOL_E_RANGE);
  CHECK(pool_read(3, h, 0, nullptr, 1) == POOL_E_RANGE);
  CHECK(pool_read(3, h, 56, b, 8) == POOL_OK && std::memcmp(b, w, 8) == 0);
  CHECK(pool_free(3, h) == POOL_OK);
  uint8_t h2 = A(4, 64);                                       // same blocks, different owner
  CHECK(pool_read(4, h2, 56, b, 8) == POOL_OK);
  bool zero = true; for (int i = 0; i < 8; i++) zero &= (b[i] == 0);
  CHECK(zero);                                                 // no data leaks between owners
}

static void task_cleanup() {
  pool_init();
  uint8_t k = A(0, 32);
  A(3, 32); A(3, 64); A(5, 32); A(3, 32);
  PoolStats s; pool_stats(&s); CHECK(s.used == 6);
  CHECK(pool_free_owner(3) == 4);                              // 1 + 2 + 1 blocks
  pool_stats(&s); CHECK(s.used == 2);
  CHECK(pool_free_owner(3) == 0);
  CHECK(pool_free(0, k) == POOL_OK);                           // other owners untouched
  CHECK(pool_owner_of(k) == 0xFF);
  CHECK(pool_check());
  CHECK(pool_free_owner(5) == 1);
  pool_stats(&s); CHECK(s.used == 0);
}

static void corruption_is_detected() {
  for (uint8_t kind = 0; kind < 4; kind++) {
    pool_init();
    uint8_t h = A(1, 64); A(2, 32);
    (void)h;
    CHECK(pool_check());
    pool_test_corrupt(kind);
    CHECK(!pool_check());
    uint8_t x;
    CHECK(pool_alloc(1, 8, &x) == POOL_E_CORRUPT);
    CHECK(pool_free(1, 0) == POOL_E_CORRUPT);
  }
}

static void deterministic() {
  uint8_t seqA[40], seqB[40];
  for (int run = 0; run < 2; run++) {
    pool_init();
    uint8_t* seq = run ? seqB : seqA;
    uint8_t live[8]; int n = 0, k = 0;
    unsigned x = 12345;
    for (int i = 0; i < 40; i++) {
      x = x * 1103515245u + 12345u;
      if ((x >> 16) % 3 && n < 8) { int8_t r; uint8_t h = A((x >> 8) & 3, 1 + ((x >> 4) % 90), &r); seq[k++] = r ? 0xF0 : h; if (!r) live[n++] = h; }
      else if (n) { uint8_t h = live[--n]; pool_free(0xFF, h); seq[k++] = 0xE0; }
      else seq[k++] = 0xD0;
    }
    for (; k < 40; k++) seq[k] = 0;
  }
  CHECK(std::memcmp(seqA, seqB, sizeof(seqA)) == 0);
}

// Independent reference model: same first-fit policy, written separately from pool.cpp.
struct Run { int start, len, owner, gen; };
static void model_based() {
  pool_init();
  std::vector<Run> runs;
  int gen[8] = {0};
  unsigned x = 99;
  auto rnd = [&]() { x = x * 1664525u + 1013904223u; return x >> 8; };
  int mismatches = 0;
  for (int step = 0; step < 30000; step++) {
    unsigned op = rnd() % 4;
    if (op < 2) {                                              // alloc
      int owner = rnd() % 4, size = 1 + rnd() % 300;
      int need = (size + 31) / 32;
      uint8_t h; int8_t r = pool_alloc((uint8_t)owner, (uint16_t)size, &h);
      int start = -1;
      if (size <= 256) for (int i = 0; i + need <= 8 && start < 0; i++) {
        bool free_run = true;
        for (int k = 0; k < need; k++) for (auto& q : runs) if (i + k >= q.start && i + k < q.start + q.len) free_run = false;
        if (free_run) start = i;
      }
      int expect = size > 256 ? POOL_E_SIZE : (start < 0 ? POOL_E_NOMEM : POOL_OK);
      if (r != expect) mismatches++;
      if (r == POOL_OK && start >= 0) {
        if (h != ((gen[start] << 3) | start)) mismatches++;
        runs.push_back({start, need, owner, gen[start]});
      }
    } else if (!runs.empty() && op == 2) {                     // free a live run with the right owner
      size_t k = rnd() % runs.size();
      Run q = runs[k];
      if (pool_free((uint8_t)q.owner, (uint8_t)((q.gen << 3) | q.start)) != POOL_OK) mismatches++;
      gen[q.start] = (gen[q.start] + 1) & 7;
      runs.erase(runs.begin() + k);
    } else {                                                   // misuse: random handle / owner
      uint8_t hh = rnd() % 70, ow = rnd() % 5;
      int8_t r = pool_free(ow, hh);
      bool live = false;
      size_t at = 0;
      if (hh <= 63) for (size_t k = 0; k < runs.size(); k++)
        if (runs[k].start == (hh & 7) && runs[k].gen == (hh >> 3)) { live = true; at = k; }
      if (live && runs[at].owner == ow) {
        if (r != POOL_OK) mismatches++;
        int s = runs[at].start; gen[s] = (gen[s] + 1) & 7; runs.erase(runs.begin() + at);
      } else if (r == POOL_OK) mismatches++;                   // must never succeed for a dead/foreign handle
    }
    if (!pool_check()) mismatches++;
  }
  CHECK(mismatches == 0);
}

// phase 8: pool_data (raw frame pointer used by the page cache) and the snapshot API (used by `blocks`)
static void data_pointer_and_snapshot() {
  pool_init();
  uint8_t h = A(3, 70);                                          // 3 blocks
  const uint8_t* p = pool_data(3, h, 96);
  CHECK(p != nullptr);
  CHECK(pool_data(3, h, 97) == nullptr);                         // longer than the run
  CHECK(pool_data(4, h, 1) == nullptr);                          // wrong owner
  CHECK(pool_data(3, (uint8_t)(h ^ 0x08), 1) == nullptr);        // wrong generation
  CHECK(pool_data(3, 0xFF, 1) == nullptr);
  uint8_t v = 0x5A; CHECK(pool_write(3, h, 40, &v, 1) == POOL_OK); // the pointer addresses the same bytes the API writes
  CHECK(p[40] == 0x5A);
  PoolSnap sn; pool_snapshot(&sn);
  PoolBlk b; pool_snap_block(&sn, h & 7, &b);
  CHECK(b.used == 1 && b.is_head == 1 && b.owner == 3 && b.handle == h && b.run == 3);
  pool_snap_block(&sn, (uint8_t)((h & 7) + 1), &b);               // a continuation block: used, not a head, no handle
  CHECK(b.used == 1 && b.is_head == 0 && b.owner == 3 && b.handle == 0 && b.run == 0);
  pool_snap_block(&sn, 7, &b);                                    // a free block
  CHECK(b.used == 0 && b.owner == 0 && b.handle == 0);
  PoolBlk c; pool_block(h & 7, &c);
  CHECK(c.handle == h && c.run == 3);
  CHECK(pool_owner_of(h) == 3 && pool_owner_of(0xFF) == 0xFF && pool_owner_of((uint8_t)(h ^ 0x08)) == 0xFF);
  CHECK(pool_free(3, h) == POOL_OK);
  CHECK(pool_data(3, h, 1) == nullptr);                          // freed: the stale handle no longer resolves
}

int main() {
  sizes_and_exhaustion();
  reuse_and_fragmentation();
  handles_and_ownership();
  bounds_and_zeroing();
  task_cleanup();
  data_pointer_and_snapshot();
  corruption_is_detected();
  deterministic();
  model_based();
  std::printf("%d/%d pool checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
