#include "pool.h"
#include <string.h>

static uint8_t pool[POOL_BLOCKS][POOL_BLOCK_SIZE];
static uint8_t used_mask, head_mask;               // bit i: block i used / starts a run
static uint8_t owner_of[POOL_BLOCKS];              // valid for used blocks
static uint8_t run_len[POOL_BLOCKS];               // valid at run heads
static uint8_t gen_of[POOL_BLOCKS];                // generation, advanced when a run headed here is freed
static uint8_t n_ok, n_fail, peak;

static inline uint8_t bit(uint8_t i) { return (uint8_t)(1u << i); }
static inline void sat_inc(uint8_t* c) { if (*c != 255) (*c)++; }

static uint8_t count_used(void) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < POOL_BLOCKS; i++) if (used_mask & bit(i)) n++;
  return n;
}

void pool_init(void) {
  memset(pool, 0, sizeof(pool));
  memset(owner_of, 0, sizeof(owner_of));
  memset(run_len, 0, sizeof(run_len));
  memset(gen_of, 0, sizeof(gen_of));
  used_mask = head_mask = 0;
  n_ok = n_fail = peak = 0;
}

// Every used block must belong to exactly one run: a head, then run_len-1 non-head blocks of the
// same owner. Free blocks must not be marked as heads.
bool pool_check(void) {
  if (head_mask & (uint8_t)~used_mask) return false;
  uint8_t i = 0;
  while (i < POOL_BLOCKS) {
    if (!(used_mask & bit(i))) { i++; continue; }
    if (!(head_mask & bit(i))) return false;
    uint8_t n = run_len[i];
    if (n == 0 || (uint8_t)(i + n) > POOL_BLOCKS) return false;
    for (uint8_t k = 1; k < n; k++) {
      uint8_t j = (uint8_t)(i + k);
      if (!(used_mask & bit(j)) || (head_mask & bit(j)) || owner_of[j] != owner_of[i]) return false;
    }
    i = (uint8_t)(i + n);
  }
  return true;
}

// Resolves a handle to its run head, or returns an error code.
static int8_t resolve(uint8_t owner, uint8_t handle, uint8_t* idx) {
  if (handle > 63) return POOL_E_HANDLE;
  uint8_t i = handle & 7, g = handle >> 3;
  if (!(used_mask & bit(i))) return POOL_E_DOUBLE;                  // free: already released
  if (!(head_mask & bit(i)) || gen_of[i] != g) return POOL_E_HANDLE; // stale or not a run start
  if (owner_of[i] != owner) return POOL_E_OWNER;
  *idx = i;
  return POOL_OK;
}

int8_t pool_alloc(uint8_t owner, uint16_t size, uint8_t* handle) {
  if (!pool_check()) return POOL_E_CORRUPT;
  if (!handle || size == 0 || size > POOL_BYTES || owner > OWNER_VM) { sat_inc(&n_fail); return POOL_E_SIZE; }
  uint8_t need = (uint8_t)((size + POOL_BLOCK_SIZE - 1) / POOL_BLOCK_SIZE);
  for (uint8_t i = 0; (uint8_t)(i + need) <= POOL_BLOCKS; i++) {
    uint8_t ok = 1;
    for (uint8_t k = 0; k < need; k++) if (used_mask & bit((uint8_t)(i + k))) { ok = 0; break; }
    if (!ok) continue;
    for (uint8_t k = 0; k < need; k++) {
      used_mask |= bit((uint8_t)(i + k));
      owner_of[i + k] = owner;
      memset(pool[i + k], 0, POOL_BLOCK_SIZE);
    }
    head_mask |= bit(i);
    run_len[i] = need;
    *handle = (uint8_t)((gen_of[i] << 3) | i);
    sat_inc(&n_ok);
    uint8_t u = count_used();
    if (u > peak) peak = u;
    return POOL_OK;
  }
  sat_inc(&n_fail);
  return POOL_E_NOMEM;
}

static void release_run(uint8_t i) {
  uint8_t n = run_len[i];
  for (uint8_t k = 0; k < n; k++) {
    used_mask &= (uint8_t)~bit((uint8_t)(i + k));
    owner_of[i + k] = 0;
  }
  head_mask &= (uint8_t)~bit(i);
  run_len[i] = 0;
  gen_of[i] = (uint8_t)((gen_of[i] + 1) & 7);
}

int8_t pool_free(uint8_t owner, uint8_t handle) {
  if (!pool_check()) return POOL_E_CORRUPT;
  uint8_t i;
  int8_t r = resolve(owner, handle, &i);
  if (r != POOL_OK) return r;
  release_run(i);
  return POOL_OK;
}

uint8_t pool_free_owner(uint8_t owner) {
  uint8_t freed = 0;
  for (uint8_t i = 0; i < POOL_BLOCKS; i++) {
    if ((head_mask & bit(i)) && owner_of[i] == owner) {
      uint8_t n = run_len[i];
      if (n == 0 || (uint8_t)(i + n) > POOL_BLOCKS) break;           // corrupt: leave it to pool_check()
      release_run(i);
      freed = (uint8_t)(freed + n);
    }
  }
  return freed;
}

int8_t pool_read(uint8_t owner, uint8_t handle, uint16_t off, uint8_t* dst, uint8_t n) {
  uint8_t i;
  int8_t r = resolve(owner, handle, &i);
  if (r != POOL_OK) return r;
  uint16_t size = (uint16_t)run_len[i] * POOL_BLOCK_SIZE;
  if (!dst || off > size || n > size - off) return POOL_E_RANGE;
  memcpy(dst, &pool[i][0] + off, n);
  return POOL_OK;
}

int8_t pool_write(uint8_t owner, uint8_t handle, uint16_t off, const uint8_t* src, uint8_t n) {
  uint8_t i;
  int8_t r = resolve(owner, handle, &i);
  if (r != POOL_OK) return r;
  uint16_t size = (uint16_t)run_len[i] * POOL_BLOCK_SIZE;
  if (!src || off > size || n > size - off) return POOL_E_RANGE;
  memcpy(&pool[i][0] + off, src, n);
  return POOL_OK;
}

const uint8_t* pool_data(uint8_t owner, uint8_t handle, uint16_t len) {
  uint8_t i;
  if (resolve(owner, handle, &i) != POOL_OK) return 0;
  if (len > (uint16_t)run_len[i] * POOL_BLOCK_SIZE) return 0;
  return &pool[i][0];
}

uint8_t pool_owner_of(uint8_t handle) {
  if (handle > 63) return 0xFF;
  uint8_t i = handle & 7;
  if (!(used_mask & bit(i)) || !(head_mask & bit(i)) || gen_of[i] != (handle >> 3)) return 0xFF;
  return owner_of[i];
}

void pool_stats(PoolStats* s) {
  s->used = count_used();
  s->free_blocks = (uint8_t)(POOL_BLOCKS - s->used);
  uint8_t best = 0, run = 0;
  for (uint8_t i = 0; i < POOL_BLOCKS; i++) {
    if (used_mask & bit(i)) run = 0; else { run++; if (run > best) best = run; }
  }
  s->largest_free = best;
  s->alloc_ok = n_ok; s->alloc_fail = n_fail; s->peak_used = peak;
}

void pool_snapshot(PoolSnap* s) {
  s->used = used_mask; s->head = head_mask;
  for (uint8_t i = 0; i < POOL_BLOCKS; i++) { s->owner[i] = owner_of[i]; s->run[i] = run_len[i]; s->gen[i] = gen_of[i]; }
}

void pool_snap_block(const PoolSnap* s, uint8_t idx, PoolBlk* b) {
  b->used = (s->used >> idx) & 1;
  b->is_head = (s->head >> idx) & 1;
  b->owner = b->used ? s->owner[idx] : 0;
  b->handle = b->is_head ? (uint8_t)((s->gen[idx] << 3) | idx) : 0;
  b->run = b->is_head ? s->run[idx] : 0;
}

void pool_block(uint8_t idx, PoolBlk* b) {
  PoolSnap s;
  pool_snapshot(&s);
  pool_snap_block(&s, idx, b);
}

#ifdef POOL_TEST_HOOKS
void pool_test_corrupt(uint8_t kind) {
  switch (kind) {
    case 0: head_mask |= 0x80; break;                       // head bit on a free block
    case 1: for (uint8_t i = 0; i < POOL_BLOCKS; i++) if (head_mask & bit(i)) { run_len[i] = 0; break; } break;
    case 2: used_mask |= 0x40; break;                       // used block that is not part of any run
    case 3: for (uint8_t i = 0; i < POOL_BLOCKS; i++) if (head_mask & bit(i) && run_len[i] > 1) { owner_of[i + 1] ^= 1; break; } break;
  }
}
#endif
