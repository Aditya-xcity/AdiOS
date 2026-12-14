# Host-backed virtual memory

## What it is, and what it is not
The ATmega328P has 2 KB of SRAM. AdiOS adds a second tier: a byte array in the **laptop's RAM**, reached over the serial link ([PROTOCOL.md](PROTOCOL.md)). The firmware decides everything: which pages are resident, which are evicted, when dirty pages are written back and what is allocated. The laptop only answers "read N bytes at A" and "write these bytes at A" (`tools/storage_bridge.py`).

It is a software-managed address space reached only through `vm_read` / `vm_write` and the `x*` commands. It is **not** physical RAM: it does not extend the AVR stack, heap, pointers or PROGMEM, it is volatile (a bridge restart loses it), and a miss costs about 80 times a hit. It exists to run programs whose working set exceeds SRAM (the AdiCPU-8's 64 KB address space) and to make paging, locality and replacement policy measurable on a real device.

## Design
- **No page table.** The store is addressed by virtual address (identity mapping), so only resident frames are tracked: one small entry per frame (tag, valid, dirty, pinned, age). Lookup is a linear scan of 4 to 6 entries. Manager metadata on the AVR is 79 bytes.
- **Frames come from the shared pool.** A frame is a 32-byte pool block owned by the VM, so the page cache and task memory share one allocator and `blocks` shows who holds what. The default is 4 frames; the `cpu+gfx` profile uses 6.
- **Replacement** is FIFO or LRU, selectable at run time (`swap policy fifo|lru`), with `swap frames 1..4` to limit the frames in use (Belady-style experiments). Write policy is write-back with a dirty bit.
- **Extent allocator** (`xalloc`): up to 8 live allocations, page-rounded, first fit over the gaps. A handle is the slot number; a freed slot is rejected as `BAD HANDLE`. A new allocation is **unwritten**: reads report `NO DATA`, never zeros, unless `xalloc N z` was used. A partial write into an unwritten page is refused because the rest of the page would be invented.
- **Capacity** is reported by the bridge when the link comes up (1 MB by default) and is never assumed.

## Write safety
1. The bridge validates length, bounds and CRC and then stores the whole page; a truncated or corrupt frame is never applied.
2. A write is acknowledged with the CRC-16 of the bytes **as stored**. The firmware compares it with its own CRC before clearing the dirty bit; a mismatch keeps the page dirty.
3. A retry reuses the request's sequence number and the bridge replays its cached reply, so a lost acknowledgement never applies a write twice. The cache key includes the request body, because sequence numbers restart after an Arduino reset.
4. Consistency is per page. A logical write that spans pages can be interrupted between pages; there is no journal. If the Arduino resets during a write-back, dirty RAM is lost and the store keeps whole, earlier pages.

## Failure handling
- Timeout 1 s per attempt, 3 attempts. After three consecutive backend failures the cache goes offline: resident pages are still served, misses fail fast with `LINK DOWN (cache only)`, and **dirty pages are pinned, never dropped**.
- Recovery: restart the bridge, `link up`, `swap sync` writes the pinned pages back.
- A bridge restart changes the session id. Pages the new session never stored are reported lost (`NO DATA (unwritten/lost)`), never zero-filled.
- A blocking miss stalls the cooperative scheduler for up to 3 s in the worst case (three timed-out attempts). While a transaction waits, the firmware runs the scheduler and display only when at least 260 B of stack are free.

## Measured (board, 250000 baud, `tools/linkdev.py`)
| Operation | Cost |
|---|---|
| cache hit (4-byte read) | 40-49 us |
| clean miss, 32 B page | 3.4-3.8 ms (wire time about 2.0 ms) |
| write-back plus eviction | 4.3-5.4 ms |
| random single-byte read over 768 B, 4 frames | 3.0-3.1 ms (7 of 48 hits) |
| lossy bridge (8% replies dropped, 5% corrupted) | 30 writes and 30 reads exact, retries observed, no corrupt frame accepted |
| dead bridge | operation fails after about 3 s, hits still served, both ends return to 9600 |

FIFO and LRU are equal within noise on the device's access pattern. The host simulation reproduces the textbook counts (FIFO with 3 frames: 9 faults, with 4 frames: 10, Belady's anomaly; LRU: 10 and 8). Test coverage is in [TESTING.md](TESTING.md).

## Not implemented
Asynchronous (non-blocking) page transfers, frame-table inspection commands, and any file system. The `mem` image has little flash left, so these would need another feature to go.
