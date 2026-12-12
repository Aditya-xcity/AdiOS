// Fixed-block memory pool: the ONE physical-memory pool of AdiOS.
// Eight 32-byte blocks (256 B) shared by kernel allocations, task-owned memory and, later, the
// virtual-memory page frames (owner OWNER_VM). It manages only this pool, NOT all 2 KB of SRAM:
// static data, the stack and the console/LCD buffers are outside it.
//
// Callers never see addresses. They get a handle that encodes a block index and a generation
// (handle = generation << 3 | block), so use-after-free and double free are detected, and every
// access is checked against the owner and the allocation size. Pure C++ (host unit-tested).
#pragma once
#include <stdint.h>
#include "../config/config.h"
#if ADIOS_DEBUG && !defined(POOL_TEST_HOOKS)
#define POOL_TEST_HOOKS
#endif

#define POOL_BLOCKS      8
#define POOL_BLOCK_SIZE  32
#define POOL_BYTES       (POOL_BLOCKS * POOL_BLOCK_SIZE)

#define OWNER_KERNEL 0      // shell / kernel
// 1..14: task pids      15: virtual-memory page frames (reserved)
#define OWNER_VM     15

enum {
  POOL_OK        =  0,
  POOL_E_SIZE    = -1,   // size 0 or larger than the pool, or bad argument
  POOL_E_NOMEM   = -2,   // no contiguous run of free blocks
  POOL_E_HANDLE  = -3,   // not a live handle (bad index, not a run head, stale generation)
  POOL_E_OWNER   = -4,   // handle belongs to someone else
  POOL_E_DOUBLE  = -5,   // block is already free
  POOL_E_RANGE   = -6,   // access outside the allocation
  POOL_E_CORRUPT = -7    // internal invariants violated
};

void   pool_init(void);
int8_t pool_alloc(uint8_t owner, uint16_t size, uint8_t* handle);    // contiguous, zero-filled
int8_t pool_free(uint8_t owner, uint8_t handle);
int8_t pool_read(uint8_t owner, uint8_t handle, uint16_t off, uint8_t* dst, uint8_t n);
int8_t pool_write(uint8_t owner, uint8_t handle, uint16_t off, const uint8_t* src, uint8_t n);
const uint8_t* pool_data(uint8_t owner, uint8_t handle, uint16_t len);   // read-only pointer into an allocation (null if invalid): lets a caller use a block without copying
uint8_t pool_free_owner(uint8_t owner);          // release everything an owner holds; returns blocks freed
bool   pool_check(void);                         // structural invariants hold?
uint8_t pool_owner_of(uint8_t handle);           // 0xFF if the handle is not live

struct PoolStats {
  uint8_t used, free_blocks, largest_free;       // in blocks
  uint8_t alloc_ok, alloc_fail, peak_used;       // counters (saturating at 255)
};
void pool_stats(PoolStats* s);

// Read-only per-block view for diagnostics. For a run head: handle and run length; for the
// other blocks of a run: is_head = false and run = 0.
struct PoolBlk { uint8_t used, is_head, owner, handle, run; };
void pool_block(uint8_t idx, PoolBlk* b);

// Compact copy of the allocation state (26 bytes) so a listing can stay stable while tasks run.
struct PoolSnap { uint8_t used, head, owner[POOL_BLOCKS], run[POOL_BLOCKS], gen[POOL_BLOCKS]; };
void pool_snapshot(PoolSnap* s);
void pool_snap_block(const PoolSnap* s, uint8_t idx, PoolBlk* b);

#ifdef POOL_TEST_HOOKS
void pool_test_corrupt(uint8_t kind);            // deliberately break an invariant (tests only)
#endif
