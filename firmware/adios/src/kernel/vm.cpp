#include "vm.h"
#if ADIOS_VM
#include "pool.h"
#include <string.h>

#define FL_VALID  1
#define FL_DIRTY  2
#define FL_PINNED 4

struct Frame { uint16_t vpage; uint8_t flags, age, handle; };               // 5 bytes per resident frame
struct Counters { uint32_t hits, faults; uint16_t evictions, writebacks, wb_failures, io_errors; };

static struct {
  VmBackend be;
  uint32_t  capacity;
  Frame     f[VM_MAX_FRAMES];
  uint8_t   allocated, limit, policy, fail_streak;
  bool      offline;
  Counters  c;
} vm;

static inline uint32_t page_addr(uint16_t vpage) { return (uint32_t)vpage * VM_PAGE_SIZE; }
static inline void inc16(uint16_t* x) { if (*x != 65535) (*x)++; }

int8_t vm_init(const VmBackend* be, uint32_t capacity, uint8_t policy, uint8_t frames) {
  if (!be || !be->read || !be->write || frames < 1 || frames > VM_MAX_FRAMES || policy > VM_LRU ||
      capacity == 0 || capacity > (uint32_t)65535 * VM_PAGE_SIZE) return VM_E_ARG;   // 16-bit page tags
  memset(&vm, 0, sizeof(vm));
  vm.be = *be; vm.capacity = capacity; vm.policy = policy;
  for (uint8_t i = 0; i < frames; i++) {
    if (pool_alloc(OWNER_VM, VM_PAGE_SIZE, &vm.f[i].handle) != POOL_OK) {
      pool_free_owner(OWNER_VM);
      memset(&vm, 0, sizeof(vm));
      return VM_E_NOMEM;
    }
  }
  vm.allocated = vm.limit = frames;
  return VM_OK;
}

void vm_shutdown(void) {
  pool_free_owner(OWNER_VM);
  memset(&vm, 0, sizeof(vm));
}

// Ages are a ranking, 0 = newest. A newly loaded frame becomes 0 and every frame that was newer than
// its old rank moves up by one. Under LRU a hit also moves the frame to 0; under FIFO a hit changes
// nothing, so the oldest ARRIVAL is the one with the highest age.
static void make_newest(uint8_t slot, uint8_t old_age) {
  for (uint8_t i = 0; i < vm.limit; i++)
    if (i != slot && (vm.f[i].flags & FL_VALID) && vm.f[i].age < old_age) vm.f[i].age++;
  vm.f[slot].age = 0;
}

static uint8_t last_hit;                                      // the frame that served the previous access: sequential code and stack
                                                              // accesses hit it again, so it is looked at first
static int8_t find(uint16_t vpage) {
  if (last_hit < vm.limit && (vm.f[last_hit].flags & FL_VALID) && vm.f[last_hit].vpage == vpage) return (int8_t)last_hit;
  for (uint8_t i = 0; i < vm.limit; i++)
    if ((vm.f[i].flags & FL_VALID) && vm.f[i].vpage == vpage) return (int8_t)(last_hit = i);
  return -1;
}

// Empty frames first, then the oldest by the policy's ranking. `tried` holds the frames whose
// write-back already failed during this fault, so one fault never retries the same frame twice.
// A pinned frame (an earlier write-back failed) is a candidate again on a later fault: the link
// may be back. It is still never dropped without a successful write-back.
static int8_t pick_victim(uint8_t tried) {
  for (uint8_t i = 0; i < vm.limit; i++) if (!(vm.f[i].flags & FL_VALID)) return (int8_t)i;
  int8_t best = -1;
  for (uint8_t i = 0; i < vm.limit; i++) {
    if (tried & (uint8_t)(1u << i)) continue;
    if (best < 0 || vm.f[i].age > vm.f[best].age) best = (int8_t)i;
  }
  return best;
}

static void note_backend(int8_t r) {
  if (r == BE_OK) { vm.fail_streak = 0; return; }
  if (r == BE_E_LOST) return;                              // the host answered: the link itself is fine
  inc16(&vm.c.io_errors);
  if (++vm.fail_streak >= VM_OFFLINE_AFTER) vm.offline = true;
}

// Writes one dirty frame to the backend. On failure the frame stays dirty and becomes pinned.
static bool writeback(uint8_t slot) {
  const uint8_t* data = pool_data(OWNER_VM, vm.f[slot].handle, VM_PAGE_SIZE);   // no copy: the frame itself goes to the backend
  if (!data) return false;
  int8_t r = vm.be.write(vm.be.ctx, page_addr(vm.f[slot].vpage), data, VM_PAGE_SIZE);
  note_backend(r);
  if (r != BE_OK) {
    vm.f[slot].flags |= FL_PINNED;
    inc16(&vm.c.wb_failures);
    return false;
  }
  vm.f[slot].flags &= (uint8_t)~(FL_DIRTY | FL_PINNED);
  inc16(&vm.c.writebacks);
  return true;
}

// Makes `vpage` resident and returns its slot, or an error. If `fill` is non-null the caller is about to
// overwrite the whole page with it, so nothing is fetched. A dirty victim is written back FIRST; only then is
// its frame reused, and the new page is fetched straight into that frame (no page-sized buffer on the stack:
// stack depth matters when this runs beneath a link transaction). A failed fetch therefore leaves the victim
// gone from the cache, but never lost: it was clean or it had just been stored.
static int8_t fault(uint16_t vpage, const uint8_t* fill) {
  if (vm.c.faults != 0xFFFFFFFFUL) vm.c.faults++;
  if (vm.offline) return VM_E_OFFLINE;                     // do not stall on a dead link
  uint8_t tried = 0;
  for (;;) {
    int8_t slot = pick_victim(tried);
    if (slot < 0) return vm.offline ? VM_E_OFFLINE : VM_E_NOFRAME;
    Frame* fr = &vm.f[slot];
    if (fr->flags & FL_VALID) {
      if ((fr->flags & FL_DIRTY) && !writeback((uint8_t)slot)) { tried |= (uint8_t)(1u << slot); continue; }   // pinned: try another
      inc16(&vm.c.evictions);
    }
    fr->flags = 0;                                         // not resident while it is being refilled
    uint8_t* data = (uint8_t*)pool_data(OWNER_VM, fr->handle, VM_PAGE_SIZE);   // the VM owns its frames: writing them is its job
    if (!data) return VM_E_ARG;
    if (fill) {
      memcpy(data, fill, VM_PAGE_SIZE);                    // the whole page is about to be overwritten: fetching it would be wasted traffic
    } else {
      int8_t r = vm.be.read(vm.be.ctx, page_addr(vpage), data, VM_PAGE_SIZE);
      note_backend(r);
      if (r != BE_OK) return r == BE_E_LOST ? VM_E_LOST : VM_E_OFFLINE;
    }
    fr->vpage = vpage;
    fr->flags = FL_VALID;
    make_newest((uint8_t)slot, 255);                       // a new arrival
    return slot;
  }
}

static int8_t access(uint32_t addr, uint8_t* rd, const uint8_t* wr, uint16_t n) {
  if (!vm.allocated) return VM_E_ARG;
  if (n == 0) return VM_OK;
  if (addr >= vm.capacity || n > vm.capacity - addr) return VM_E_RANGE;
  while (n) {
    uint16_t vpage = (uint16_t)(addr / VM_PAGE_SIZE);
    uint8_t off = (uint8_t)(addr % VM_PAGE_SIZE);
    uint8_t chunk = (uint8_t)(VM_PAGE_SIZE - off);
    if (chunk > n) chunk = (uint8_t)n;
    int8_t slot = find(vpage);
    if (slot >= 0) {
      if (vm.c.hits != 0xFFFFFFFFUL) vm.c.hits++;
      if (vm.policy == VM_LRU && vm.f[slot].age) make_newest((uint8_t)slot, vm.f[slot].age);   // already the newest: nothing to reorder
    } else {
      slot = fault(vpage, (wr && off == 0 && chunk == VM_PAGE_SIZE) ? wr : 0);
      if (slot < 0) return slot;
    }
    if (rd) {
      pool_read(OWNER_VM, vm.f[slot].handle, off, rd, chunk);
      rd += chunk;
    } else {
      pool_write(OWNER_VM, vm.f[slot].handle, off, wr, chunk);
      vm.f[slot].flags |= FL_DIRTY;
      wr += chunk;
    }
    addr += chunk; n = (uint16_t)(n - chunk);
  }
  return VM_OK;
}

int8_t vm_read(uint32_t addr, uint8_t* dst, uint16_t n) {
  if (!dst) return VM_E_ARG;
  return access(addr, dst, 0, n);
}
int8_t vm_write(uint32_t addr, const uint8_t* src, uint16_t n) {
  if (!src) return VM_E_ARG;
  return access(addr, 0, src, n);
}

int8_t vm_sync(void) {
  for (uint8_t i = 0; i < vm.limit; i++) {
    if ((vm.f[i].flags & (FL_VALID | FL_DIRTY)) == (FL_VALID | FL_DIRTY) && !writeback(i)) return VM_E_OFFLINE;
  }
  return VM_OK;
}

void vm_set_policy(uint8_t policy) { if (policy <= VM_LRU) vm.policy = policy; }
uint8_t vm_policy(void) { return vm.policy; }

int8_t vm_set_frames(uint8_t n) {
  if (n < 1 || n > vm.allocated) return VM_E_ARG;
  for (uint8_t i = n; i < vm.limit; i++) {                 // leaving use: save dirty data first
    if ((vm.f[i].flags & (FL_VALID | FL_DIRTY)) == (FL_VALID | FL_DIRTY) && !writeback(i)) return VM_E_OFFLINE;
  }
  for (uint8_t i = n; i < vm.limit; i++) vm.f[i].flags = 0;
  vm.limit = n;
  return VM_OK;
}

void vm_drop_clean(void) {
  for (uint8_t i = 0; i < vm.limit; i++)
    if ((vm.f[i].flags & (FL_VALID | FL_DIRTY)) == FL_VALID) vm.f[i].flags = 0;
}

void vm_set_online(bool online) { vm.offline = !online; vm.fail_streak = 0; }

void vm_stats(VmStats* s) {
  memset(s, 0, sizeof(*s));
  s->hits = vm.c.hits; s->faults = vm.c.faults;
  s->evictions = vm.c.evictions; s->writebacks = vm.c.writebacks;
  s->wb_failures = vm.c.wb_failures; s->io_errors = vm.c.io_errors;
  for (uint8_t i = 0; i < vm.limit; i++) {
    if (vm.f[i].flags & FL_VALID) s->resident++;
    if ((vm.f[i].flags & (FL_VALID | FL_DIRTY)) == (FL_VALID | FL_DIRTY)) s->dirty++;
    if (vm.f[i].flags & FL_PINNED) s->pinned++;
  }
  s->offline = vm.offline;
}

void vm_reset_stats(void) { memset(&vm.c, 0, sizeof(vm.c)); }

void vm_frame_info(uint8_t slot, VmFrameInfo* f) {
  memset(f, 0, sizeof(*f));
  if (slot >= vm.limit) return;
  f->valid = (vm.f[slot].flags & FL_VALID) != 0;
  f->dirty = (vm.f[slot].flags & FL_DIRTY) != 0;
  f->pinned = (vm.f[slot].flags & FL_PINNED) != 0;
  f->age = vm.f[slot].age;
  f->vpage = vm.f[slot].vpage;
}

uint8_t vm_frames(void) { return vm.limit; }

// What this would occupy on the AVR (2-byte pointers): backend 6 + capacity 4 + 8 frames x 5 + 4 control
// bytes + offline flag + counters. The frames' DATA lives in the shared pool, not here.
unsigned vm_metadata_bytes(void) {
  return 6 + 4 + VM_MAX_FRAMES * (unsigned)sizeof(Frame) + 4 + 1 + (unsigned)sizeof(Counters);
}

#endif  // ADIOS_VM
