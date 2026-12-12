// Software virtual-memory manager (phase 3 preparation; compiled only when ADIOS_VM is 1).
//
// What it is: a page cache over a byte-addressable backing store (in phase 3 that store is a raw
// memory peripheral on the laptop, reached over the framed serial link). Pages are 32 bytes. Resident
// frames are blocks of the shared allocator pool (owner OWNER_VM): there is no second buffer. There
// is NO per-page table: the backing store is addressed directly by virtual address, so only the
// resident frames need metadata (5 bytes each). All decisions (what is resident, what is evicted,
// when to write back) are made here; the backend only reads and writes bytes.
//
// What it is NOT: it does not extend the native AVR stack, heap or pointers. A virtual address is a
// number given to vm_read / vm_write.
//
// Failure rules: a page is never evicted unless its contents are safe. If a dirty frame cannot be
// written back it is PINNED (kept, still readable and writable from the cache) until a later sync
// succeeds. After repeated backend failures the manager goes OFFLINE: hits still work, misses fail
// immediately instead of stalling on a dead link. A "session lost" answer from the backend is
// reported as VM_E_LOST; contents are never invented. Pure C++, host-tested with synthetic backends.
#pragma once
#include <stdint.h>
#include "../config/config.h"

#define VM_PAGE_SIZE   32
#define VM_MAX_FRAMES  8
#define VM_OFFLINE_AFTER 3          // consecutive backend failures before going offline

enum { VM_FIFO = 0, VM_LRU = 1 };

enum {
  VM_OK        =  0,
  VM_E_RANGE   = -1,   // address beyond the capacity
  VM_E_OFFLINE = -2,   // backend unreachable (or the manager is offline)
  VM_E_NOFRAME = -3,   // every frame is pinned
  VM_E_LOST    = -4,   // the backing store reports that it lost this page
  VM_E_ARG     = -5,
  VM_E_NOMEM   = -6    // the pool cannot supply the frames
};

// Backend return codes.
enum { BE_OK = 0, BE_E_IO = -1, BE_E_LOST = -2 };

struct VmBackend {
  int8_t (*read)(void* ctx, uint32_t addr, uint8_t* dst, uint8_t n);
  int8_t (*write)(void* ctx, uint32_t addr, const uint8_t* src, uint8_t n);   // must be all-or-nothing
  void*  ctx;
};

struct VmStats {
  uint32_t hits, faults;
  uint16_t evictions, writebacks, wb_failures, io_errors;
  uint8_t  resident, dirty, pinned;
  bool     offline;
};

struct VmFrameInfo { uint8_t valid, dirty, pinned, age; uint16_t vpage; };

int8_t  vm_init(const VmBackend* be, uint32_t capacity, uint8_t policy, uint8_t frames);
void    vm_shutdown(void);                              // releases the frames to the pool
int8_t  vm_read(uint32_t addr, uint8_t* dst, uint16_t n);
int8_t  vm_write(uint32_t addr, const uint8_t* src, uint16_t n);
int8_t  vm_sync(void);                                  // write back every dirty frame; stops at the first failure
void    vm_set_policy(uint8_t policy);
uint8_t vm_policy(void);
int8_t  vm_set_frames(uint8_t n);                       // use only the first n frames (writes back the others first)
void    vm_drop_clean(void);                            // forget clean frames (cold cache)
void    vm_set_online(bool online);                     // after the link comes back
void    vm_stats(VmStats* s);
void    vm_reset_stats(void);
void    vm_frame_info(uint8_t slot, VmFrameInfo* f);
uint8_t vm_frames(void);                                // frames currently in use
unsigned vm_metadata_bytes(void);                       // size of the manager's own state (frames' data are in the pool)
