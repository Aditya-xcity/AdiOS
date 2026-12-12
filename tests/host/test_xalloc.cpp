// Host tests for the external-memory extent allocator.
// SOURCES: ../../firmware/adios/src/kernel/xalloc.cpp
// DEFINES: ADIOS_VM=1
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "xalloc.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main() {
  xa_init(32 * 100);                                   // 100 pages
  CHECK(xa_capacity_pages() == 100);
  CHECK(xa_alloc(0) == XA_E_SIZE);
  int8_t a = xa_alloc(1);                              // 1 page
  CHECK(a == 1 && xa_size(a) == 32);
  int8_t b = xa_alloc(33);                             // 2 pages
  CHECK(b == 2 && xa_size(b) == 64);
  uint32_t addr = 0;
  CHECK(xa_resolve(a, 0, 32, &addr) == XA_OK && addr == 0);
  CHECK(xa_resolve(b, 5, 59, &addr) == XA_OK && addr == 32 + 5);
  CHECK(xa_resolve(b, 5, 60, &addr) == XA_E_RANGE);     // one byte past
  CHECK(xa_resolve(b, 64, 0, &addr) == XA_OK);          // empty access at the end is fine
  CHECK(xa_resolve(b, 65, 0, &addr) == XA_E_RANGE);
  CHECK(xa_resolve(b, 0xFFFFFFF0UL, 0x20, &addr) == XA_E_RANGE);   // overflow-style arguments
  CHECK(xa_resolve(9, 0, 1, &addr) == XA_E_HANDLE && xa_resolve(0, 0, 1, &addr) == XA_E_HANDLE);
  // free and reuse the hole (first fit)
  CHECK(xa_free(a) == XA_OK);
  CHECK(xa_free(a) == XA_E_HANDLE);                    // double free
  CHECK(xa_resolve(a, 0, 1, &addr) == XA_E_HANDLE);    // stale handle
  int8_t c = xa_alloc(32);                             // fits the freed 1-page hole at page 0
  CHECK(c == 1 && xa_resolve(c, 0, 1, &addr) == XA_OK && addr == 0);
  int8_t d = xa_alloc(64);                             // 2 pages: hole at 0 is taken, goes after b
  CHECK(d == 3 && xa_resolve(d, 0, 1, &addr) == XA_OK && addr == 3 * 32);
  // fragmentation: free b (pages 1-2), request 3 pages -> must go after d, not into the 2-page hole
  CHECK(xa_free(b) == XA_OK);
  int8_t e = xa_alloc(96);
  CHECK(e == 2 && xa_resolve(e, 0, 1, &addr) == XA_OK && addr == 5 * 32);
  CHECK(xa_largest_gap_pages() == 100 - 8);
  CHECK(xa_used_pages() == 1 + 2 + 3);
  // capacity exhaustion
  CHECK(xa_alloc(32UL * 93) == XA_E_NOSPACE);
  CHECK(xa_alloc(32UL * 92) > 0);
  CHECK(xa_alloc(32) > 0 && xa_alloc(32) > 0);          // the 2-page hole left by b
  CHECK(xa_alloc(32) == XA_E_NOSPACE);                 // full
  // slot exhaustion
  xa_init(32 * 100);
  for (int i = 0; i < XA_SLOTS; i++) CHECK(xa_alloc(32) == i + 1);
  CHECK(xa_alloc(32) == XA_E_FULL);
  // model test against a bitmap
  xa_init(32 * 64);
  std::vector<int> live;
  std::vector<char> map(64, 0);
  srand(7);
  for (int step = 0; step < 20000; step++) {
    if (rand() % 2 && !live.empty()) {
      size_t k = (size_t)rand() % live.size();
      int h = live[k];
      uint32_t base = 0; xa_resolve((uint8_t)h, 0, 0, &base);
      for (uint32_t p = base / 32; p < base / 32 + xa_size((uint8_t)h) / 32; p++) map[p] = 0;
      CHECK(xa_free((uint8_t)h) == XA_OK);
      live.erase(live.begin() + (long)k);
    } else {
      uint32_t pages = 1 + (uint32_t)rand() % 10;
      int8_t h = xa_alloc(pages * 32 - (uint32_t)rand() % 32);
      // expected: first fit in the model
      int at = -1;
      for (int s = 0; s + (int)pages <= 64 && at < 0; s++) { bool ok = true; for (int p = s; p < s + (int)pages; p++) if (map[p]) ok = false; if (ok) at = s; }
      bool slot_free = live.size() < XA_SLOTS;
      if (!slot_free) { CHECK(h == XA_E_FULL); continue; }
      if (at < 0) { CHECK(h == XA_E_NOSPACE); continue; }
      CHECK(h > 0);
      uint32_t base = 0; xa_resolve((uint8_t)h, 0, 0, &base);
      CHECK(base / 32 == (uint32_t)at);
      for (int p = at; p < at + (int)pages; p++) map[p] = 1;
      live.push_back(h);
    }
  }
  std::printf("xalloc: %d checks, %d failed\n", total, fails);
  return fails ? 1 : 0;
}
