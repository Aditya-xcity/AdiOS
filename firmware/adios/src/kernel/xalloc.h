// External-memory allocator: a table of up to 8 extents (page runs) over the backing store's address
// space. No per-page table exists: the store is addressed directly, only allocations are tracked.
// First-fit over the gaps between live extents, page granularity, handle = slot 1..8. A freed slot is
// cleared, so a stale handle is rejected. Pure C++ (host-tested); the data itself is reached through
// the virtual-memory manager.
#pragma once
#include <stdint.h>
#include "vm.h"

#define XA_SLOTS 8

enum { XA_OK = 0, XA_E_SIZE = -1, XA_E_NOSPACE = -2, XA_E_HANDLE = -3, XA_E_RANGE = -4, XA_E_FULL = -5 };

struct XExtent { uint16_t start, pages; };      // pages == 0: slot free

void    xa_init(uint32_t capacity_bytes);
// Allocates `bytes` (>= 1). Returns the handle (1..8) or a negative XA_E_*.
int8_t  xa_alloc(uint32_t bytes);
int8_t  xa_free(uint8_t handle);
// Translates (handle, offset, n) to an absolute address, checking the allocation bounds.
int8_t  xa_resolve(uint8_t handle, uint32_t off, uint32_t n, uint32_t* addr);
uint32_t xa_size(uint8_t handle);               // bytes reserved (page-rounded), 0 if not live
bool    xa_live(uint8_t handle);
uint32_t xa_used_pages(void);
uint32_t xa_capacity_pages(void);
uint32_t xa_largest_gap_pages(void);
