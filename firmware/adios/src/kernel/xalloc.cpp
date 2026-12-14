#include "xalloc.h"
#if ADIOS_VM
static XExtent ext[XA_SLOTS];
static uint32_t cap_pages;

static uint32_t to_pages(uint32_t bytes) { return (bytes + VM_PAGE_SIZE - 1) / VM_PAGE_SIZE; }

void xa_init(uint32_t capacity_bytes) {
  for (uint8_t i = 0; i < XA_SLOTS; i++) ext[i].start = ext[i].pages = 0;
  cap_pages = capacity_bytes / VM_PAGE_SIZE;
  if (cap_pages > 65535) cap_pages = 65535;          // 16-bit page tags in the cache
}

// Walks the gaps in address order; returns the start of the first gap holding `need` pages (or -1) and
// the largest gap seen. Extents are few (8), so selection by repeated minimum is simplest.
static int32_t first_fit(uint32_t need, uint32_t* largest) {
  uint32_t pos = 0, lg = 0;
  int32_t found = -1;
  for (;;) {
    int8_t nxt = -1;                                  // the live extent with the smallest start >= pos
    for (uint8_t i = 0; i < XA_SLOTS; i++)
      if (ext[i].pages && ext[i].start >= pos && (nxt < 0 || ext[i].start < ext[nxt].start)) nxt = (int8_t)i;
    uint32_t gap_end = nxt < 0 ? cap_pages : ext[nxt].start;
    uint32_t len = gap_end > pos ? gap_end - pos : 0;
    if (len > lg) lg = len;
    if (found < 0 && len >= need) found = (int32_t)pos;
    if (nxt < 0) break;
    pos = (uint32_t)ext[nxt].start + ext[nxt].pages;
  }
  if (largest) *largest = lg;
  return found;
}

int8_t xa_alloc(uint32_t bytes) {
  if (bytes == 0) return XA_E_SIZE;
  uint32_t need = to_pages(bytes);
  if (need > cap_pages) return XA_E_NOSPACE;
  int8_t slot = -1;
  for (uint8_t i = 0; i < XA_SLOTS; i++) if (!ext[i].pages) { slot = (int8_t)i; break; }
  if (slot < 0) return XA_E_FULL;
  int32_t at = first_fit(need, 0);
  if (at < 0) return XA_E_NOSPACE;
  ext[slot].start = (uint16_t)at;
  ext[slot].pages = (uint16_t)need;
  return (int8_t)(slot + 1);
}

bool xa_live(uint8_t h) { return h >= 1 && h <= XA_SLOTS && ext[h - 1].pages; }

int8_t xa_free(uint8_t h) {
  if (!xa_live(h)) return XA_E_HANDLE;
  ext[h - 1].start = ext[h - 1].pages = 0;
  return XA_OK;
}

uint32_t xa_size(uint8_t h) { return xa_live(h) ? (uint32_t)ext[h - 1].pages * VM_PAGE_SIZE : 0; }

int8_t xa_resolve(uint8_t h, uint32_t off, uint32_t n, uint32_t* addr) {
  if (!xa_live(h)) return XA_E_HANDLE;
  uint32_t size = xa_size(h);
  if (off > size || n > size - off) return XA_E_RANGE;
  *addr = (uint32_t)ext[h - 1].start * VM_PAGE_SIZE + off;
  return XA_OK;
}

uint32_t xa_used_pages(void) {
  uint32_t u = 0;
  for (uint8_t i = 0; i < XA_SLOTS; i++) u += ext[i].pages;
  return u;
}
uint32_t xa_capacity_pages(void) { return cap_pages; }
uint32_t xa_largest_gap_pages(void) { uint32_t lg = 0; first_fit(0xFFFFFFFFUL, &lg); return lg; }
#endif
