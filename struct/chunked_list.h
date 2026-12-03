#ifndef STRUCT_CHUNKED_LIST_H
#define STRUCT_CHUNKED_LIST_H

#include "vex.h"
#include "atomic/atomic.h"

#include "struct/list.h"

/**
 * struct/chunked_list.h, the ChunkedList class: a never-moved radix-paged list.
 *
 * Sibling of struct/List (which grows one contiguous stride buffer and therefore
 * MOVES every element on growth). A ChunkedList stores rows in never-moved leaf
 * blocks reached through a RADIX PAGE TABLE: a growable root, any number of
 * fixed-radix internal levels, and a page-sized leaf. A row's address is stable
 * for the list's whole life, so a pointer handed out once (or an address patched
 * into code) stays valid until free.
 *
 * The page walk is a bounded number of dependent loads, not a linked list: the
 * root is a flat array, every internal node is a flat array, and a leaf is a
 * contiguous run of rows. Radices are powers of two, so every hop is shift/mask
 * (chunk = index >> shift, digit = (index >> shift) & mask), no divide, no
 * branch. Leaf rows default to one page (4096 / stride), so one leaf is one
 * streaming unit and one address-translation entry. This is a data-oriented
 * page table, not pointer chasing (the Data-Oriented Storage Law).
 *
 * TWO WAYS TO BUILD IT:
 * 1. Byte budget (the historical form): ChunkedList_1/_2/_3(elementClass,
 * [stride,] chunkBytes). Always a 2-level table (root to leaf).
 * 2. Radix form (the variadic macro): ChunkedList(T, ...) / RadixList(T, ...).
 *
 * CONCURRENCY CONTRACT (read before sharing across threads):
 * - addSlot and reserve are safe from any number of writer threads: the gate
 * serializes the whole claim-plus-growth-plus-commit step, so every claimed
 * row is handed out exactly once.
 * - slot, getChunk, size, length, capacity, isEmpty, getChunkCount and
 * packInto are lock-free and safe concurrently with writers.
 * - setChunkBytes is setup-time only: call it before the list is shared and
 * never concurrently with any other call.
 * - free requires quiescence: no concurrent readers or writers.
 */

#define VEX_CHUNKED_BYTES_DEFAULT 128u
#define VEX_CHUNKED_DIR_INIT 64u
#define VEX_CHUNKED_PAGE_BYTES 4096u
#define VEX_CHUNKED_INTERNAL_RADIX_DEFAULT 512u
#define VEX_CHUNKED_LINK_BYTES 8u

;;INTENTION("*_LAYER_DEFAULT sentinels are negative high-bit FourCCs so they never collide with a real fan-out; do not normalize to round numbers")
#define CHUNKED_LIST_TWO_LAYER_DEFAULT ((i32) 0xD4574F21)
#define CHUNKED_LIST_THREE_LAYER_DEFAULT ((i32) 0xD4485245)
#define RADIX_LIST_TWO_LAYER_DEFAULT CHUNKED_LIST_TWO_LAYER_DEFAULT
#define RADIX_LIST_THREE_LAYER_DEFAULT CHUNKED_LIST_THREE_LAYER_DEFAULT

/**
 * One root generation (copy-on-write snapshot unit) of a ChunkedList.
 *
 * struct ChunkDir *prev  - previous generation (freed last at teardown)
 * u32 capacity           - depth-1 slots in this generation
 * u32 pad                - explicit padding so slots[] is 8-byte aligned
 * _Atomic(u8*) slots[]   - depth-1 objects (internal nodes or leaves)
 */
typedef struct ChunkDir {
    struct ChunkDir *prev;
    u32 capacity;
    u32 pad;
    _Atomic(u8*) slots[];
} ChunkDir;

/**
 * Never-moved radix-paged list implementing the polymorphic List interface
 * (embed-first: ChunkedListData embeds ListData at offset 0).
 *
 * ListData base           - polymorphic List header + CollectionData mirror at offset 0
 * _Atomic(any) directory  - current root generation (COW; generations never freed mid-run)
 * _Atomic u32 chunkCount  - published leaves (lock-free reader bound)
 * _Atomic u32 committed   - published rows (lock-free reader bound)
 * u32 rowsPerChunk        - rows per leaf (power of two, >= 1; geometry)
 * u32 rowShift            - log2(rowsPerChunk)
 * u32 rowMask             - rowsPerChunk - 1
 * u32 chunkBytes          - byte budget of one leaf (>= 16)
 * u32 levels              - pointer hops root..leaf (>= 2)
 * u32 *radices            - [levels] fan-out per depth; [0] = initial root slots
 * u32 *shifts             - [levels] bit offset of each depth's digit ([levels-1] == 0)
 * u32 *masks              - [levels] radix-1 per depth ([0] unused: the root is growable)
 * SpinLock lock           - claim + growth + commit; try-locked, 100ms bounded
 */
;;CLASSNAME("ChunkedList")
CLASS(ChunkedList) {
    ListData base;
    _Atomic(any) directory;
    _Atomic u32 chunkCount;
    _Atomic u32 committed;
    u32 rowsPerChunk;
    u32 rowShift;
    u32 rowMask;
    u32 chunkBytes;
    u32 levels;
    u32 *radices;
    u32 *shifts;
    u32 *masks;
    SpinLock lock;
};

typedef ChunkedList RadixList;

static inline ChunkedList ChunkedList_zero()
{
    ChunkedList c;
    c.id = 0;
    c.pointer = nullptr;
    return c;
}

static inline ChunkedList ChunkedList_fromRaw(u64 id, any ptr)
{
    ChunkedList c;
    c.id = id;
    c.pointer = (ChunkedListData*) ptr;
    return c;
}

#define ChunkedList_of(obj) ChunkedList_fromRaw((obj).id, (obj).pointer)

List ChunkedList_newLayout(ElementLayout layout, u32 chunkBytes, MemoryArena *arena);
List ChunkedList_newRadix(ElementLayout layout, const i32 *radices, bytes count, MemoryArena *arena);

#define ChunkedList_ctor_1(T)                    ChunkedList_newLayout(ElementLayout_of(T), VEX_CHUNKED_PAGE_BYTES, Re_arena())
#define ChunkedList_ctor_2(T, chunkBytes)        ChunkedList_newLayout(ElementLayout_of(T), (chunkBytes), Re_arena())
#define ChunkedList_ctor_3(T, chunkBytes, arena) ChunkedList_newLayout(ElementLayout_of(T), (chunkBytes), (arena))
#define ChunkedList(...)                         CONSTRUCTOR_DISPATCH(ChunkedList_ctor, __VA_ARGS__)

#define RadixList(T, ...)                                                        \
    ChunkedList_newRadix(ElementLayout_of(T),                                    \
        (const i32[]){ __VA_ARGS__ },                                            \
        sizeof((const i32[]){ __VA_ARGS__ }) / sizeof(i32),                      \
        Re_arena())

/** Legacy numeric-class constructors (all returned instances also implement List). */
ChunkedList ChunkedList_1(u32 elementClass);
ChunkedList ChunkedList_2(u32 elementClass, u32 chunkBytes);
ChunkedList ChunkedList_3(u32 elementClass, u32 stride, u32 chunkBytes);
ChunkedList ChunkedList_paged(u32 elementClass, u32 stride, const i32 *radices, bytes count);

/** Direct List-typed fast-path operations on any ChunkedList-backed List handle. */
bool ChunkedList_isChunkedList(List self);
any ChunkedList_get(List self, bytes index);
any ChunkedList_emplace(List self);
bool ChunkedList_addBytes(List self, const_any src, bytes elemBytes);
bool ChunkedList_setBytes(List self, bytes index, const_any src, bytes elemBytes);
fn ChunkedList_toString(List self, utf8 *dest, bytes cap, bool *outTruncated);
fn ChunkedList_toStringStruct(List self, utf8 *dest, bytes cap, bool *outTruncated);

#define ChunkedList_add(list, value)                                             \
    ({                                                                           \
        auto _vex_clist_add_val = (value);                                       \
        ChunkedList_addBytes((list), &_vex_clist_add_val,                        \
                             sizeof(_vex_clist_add_val));                        \
    })

#define ChunkedList_set(list, index, value)                                      \
    ({                                                                           \
        auto _vex_clist_set_val = (value);                                       \
        ChunkedList_setBytes((list), (index), &_vex_clist_set_val,               \
                             sizeof(_vex_clist_set_val));                        \
    })

#define ChunkedList_getAs(list, index, T) List_getAs((list), (index), T)

/**
 * Releases backing storage owned by a ChunkedListData block without freeing the handle block.
 * @param ptr raw ChunkedListData* or ListData* pointer
 */
fn ChunkedList_releaseBackingRaw(any ptr);

/**
 * Releases backing storage and frees/poisons the ChunkedList or List handle in place.
 * @param obj lvalue ChunkedList or List handle
 */
#define ChunkedList_free(obj) ({ \
    _Static_assert(sizeof(obj) == sizeof(Object), "ChunkedList_free requires a 16-byte CLASS handle"); \
    ChunkedList_releaseBackingRaw((obj).pointer); \
    Object_free(obj); \
})

/**
 * Append a zeroed row and return its stable address. Thread-safe.
 */
u8 *ChunkedList_addSlot(ChunkedList self);

/**
 * Pre-allocate room for `rows` without activating any.
 */
bool ChunkedList_reserve(ChunkedList self, u32 rows);

/**
 * Snapshot rows into a flat caller buffer.
 */
bool ChunkedList_packInto(ChunkedList self, u8 *dest, bytes destCap, u32 *outRows, bool *outTruncated);

/**
 * Stable row address, lock-free.
 */
u8 *ChunkedList_slot(ChunkedList self, u32 index);

/** Leaf base address, lock-free. */
u8 *ChunkedList_getChunk(ChunkedList self, u32 chunkIndex);

/** Next leaf in the chain, lock-free. */
u8 *ChunkedList_nextChunk(ChunkedList self, const u8 *chunk);

typedef fn (*ChunkedListChunkFn)(u8 *chunk, u32 chunkIndex, any userdata);
fn ChunkedList_forEachChunk(ChunkedList self, ChunkedListChunkFn fn, any userdata);

fn ChunkedList_setChunkBytes(ChunkedList self, u32 chunkBytes);

u32 ChunkedList_size(ChunkedList self);
u32 ChunkedList_length(ChunkedList self);
u32 ChunkedList_capacity(ChunkedList self);
bool ChunkedList_isEmpty(ChunkedList self);
;;TEST
u64 ChunkedList_exhaustionCount(ChunkedList self);
u32 ChunkedList_elementClassId(ChunkedList self);
u32 ChunkedList_stride(ChunkedList self);
u32 ChunkedList_getChunkCount(ChunkedList self);
u32 ChunkedList_getRowsPerChunk(ChunkedList self);
u32 ChunkedList_getChunkBytes(ChunkedList self);
u32 ChunkedList_getLevels(ChunkedList self);

#endif
