/**
 * struct/chunked_list.c, never-moved radix-paged list implementation.
 *
 * A growable copy-on-write root, any number of fixed-radix internal levels, and
 * a page-sized leaf. Every hop is shift/mask; a leaf is a contiguous run of
 * rows. The 2-level byte-budget form is the degenerate case (root  to  leaf).
 */

#include "vex.h"
#include "atomic/atomic.h"

#include "struct/chunked_list.h"
#include "struct/exhaustion.h"
#include "nio/mem.h"
#include "struct/stride.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ChunkedList
 * ============================================================================
 * Never-moved radix-paged list: rows live in stable leaves reached through a
 * page table (a growable COW root, fixed-radix internal nodes, a page-sized
 * leaf), so a row address handed out once stays valid until free, the sibling
 * struct/List grows one contiguous buffer and therefore moves every element on
 * growth. Radices are powers of two, so every hop is shift/mask with no divide.
 *
 * The root is copy-on-write (old generations stay mapped and valid for racing
 * readers); internal nodes and leaves are published with an acquire/release
 * handoff and never move; the gate serializes claim-plus-growth-plus-commit with
 * a bounded 100ms try-lock per the Bounded Wait Law. Levels default to 2 (root
 *  to  leaf) for the byte-budget constructors; the radix form builds any depth.
 * Lives at R2 as a leaf container behavior.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: ChunkedList (struct/chunked_list.c)
 * ============================================================================
 * Never-moved radix-paged list: rows live in stable leaves, so a row address
 * handed out once stays valid until free.
 *
 * Concurrency: addSlot and reserve are safe from any number of writers, the
 * gate serializes the whole claim-plus-growth-plus-commit step, so every row is
 * handed out exactly once. slot, getChunk, the count getters and packInto are
 * lock-free and safe concurrently with writers: the committed count is stored
 * only after the row's leaf is published, so index < committed implies the row
 * resolves. setChunkBytes is setup-time only and free requires quiescence.
 *
 * Storage: radices[d] is the fan-out of a node at depth d (powers of two), and
 * the leaf radix is radices[levels-1] = rowsPerChunk. shifts[d] is the bit
 * offset of depth d's digit; masks[d] = radices[d]-1 (masks[0] is unused, the
 * root is growable). Lookup is digit = (index >> shifts[d]) & masks[d] with no
 * divide. The root generation is copy-on-write; internal nodes and leaves are
 * atomic pointers published only after initialization.
 *
 * STRUCT FIELDS (Mirroring struct/chunked_list.h):
 * ----------------------------------------------------------------------------
 *   ChunkedList {
 *     Collection collection;     // gate-maintained mirror; quiesced reads only under concurrency
 *     _Atomic(any) directory;  // current root generation (COW; generations never freed mid-run)
 *     _Atomic u32 chunkCount; // published leaves (lock-free reader bound)
 *     _Atomic u32 committed;  // published rows (lock-free reader bound)
 *     u32 rowsPerChunk;     // rows per leaf (power of two, >= 1; geometry)
 *     u32 rowShift;         // log2(rowsPerChunk)
 *     u32 rowMask;          // rowsPerChunk - 1
 *     u32 chunkBytes;       // byte budget of one leaf (>= 16)
 *     u32 levels;           // pointer hops root..leaf (>= 2)
 *     u32 *radices;         // [levels] fan-out per depth; [0] = initial root slots
 *     u32 *shifts;          // [levels] bit offset of each depth's digit
 *     u32 *masks;           // [levels] radix-1 per depth
 *     SpinLock lock;             // claim + growth + commit; try-locked, 100ms bounded
 *   }
 *
 * PRIVATE HELPERS (kept file-local, pure data + growth math only):
 * ----------------------------------------------------------------------------
 *   ChunkDir {                // one root generation (COW snapshot unit)
 *     struct ChunkDir *prev;  // previous generation, freed at teardown
 *     u32 capacity;      // depth-1 slots in THIS generation
 *     u32 pad;           // explicit padding so slots[] is 8-byte aligned
 *     _Atomic(u8*) slots[]; // depth-1 objects (nodes or leaves)
 *   }
 *   pow2Rows(stride, chunkBytes)      // largest power-of-two rows for a budget
 *   pow2Floor(n)                      // largest power of two <= n (min 1)
 *   shiftOf(rows)                     // log2 of a power-of-two row count
 *   pageLeafRows(stride)              // default page-sized leaf (pow2 <= 4096/stride)
 *   directoryOf(self)                 // lock-free root generation load
 *   digitOf(self, index, depth)       // shift/mask digit at a depth
 *   leafAtRow(self, index)            // lock-free leaf resolve by row index
 *   rowAt(self, index)                // lock-free stable row resolve
 *   leafLinkOffset(self)              // 8-byte-aligned tail-link offset in a leaf
 *   nodeAlloc(self, depth)            // allocate + zero one node or leaf
 *   dirGrow(self)                     // COW root doubling (gate held, cold)
 *   ensureRootSlotLocked(self, slot)  // grow the root until slot fits (gate held)
 *   chunkAddLocked(self)              // create + publish one leaf (gate held, cold)
 *   ensureChunksLocked(self, need)    // growth gate body (gate held, cold)
 *   ensureChunks(self, need)          // bounded-lock growth gate
 *   buildPaged(elementClass, stride, radices, levels, chunkBytes) // shared builder
 *   freeSubtree(node, self, depth)    // recursive teardown free
 *
 * FUNCTION REGISTRY:
 * ----------------------------------------------------------------------------
 * Constructors:
 *   - ChunkedList(elementClass, stride, r0, ..., leafRows) : radix form
 *   - ChunkedList_paged(elementClass, stride, radices, count)
 *   - ChunkedList_1(elementClass)                    : ChunkedList_1(elementClass)
 *   - ChunkedList_2(elementClass, chunkBytes)        : ChunkedList_2(elementClass, chunkBytes)
 *   - ChunkedList_3(elementClass, stride, chunkBytes): 2-level byte-budget form
 *
 * Core Functions:
 *   - ChunkedList_free(self)
 *   - ChunkedList_addSlot(self)
 *   - ChunkedList_reserve(self, rows)
 *   - ChunkedList_packInto(self, dest, destCap, outRows, outTruncated)
 *   - ChunkedList_slot(self, index)
 *   - ChunkedList_getChunk(self, chunkIndex)
 *   - ChunkedList_nextChunk(self, chunk)
 *   - ChunkedList_forEachChunk(self, fn, userdata)
 *
 * Setters:
 *   - ChunkedList_setChunkBytes(self, chunkBytes)
 *
 * Getters:
 *   - ChunkedList_size(self)
 *   - ChunkedList_length(self)
 *   - ChunkedList_capacity(self)
 *   - ChunkedList_isEmpty(self)
 *   - ChunkedList_elementClassId(self)
 *   - ChunkedList_stride(self)
 *   - ChunkedList_getChunkCount(self)
 *   - ChunkedList_getRowsPerChunk(self)
 *   - ChunkedList_getChunkBytes(self)
 *   - ChunkedList_getLevels(self)
 * ============================================================================
 */

;;GETTER
static inline const ListOps *clList_ops(const ListData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *clList_arena(const ListData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout clList_layout(const ListData *x)
{
    return (*x).layout;
}

;;GETTER
static inline ListKind clOps_kind(const ListOps *ops)
{
    return (*ops).kind;
}

;;GETTER
static inline ListData *clObj_base(ChunkedListData *obj)
{
    return &(*obj).base;
}

;;GETTER
static inline const ListData *clObj_baseConst(const ChunkedListData *obj)
{
    return &(*obj).base;
}


/**
 * Growth gate bound (the Bounded Wait Law): 100ms is ~6 frames of slack and
 * only expires when another thread is wedged, never on a healthy path.
 */
#define VEX_CHUNKED_LOCK_NANOS 100000000ll

/** PRIVATE HELPERS (ChunkDir defined in struct/chunked_list.h) */

/**
 * Largest power of two rows that fits a byte budget (min 1). The loop test
 * divides instead of shifting so it cannot wrap on large budgets.
 */
static u32 pow2Rows(bytes stride, u32 chunkBytes) {
    if (stride == 0u) 
        return 1u;

    u32 rows = (u32)(chunkBytes / stride);

    if (rows == 0u) 
        return 1u;

    u32 p = 1u;

    while (p <= (rows >> 1)) 
        p <<= 1u;

    return p;
}

static u32 shiftOf(u32 rows) {
    if (rows == 0u) 
        return 0u;

    u32 shift = 0;

    while ((1u << shift) < rows) 
        shift++;

    return shift;
}

/** Largest power of two <= n (min 1). */
static u32 pow2Floor(u32 n) {
    if (n <= 1u) 
        return 1u;

    u32 p = 1u;

    while (p <= (n >> 1)) 
        p <<= 1u;

    return p;
}

/** Default radix-form leaf: one page of rows. */
static u32 pageLeafRows(bytes stride) {
    if (stride == 0u) 
        stride = 1u;

    return pow2Floor((u32)(VEX_CHUNKED_PAGE_BYTES / stride));
}

;;GETTER
static const CollectionData *ChunkedList_collection(const ChunkedListData *self)
{
    return (const CollectionData*) self;
}

;;GETTER
static CollectionData *ChunkedList_collectionMut(ChunkedListData *self)
{
    return (CollectionData*) self;
}

;;GETTER
static const _Atomic(any) *ChunkedList_directoryPtr(const ChunkedListData *self) {
    return &(*self).directory;
}

;;GETTER
static _Atomic(any) *ChunkedList_directoryMut(ChunkedListData *self) {
    return &(*self).directory;
}

;;GETTER
static const _Atomic u32 *ChunkedList_chunkCountPtr(const ChunkedListData *self) {
    return &(*self).chunkCount;
}

;;GETTER
static _Atomic u32 *ChunkedList_chunkCountMut(ChunkedListData *self) {
    return &(*self).chunkCount;
}

;;GETTER
static const _Atomic u32 *ChunkedList_committedPtr(const ChunkedListData *self) {
    return &(*self).committed;
}

;;GETTER
static _Atomic u32 *ChunkedList_committedMut(ChunkedListData *self) {
    return &(*self).committed;
}

;;GETTER
static u32 ChunkedList_rowsPerChunk(const ChunkedListData *self) {
    return (*self).rowsPerChunk;
}

;;GETTER
static u32 ChunkedList_rowShift(const ChunkedListData *self) {
    return (*self).rowShift;
}

;;GETTER
static u32 ChunkedList_rowMask(const ChunkedListData *self) {
    return (*self).rowMask;
}

;;GETTER
static u32 ChunkedList_chunkBytes(const ChunkedListData *self) {
    return (*self).chunkBytes;
}

;;GETTER
static u32 ChunkedList_levels(const ChunkedListData *self) {
    return (*self).levels;
}

;;GETTER
static u32 *ChunkedList_radices(const ChunkedListData *self) {
    return (*self).radices;
}

;;GETTER
static u32 *ChunkedList_shifts(const ChunkedListData *self) {
    return (*self).shifts;
}

;;GETTER
static u32 *ChunkedList_masks(const ChunkedListData *self) {
    return (*self).masks;
}

;;GETTER
static SpinLock *ChunkedList_lockMut(ChunkedListData *self) {
    return &(*self).lock;
}

;;SETTER
static fn ChunkedList_setRowsPerChunk(ChunkedListData *self, u32 rowsPerChunk) {
    (*self).rowsPerChunk = rowsPerChunk;
}

;;SETTER
static fn ChunkedList_setRowShift(ChunkedListData *self, u32 rowShift) {
    (*self).rowShift = rowShift;
}

;;SETTER
static fn ChunkedList_setRowMask(ChunkedListData *self, u32 rowMask) {
    (*self).rowMask = rowMask;
}

;;SETTER
static fn ChunkedList_setChunkBytesRaw(ChunkedListData *self, u32 chunkBytes) {
    (*self).chunkBytes = chunkBytes;
}

;;SETTER
static fn ChunkedList_setLevels(ChunkedListData *self, u32 levels) {
    (*self).levels = levels;
}

;;SETTER
static fn ChunkedList_setRadices(ChunkedListData *self, u32 *radices) {
    (*self).radices = radices;
}

;;SETTER
static fn ChunkedList_setShifts(ChunkedListData *self, u32 *shifts) {
    (*self).shifts = shifts;
}

;;SETTER
static fn ChunkedList_setMasks(ChunkedListData *self, u32 *masks) {
    (*self).masks = masks;
}

;;SETTER
static fn ChunkedList_setLock(ChunkedListData *self, SpinLock lock) {
    (*self).lock = lock;
}

;;GETTER
static ChunkDir *ChunkDir_prev(const ChunkDir *dir) {
    return (*dir).prev;
}

;;GETTER
static u32 ChunkDir_capacity(const ChunkDir *dir) {
    return (*dir).capacity;
}


;;GETTER
static _Atomic(u8*) *ChunkDir_slotsMut(ChunkDir *dir) {
    return (*dir).slots;
}

;;SETTER
static fn ChunkDir_setPrev(ChunkDir *dir, ChunkDir *prev) {
    (*dir).prev = prev;
}

;;SETTER
static fn ChunkDir_setCapacity(ChunkDir *dir, u32 capacity) {
    (*dir).capacity = capacity;
}

;;SETTER
static fn ChunkDir_setPad(ChunkDir *dir, u32 pad) {
    (*dir).pad = pad;
}

;;GETTER
static u32 ClColl_stride(const CollectionData *coll) {
    return (*coll).stride;
}

;;GETTER
static u32 ClColl_elementClass(const CollectionData *coll) {
    return (*coll).elementClass;
}

;;SETTER
static fn ClColl_setActiveCount(CollectionData *c, u32 activeCount)
{
    (*c).activeCount = activeCount;
}

;;SETTER
static fn ClColl_setElementClass(CollectionData *c, u32 elementClass)
{
    (*c).elementClass = elementClass;
}

;;SETTER
static fn ClColl_setCapacity(CollectionData *c, u32 capacity)
{
    (*c).capacity = capacity;
}

static ChunkDir *directoryOf(const ChunkedListData *self) {
    return (ChunkDir*) atomic_load_explicit(ChunkedList_directoryPtr(self), memory_order_acquire);
}

/** Shift/mask digit at a depth. Depth 0 (the root) is unmasked: it is growable. */
static inline u32 digitOf(const ChunkedListData *self, u32 index, u32 depth) {
    u32 v = index >> ChunkedList_shifts(self)[depth];

    return depth == 0u ? v : (v & ChunkedList_masks(self)[depth]);
}

/** Lock-free leaf resolve by row index (no offset): null when not published yet. */
static u8 *leafAtRow(const ChunkedListData *self, u32 index) {
    ChunkDir *dir = directoryOf(self);

    if (!dir) 
        return nullptr;

    u32 d0 = digitOf(self, index, 0u);

    if (d0 >= ChunkDir_capacity(dir)) 
        return nullptr;

    u8 *node = atomic_load_explicit(&ChunkDir_slotsMut(dir)[d0], memory_order_acquire);

    if (!node) 
        return nullptr;

    u32 levels = ChunkedList_levels(self);

    for (u32 depth = 1u; depth < levels - 1u; depth++) {
        _Atomic(u8*) *children = (_Atomic(u8*) *) node;

        u32 digit = digitOf(self, index, depth);

        node = atomic_load_explicit(&children[digit], memory_order_acquire);

        if (!node) 
            return nullptr;
    }

    return node;
}

/**
 * Lock-free stable row resolve: null when the row is not published yet.
 * Callers bound index by the committed count first; the committed store lands
 * only after the leaf publish, so index < committed implies non-null here.
 */
static u8 *rowAt(const ChunkedListData *self, u32 index) {
    u8 *leaf = leafAtRow(self, index);

    if (!leaf) 
        return nullptr;

    const CollectionData *coll = ChunkedList_collection(self);

    bytes stride = ClColl_stride(coll);

    return leaf + (bytes)(index & ChunkedList_rowMask(self)) * stride;
}

/**
 * Byte offset of a leaf's tail link: the row Bytes rounded UP to 8 Bytes so the
 * link is naturally aligned. The link is written once (when the next leaf is
 * created) and read with acquire/release.
 */
static bytes leafLinkOffset(const ChunkedListData *self) {
    const CollectionData *coll = ChunkedList_collection(self);

    bytes rowsBytes = (bytes)ChunkedList_rowsPerChunk(self) * (bytes)ClColl_stride(coll);

    return (rowsBytes + (bytes)(VEX_CHUNKED_LINK_BYTES - 1u)) & ~(bytes)(VEX_CHUNKED_LINK_BYTES - 1u);
}

/**
 * Allocate + zero one node at `depth`: an internal pointer array, or a leaf of
 * rows at the deepest depth (plus the tail link).
 */
static u8 *nodeAlloc(const ChunkedListData *self, u32 depth)
{
    u32 radix = ChunkedList_radices(self)[depth];
    MemoryArena *arena = clList_arena(clObj_baseConst(self));

    if(depth == ChunkedList_levels(self) - 1u) {
        bytes Bytes = leafLinkOffset(self) + (bytes) VEX_CHUNKED_LINK_BYTES;
        const CollectionData *coll = ChunkedList_collection(self);
        u64 chunkType = Type_make(PROJ_VEXSPOKE, FORM_ARRAY, ClColl_elementClass(coll));
        u8 *leaf = (u8*) MemoryArena_alloc(arena, chunkType, Bytes);

        if(leaf)
            memset(leaf, 0, Bytes);

        return leaf;
    }

    bytes Bytes = (bytes) radix * sizeof(_Atomic(u8*));
    u8 *node = (u8*) MemoryArena_alloc(arena, TYPE_CHUNKED_LIST, Bytes);

    if(node)
        memset(node, 0, Bytes);

    return node;
}

/**
 * Copy-on-write root doubling: publish a bigger generation, keep the old one
 * valid forever (the arraycopy of the cold path, node pointers only). Gate
 * held by the caller: exactly one grower, so chunkCount only moves here.
 */
static bool dirGrow(ChunkedListData *self)
{
    ChunkDir *old = directoryOf(self);
    u32 oldCap = old ? ChunkDir_capacity(old) : 0u;

    if(oldCap > (UINT32_MAX / 2u))
        return false;

    u32 newCap = oldCap == 0u ? VEX_CHUNKED_DIR_INIT : oldCap * 2u;
    bytes Bytes = sizeof(ChunkDir) + (bytes) newCap * sizeof(_Atomic(u8*));
    MemoryArena *arena = clList_arena(clObj_baseConst(self));
    ChunkDir *next = (ChunkDir*) MemoryArena_alloc(arena, TYPE_CHUNKED_LIST, Bytes);

    if(!next) {
        (discard) collection_reportExhaustion(ChunkedList_collectionMut(self), Bytes);

        return false;
    }

    ChunkDir_setPrev(next, old);
    ChunkDir_setCapacity(next, newCap);
    ChunkDir_setPad(next, 0u);

    _Atomic(u8*) *nextSlots = ChunkDir_slotsMut(next);
    memset(&nextSlots[0], 0, (bytes) newCap * sizeof(_Atomic(u8*)));

    u32 have = old ? ChunkDir_capacity(old) : 0u;
    _Atomic(u8*) *oldSlots = old ? ChunkDir_slotsMut(old) : nullptr;

    for(u32 i = 0; i < have; i++)
        atomic_store_explicit(&nextSlots[i], atomic_load_explicit(&oldSlots[i], memory_order_relaxed), memory_order_relaxed);

    atomic_store_explicit(ChunkedList_directoryMut(self), next, memory_order_release);

    return true;
}

/** Grow the root until depth-1 slot `slot` exists. Gate held. */
static bool ensureRootSlotLocked(ChunkedListData *self, u32 slot) {
    ChunkDir *dir = directoryOf(self);

    while (!dir || slot >= ChunkDir_capacity(dir)) {
        if (!dirGrow(self)) 
            return false;

        dir = directoryOf(self);

        if (!dir) 
            return false;
    }

    return true;
}

/**
 * Create + publish one leaf, walking (and creating) its internal path. Gate
 * held by the caller. Rows are zeroed before publish (acquire/release handoff).
 */
static bool chunkAddLocked(ChunkedListData *self) {
    u32 leafIndex = atomic_load(ChunkedList_chunkCountMut(self));

    if (leafIndex == UINT32_MAX) 
        return false;

    u32 rowShift = ChunkedList_rowShift(self);

    u32 index = leafIndex << rowShift;

    u32 levels = ChunkedList_levels(self);

    u32 d0 = digitOf(self, index, 0u);

    if (!ensureRootSlotLocked(self, d0)) 
        return false;

    ChunkDir *dir = directoryOf(self);

    if (!dir) 
        return false;

    _Atomic(u8*) *slot = &ChunkDir_slotsMut(dir)[d0];

    u8 *newLeaf = nullptr;

    for (u32 depth = 1u; depth < levels; depth++) {
        if (depth == levels - 1u) {
            u8 *leaf = nodeAlloc(self, depth);

            if (!leaf) 
                return false;

            atomic_store_explicit(slot, leaf, memory_order_release);

            newLeaf = leaf;

            break;
        }

        u8 *node = atomic_load_explicit(slot, memory_order_acquire);

        if (!node) {
            node = nodeAlloc(self, depth);

            if (!node) 
                return false;

            atomic_store_explicit(slot, node, memory_order_release);
        }

        _Atomic(u8*) *children = (_Atomic(u8*) *) node;

        u32 digit = digitOf(self, index, depth);

        slot = &children[digit];
    }

    if (newLeaf && leafIndex > 0u) {
        u8 *prev = leafAtRow(self, (leafIndex - 1u) << rowShift);

        if (prev) {
            _Atomic(any) *link = (_Atomic(any) *) (prev + leafLinkOffset(self));

            atomic_store_explicit(link, newLeaf, memory_order_release);
        }
    }

    atomic_store(ChunkedList_chunkCountMut(self), leafIndex + 1u);

    u64 cap = ((u64)leafIndex + 1u) * (u64)ChunkedList_rowsPerChunk(self);

    CollectionData *c = (CollectionData*) self;

    ClColl_setCapacity(c, cap > (u64)UINT32_MAX ? UINT32_MAX : (u32)cap);

    return true;
}

/** Growth gate body: publish leaves until `needChunks` exist. Gate held. */
static bool ensureChunksLocked(ChunkedListData *self, u32 needChunks) {
    while (atomic_load(ChunkedList_chunkCountMut(self)) < needChunks) 
        if (!chunkAddLocked(self)) 
            return false;
    return true;
}

/** Growth gate: bounded 100ms try-lock, drop-degrade false on contention or OOM. */
static bool ensureChunks(ChunkedListData *self, u32 needChunks) {
    if (needChunks <= atomic_load(ChunkedList_chunkCountMut(self))) 
        return true;

    if (!SpinLock_tryLockTimeout(ChunkedList_lockMut(self), VEX_CHUNKED_LOCK_NANOS)) 
        return false;

    bool ok = ensureChunksLocked(self, needChunks);

    SpinLock_unlock(ChunkedList_lockMut(self));

    return ok;
}

/** Recompute the shift/mask tables from radices (geometry change, gate held). */
static fn recomputeGeometry(ChunkedListData *self) {
    u32 levels = ChunkedList_levels(self);

    u32 *radices = ChunkedList_radices(self);

    u32 *shifts = ChunkedList_shifts(self);

    u32 *masks = ChunkedList_masks(self);

    u32 rows = radices[levels - 1u];

    ChunkedList_setRowsPerChunk(self, rows);

    ChunkedList_setRowShift(self, shiftOf(rows));

    ChunkedList_setRowMask(self, rows - 1u);

    shifts[levels - 1u] = 0u;

    masks[levels - 1u] = rows - 1u;

    for (u32 d = levels - 1u; d > 0u; d--) {
        shifts[d - 1u] = shifts[d] + shiftOf(radices[d]);

        masks[d - 1u] = (d - 1u) == 0u ? 0u : (radices[d - 1u] - 1u);
    }
}

static ListOps s_chunkedListOps;
static SpinLock s_chunkedListOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_chunkedListOpsReady = false;

static bool chunkedListIsKind(const ListData *self)
{
    if(!self)
        return false;

    const ListOps *ops = clList_ops(self);

    if(!ops)
        return false;

    return clOps_kind(ops) == LIST_KIND_CHUNKED;
}

static u32 chunkedListSizeRaw(const ChunkedListData *self);
static u32 chunkedListCapacityRaw(const ChunkedListData *self);
static bool chunkedListReserveRaw(ChunkedListData *self, u32 rows);
static u8 *chunkedListAddSlotRaw(ChunkedListData *self);
static u8 *chunkedListSlotRaw(const ChunkedListData *self, u32 index);

static any chunkedListGetRaw(const ListData *self, bytes index)
{
    if(!chunkedListIsKind(self))
        return nullptr;

    if(index > (bytes) UINT32_MAX)
        return nullptr;

    return chunkedListSlotRaw((const ChunkedListData*) self, (u32) index);
}

static any chunkedListEmplaceRaw(ListData *self)
{
    if(!chunkedListIsKind(self))
        return nullptr;

    return chunkedListAddSlotRaw((ChunkedListData*) self);
}

static bool chunkedListAddBytesRaw(ListData *self, const_any src, bytes elemBytes)
{
    if(!chunkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(clList_layout(self));

    if(elemBytes != stride) {
        THROW("ChunkedList_add: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(clList_layout(self)),
              stride);

        return false;
    }

    any slot = chunkedListAddSlotRaw((ChunkedListData*) self);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool chunkedListSetBytesRaw(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!chunkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(clList_layout(self));

    if(elemBytes != stride) {
        THROW("ChunkedList_set: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(clList_layout(self)),
              stride);

        return false;
    }

    any slot = chunkedListGetRaw(self, index);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool chunkedListInsertBytes(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!chunkedListIsKind(self) || !src)
        return false;

    if(index == (bytes) chunkedListSizeRaw((const ChunkedListData*) self))
        return chunkedListAddBytesRaw(self, src, elemBytes);

    THROW("ChunkedList: mid-list insert at index %zu is unsupported on never-moved paged storage",
          index);

    return false;
}

static bool chunkedListRemoveAt(ListData *self, bytes index)
{
    if(!chunkedListIsKind(self))
        return false;

    THROW("ChunkedList: remove at index %zu is unsupported on never-moved paged storage",
          index);

    return false;
}

static fn chunkedListClear(ListData *self)
{
    if(!chunkedListIsKind(self))
        return;

    THROW("ChunkedList: clear is unsupported on never-moved paged storage; free and recreate instead");
}

static bool chunkedListReserveList(ListData *self, bytes minCapacity)
{
    if(!chunkedListIsKind(self))
        return false;

    if(minCapacity > (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion((CollectionData*) self, minCapacity);

        return false;
    }

    return chunkedListReserveRaw((ChunkedListData*) self, (u32) minCapacity);
}

static bytes chunkedListCountList(const ListData *self)
{
    if(!chunkedListIsKind(self))
        return 0;

    return (bytes) chunkedListSizeRaw((const ChunkedListData*) self);
}

static bytes chunkedListCapacityList(const ListData *self)
{
    if(!chunkedListIsKind(self))
        return 0;

    return (bytes) chunkedListCapacityRaw((const ChunkedListData*) self);
}

static fn chunkedListDestroyList(ListData *self)
{
    if(!self)
        return;

    ChunkedList_releaseBackingRaw(self);
}

static const ListOps *chunkedListOps()
{
    if(atomic_load_explicit(&s_chunkedListOpsReady, memory_order_acquire))
        return &s_chunkedListOps;

    SpinLock_lock(&s_chunkedListOpsLock);

    if(!atomic_load_explicit(&s_chunkedListOpsReady, memory_order_relaxed)) {
        ListOps_setKind(&s_chunkedListOps, LIST_KIND_CHUNKED);
        ListOps_setKindName(&s_chunkedListOps, "ChunkedList");
        ListOps_setGet(&s_chunkedListOps, chunkedListGetRaw);
        ListOps_setSetBytes(&s_chunkedListOps, chunkedListSetBytesRaw);
        ListOps_setEmplace(&s_chunkedListOps, chunkedListEmplaceRaw);
        ListOps_setAddBytes(&s_chunkedListOps, chunkedListAddBytesRaw);
        ListOps_setInsertBytes(&s_chunkedListOps, chunkedListInsertBytes);
        ListOps_setRemoveAt(&s_chunkedListOps, chunkedListRemoveAt);
        ListOps_setClear(&s_chunkedListOps, chunkedListClear);
        ListOps_setReserve(&s_chunkedListOps, chunkedListReserveList);
        ListOps_setCount(&s_chunkedListOps, chunkedListCountList);
        ListOps_setCapacity(&s_chunkedListOps, chunkedListCapacityList);
        ListOps_setDestroy(&s_chunkedListOps, chunkedListDestroyList);
        atomic_store_explicit(&s_chunkedListOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_chunkedListOpsLock);

    return &s_chunkedListOps;
}

/**
 * Shared builder: allocate the struct + geometry tables in targetArena and bind
 * the polymorphic List header. `chunkBytes` 0 derives the leaf byte size from rows*stride.
 */
static ChunkedListData *buildPagedLayout(u32 elementClass, ElementLayout layout, const u32 *radixIn, u32 levels, u32 chunkBytes, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("ChunkedList: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return nullptr;
    }

    if(levels < 2u)
        levels = 2u;

    bytes stride = ElementLayout_stride(layout);

    if(stride > (bytes) UINT32_MAX)
        return nullptr;

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return nullptr;

    ChunkedListData *self = (ChunkedListData*) MemoryArena_alloc(targetArena, TYPE_CHUNKED_LIST, sizeof(ChunkedListData));

    if(!self) {
        (discard) Struct_reportConstructionExhaustion("chunked_list", sizeof(ChunkedListData));

        return nullptr;
    }

    memset(self, 0, sizeof(*self));

    if(!List_initBase((ListData*) self, TYPE_CHUNKED_LIST, chunkedListOps(), layout, targetArena)) {
        (discard) MemoryArena_free(targetArena, self);

        return nullptr;
    }

    ClColl_setElementClass((CollectionData*) self, elementClass);

    u32 *radices = (u32*) MemoryArena_alloc(targetArena, TYPE_CHUNKED_LIST, (bytes) levels * sizeof(u32));
    u32 *shifts = (u32*) MemoryArena_alloc(targetArena, TYPE_CHUNKED_LIST, (bytes) levels * sizeof(u32));
    u32 *masks = (u32*) MemoryArena_alloc(targetArena, TYPE_CHUNKED_LIST, (bytes) levels * sizeof(u32));

    if(!radices || !shifts || !masks) {
        (discard) Struct_reportConstructionExhaustion("chunked_list", (bytes) levels * sizeof(u32) * 3u);

        if(radices)
            (discard) MemoryArena_free(targetArena, radices);

        if(shifts)
            (discard) MemoryArena_free(targetArena, shifts);

        if(masks)
            (discard) MemoryArena_free(targetArena, masks);

        (discard) MemoryArena_free(targetArena, self);

        return nullptr;
    }

    for(u32 d = 0u; d < levels; d++) {
        u32 r = radixIn[d];
        radices[d] = r == 0u ? 1u : pow2Floor(r);
    }

    ChunkedList_setLevels(self, levels);
    ChunkedList_setRadices(self, radices);
    ChunkedList_setShifts(self, shifts);
    ChunkedList_setMasks(self, masks);

    recomputeGeometry(self);

    if(chunkBytes == 0u) {
        u64 b = (u64) radices[levels - 1u] * (u64) stride;
        chunkBytes = b > (u64) UINT32_MAX ? UINT32_MAX : (u32) b;
    }

    if(chunkBytes < 16u)
        chunkBytes = 16u;

    ChunkedList_setChunkBytesRaw(self, chunkBytes);

    atomic_store_explicit(ChunkedList_directoryMut(self), nullptr, memory_order_relaxed);
    atomic_store(ChunkedList_chunkCountMut(self), 0u);
    atomic_store(ChunkedList_committedMut(self), 0u);
    ChunkedList_setLock(self, SPIN_LOCK_INIT);

    return self;
}

static ChunkedListData *buildRadixLayout(u32 elementClass, ElementLayout layout, const i32 *radices, bytes count, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("ChunkedList: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return nullptr;
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return nullptr;

    bytes stride = ElementLayout_stride(layout);
    bytes cap = count > 3u ? count : 3u;
    u32 *shape = (u32*) MemoryArena_alloc(targetArena, TYPE_CHUNKED_LIST, cap * sizeof(u32));

    if(!shape)
        return nullptr;

    u32 levels = 2u;
    bool preset = count >= 1u && radices && radices[0] < 0;

    if(preset) {
        if(radices[0] == CHUNKED_LIST_THREE_LAYER_DEFAULT) {
            levels = 3u;
        } else {
            levels = 2u;
        }

        if(levels > cap) {
            (discard) MemoryArena_free(targetArena, shape);

            return nullptr;
        }

        shape[0] = VEX_CHUNKED_DIR_INIT;

        for(u32 d = 1u; d + 1u < levels; d++)
            shape[d] = VEX_CHUNKED_INTERNAL_RADIX_DEFAULT;

        shape[levels - 1u] = pageLeafRows(stride);

        for(bytes k = 1u; k < count; k++) {
            if(radices[k] > 0 && k < (bytes) levels)
                shape[k] = (u32) radices[k];
        }
    } else {
        levels = count < 2u ? 2u : (u32) count;

        if(levels > cap) {
            (discard) MemoryArena_free(targetArena, shape);

            return nullptr;
        }

        for(u32 d = 0u; d < levels; d++) {
            i32 v = (radices && d < (u32) count) ? radices[d] : 0;

            if(v > 0) {
                shape[d] = (u32) v;
            } else {
                shape[d] = d == 0u ? VEX_CHUNKED_DIR_INIT : 1u;
            }
        }
    }

    ChunkedListData *self = buildPagedLayout(elementClass, layout, shape, levels, 0u, targetArena);
    (discard) MemoryArena_free(targetArena, shape);

    return self;
}

;;CONSTRUCTOR
List ChunkedList_newLayout(ElementLayout layout, u32 chunkBytes, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("ChunkedList: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return List_zero();
    }

    u32 resolvedChunkBytes = chunkBytes == 0u ? VEX_CHUNKED_PAGE_BYTES : chunkBytes;

    if(resolvedChunkBytes < 16u)
        resolvedChunkBytes = 16u;

    u32 rows = pow2Rows(ElementLayout_stride(layout), resolvedChunkBytes);
    u32 radixIn[2] = { VEX_CHUNKED_DIR_INIT, rows };

    ChunkedListData *data = buildPagedLayout(ID_CHUNKED_LIST, layout, radixIn, 2u, resolvedChunkBytes, arena);
    if(!data)
        return List_zero();

    List out;
    out.id = TYPE_CHUNKED_LIST;
    out.pointer = clObj_base(data);
    return out;
}

;;CONSTRUCTOR
List ChunkedList_newRadix(ElementLayout layout, const i32 *radices, bytes count, MemoryArena *arena)
{
    ChunkedListData *data = buildRadixLayout(ID_CHUNKED_LIST, layout, radices, count, arena);
    if(!data)
        return List_zero();

    List out;
    out.id = TYPE_CHUNKED_LIST;
    out.pointer = clObj_base(data);
    return out;
}

/** The 2-level byte-budget form (the historical shape). */
;;CONSTRUCTOR
ChunkedList ChunkedList_3(u32 elementClass, u32 stride, u32 chunkBytes)
{
    if(stride == 0u)
        stride = (u32) Stride_get(elementClass);

    if(stride == 0u)
        stride = (u32) sizeof(any);

    if(chunkBytes < 16u)
        chunkBytes = 16u;

    u32 rows = pow2Rows((bytes) stride, chunkBytes);
    u32 radixIn[2] = { VEX_CHUNKED_DIR_INIT, rows };
    ElementLayout layout = ElementLayout_make((bytes) stride, 0, "ChunkedRow");

    ChunkedListData *data = buildPagedLayout(elementClass, layout, radixIn, 2u, chunkBytes, Re_arena());
    if(!data)
        return ChunkedList_zero();

    ChunkedList out;
    out.id = TYPE_CHUNKED_LIST;
    out.pointer = data;
    return out;
}

/** Recursive teardown: free a depth-`depth` object and everything under it. */
static fn freeSubtree(u8 *node, const ChunkedListData *self, MemoryArena *arena, u32 depth)
{
    if(!node)
        return;

    if(depth == ChunkedList_levels(self) - 1u) {
        (discard) MemoryArena_free(arena, node);

        return;
    }

    _Atomic(u8*) *children = (_Atomic(u8*) *) node;
    u32 radix = ChunkedList_radices(self)[depth];

    for(u32 i = 0u; i < radix; i++)
        freeSubtree(atomic_load_explicit(&children[i], memory_order_relaxed), self, arena, depth + 1u);

    (discard) MemoryArena_free(arena, node);
}

/** CONSTRUCTORS */

;;CONSTRUCTOR
ChunkedList ChunkedList_1(u32 elementClass)
{
    return ChunkedList_3(elementClass, (u32) Stride_get(elementClass), VEX_CHUNKED_BYTES_DEFAULT);
}

;;CONSTRUCTOR
ChunkedList ChunkedList_2(u32 elementClass, u32 chunkBytes)
{
    return ChunkedList_3(elementClass, (u32) Stride_get(elementClass), chunkBytes);
}

;;CONSTRUCTOR
ChunkedList ChunkedList_paged(u32 elementClass, u32 stride, const i32 *radices, bytes count)
{
    if(stride == 0u)
        stride = (u32) Stride_get(elementClass);

    if(stride == 0u)
        stride = (u32) sizeof(any);

    ElementLayout layout = ElementLayout_make((bytes) stride, 0, "ChunkedRow");

    ChunkedListData *data = buildRadixLayout(elementClass, layout, radices, count, Re_arena());
    if(!data)
        return ChunkedList_zero();

    ChunkedList out;
    out.id = TYPE_CHUNKED_LIST;
    out.pointer = data;
    return out;
}

bool ChunkedList_isChunkedList(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return chunkedListIsKind(x);
}

;;HOTCODE
any ChunkedList_get(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return chunkedListGetRaw(x, index);
}

any ChunkedList_emplace(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return chunkedListEmplaceRaw(x);
}

bool ChunkedList_addBytes(List self, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return chunkedListAddBytesRaw(x, src, elemBytes);
}

bool ChunkedList_setBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return chunkedListSetBytesRaw(x, index, src, elemBytes);
}

fn ChunkedList_toString(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toString(self, dest, cap, outTruncated);
}

fn ChunkedList_toStringStruct(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toStringStruct(self, dest, cap, outTruncated);
}

/** CORE FUNCTIONS */

;;DECONSTRUCT
fn ChunkedList_releaseBackingRaw(any ptr)
{
    ChunkedListData *self = (ChunkedListData*) ptr;
    if(!self || self == FREED)
        return;

    MemoryArena *arena = clList_arena(clObj_baseConst(self));
    ChunkDir *dir = directoryOf(self);

    if(dir) {
        _Atomic(u8*) *slots = ChunkDir_slotsMut(dir);
        u32 cap = ChunkDir_capacity(dir);

        for(u32 i = 0u; i < cap; i++)
            freeSubtree(atomic_load_explicit(&slots[i], memory_order_relaxed), self, arena, 1u);
    }

    while(dir) {
        ChunkDir *prev = ChunkDir_prev(dir);
        (discard) MemoryArena_free(arena, dir);
        dir = prev;
    }

    atomic_store_explicit(ChunkedList_directoryMut(self), nullptr, memory_order_relaxed);
    (discard) MemoryArena_free(arena, ChunkedList_radices(self));
    (discard) MemoryArena_free(arena, ChunkedList_shifts(self));
    (discard) MemoryArena_free(arena, ChunkedList_masks(self));
    ChunkedList_setRadices(self, nullptr);
    ChunkedList_setShifts(self, nullptr);
    ChunkedList_setMasks(self, nullptr);
}

static u8 *chunkedListAddSlotRaw(ChunkedListData *self) {
    if (!self) 
        return nullptr;

    if (!SpinLock_tryLockTimeout(ChunkedList_lockMut(self), VEX_CHUNKED_LOCK_NANOS)) 
        return nullptr;

    u8 *row = nullptr;

    u32 index = atomic_load(ChunkedList_committedMut(self));

    if (index != UINT32_MAX) {
        u32 needChunks = (index >> ChunkedList_rowShift(self)) + 1u;

        if (ensureChunksLocked(self, needChunks)) {
            row = rowAt(self, index);

            if (row) {
                CollectionData *c = (CollectionData*) self;

                memset(row, 0, ClColl_stride(c));

                atomic_store(ChunkedList_committedMut(self), index + 1u);

                ClColl_setActiveCount(c, index + 1u);
            }
        }
    }

    SpinLock_unlock(ChunkedList_lockMut(self));

    return row;
}

static bool chunkedListReserveRaw(ChunkedListData *self, u32 rows) {
    if (!self) 
        return false;

    u32 needChunks = (u32)(((u64)rows + ChunkedList_rowsPerChunk(self) - 1u) >> ChunkedList_rowShift(self));

    return ensureChunks(self, needChunks);
}

bool ChunkedList_packInto(ChunkedList selfHandle, u8 *dest, bytes destCap, u32 *outRows, bool *outTruncated) {
    if (outRows) 
        *outRows = 0u;

    if (outTruncated) 
        *outTruncated = false;

    ChunkedListData *self = selfHandle.pointer;
    if (!self || self == FREED || !dest) 
        return false;

    u32 rows = atomic_load(ChunkedList_committedPtr(self));

    const CollectionData *coll = ChunkedList_collection(self);

    bytes stride = ClColl_stride(coll);

    bytes fit = stride == 0 ? 0 : destCap / stride;

    bool truncated = (bytes)rows > fit;

    u32 copy = truncated ? (u32)fit : rows;

    u8 *out = dest;

    for (u32 i = 0; i < copy; i++) {
        u8 *row = rowAt(self, i);

        if (!row) {
            copy = i;

            truncated = true;

            break;
        }

        memcpy(out, row, stride);

        out += stride;
    }

    if (outRows) 
        *outRows = copy;

    if (outTruncated) 
        *outTruncated = truncated;

    return !truncated;
}

static u8 *chunkedListSlotRaw(const ChunkedListData *self, u32 index) {
    if (!self) 
        return nullptr;

    if (index >= atomic_load(ChunkedList_committedPtr(self))) 
        return nullptr;

    return rowAt(self, index);
}

static u8 *chunkedListGetChunkRaw(const ChunkedListData *self, u32 chunkIndex) {
    if (!self) 
        return nullptr;

    u32 rowShift = ChunkedList_rowShift(self);

    if (chunkIndex > (UINT32_MAX >> rowShift)) 
        return nullptr;

    return leafAtRow(self, chunkIndex << rowShift);
}

u8 *ChunkedList_getChunk(ChunkedList self, u32 chunkIndex) {
    ChunkedListData *x = self.pointer;
    if (!x || x == FREED)
        return nullptr;

    return chunkedListGetChunkRaw(x, chunkIndex);
}

static u8 *chunkedListNextChunkRaw(const ChunkedListData *self, const u8 *chunk) {
    if (!self || !chunk) 
        return nullptr;

    const _Atomic(any) *link = (const _Atomic(any) *) (chunk + leafLinkOffset(self));

    return (u8*) atomic_load_explicit(link, memory_order_acquire);
}

u8 *ChunkedList_nextChunk(ChunkedList self, const u8 *chunk) {
    ChunkedListData *x = self.pointer;
    if (!x || x == FREED)
        return nullptr;

    return chunkedListNextChunkRaw(x, chunk);
}

fn ChunkedList_forEachChunk(ChunkedList selfHandle, ChunkedListChunkFn fn, any userdata) {
    ChunkedListData *self = selfHandle.pointer;
    if (!self || self == FREED || !fn) 
        return;

    u8 *chunk = chunkedListGetChunkRaw(self, 0u);

    u32 index = 0u;

    while (chunk != nullptr) {
        fn(chunk, index, userdata);

        chunk = chunkedListNextChunkRaw(self, chunk);

        index++;
    }
}

/** SETTERS */

fn ChunkedList_setChunkBytes(ChunkedList selfHandle, u32 chunkBytes) {
    ChunkedListData *self = selfHandle.pointer;
    if (!self || self == FREED) 
        return;

    if (!SpinLock_tryLockTimeout(ChunkedList_lockMut(self), VEX_CHUNKED_LOCK_NANOS)) 
        return;

    if (atomic_load(ChunkedList_chunkCountMut(self)) == 0u) {
        if (chunkBytes < 16u) 
            chunkBytes = 16u;

        const CollectionData *coll = ChunkedList_collection(self);

        u32 rows = pow2Rows((bytes)ClColl_stride(coll), chunkBytes);

        ChunkedList_setChunkBytesRaw(self, chunkBytes);

        ChunkedList_radices(self)[ChunkedList_levels(self) - 1u] = rows;

        recomputeGeometry(self);
    }

    SpinLock_unlock(ChunkedList_lockMut(self));
}

/** GETTERS */

static u32 chunkedListSizeRaw(const ChunkedListData *self) {
    if (!self) 
        return 0u;

    return atomic_load(ChunkedList_committedPtr(self));
}

static u32 chunkedListCapacityRaw(const ChunkedListData *self) {
    if (!self) 
        return 0u;

    u64 cap = (u64)atomic_load(ChunkedList_chunkCountPtr(self)) * (u64)ChunkedList_rowsPerChunk(self);

    if (cap > (u64)UINT32_MAX) 
        return UINT32_MAX;

    return (u32)cap;
}

u8 *ChunkedList_addSlot(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return chunkedListAddSlotRaw(x);
}

bool ChunkedList_reserve(ChunkedList self, u32 rows)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return chunkedListReserveRaw(x, rows);
}

u8 *ChunkedList_slot(ChunkedList self, u32 index)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return chunkedListSlotRaw(x, index);
}

u32 ChunkedList_size(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return chunkedListSizeRaw(x);
}

u32 ChunkedList_length(ChunkedList self)
{
    return ChunkedList_size(self);
}

u32 ChunkedList_capacity(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return chunkedListCapacityRaw(x);
}

bool ChunkedList_isEmpty(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return true;

    return atomic_load(ChunkedList_committedPtr(x)) == 0u;
}

;;TEST
u64 ChunkedList_exhaustionCount(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return collection_exhaustionCount(ChunkedList_collection(x));
}

u32 ChunkedList_elementClassId(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    const CollectionData *coll = ChunkedList_collection(x);

    return ClColl_elementClass(coll);
}

u32 ChunkedList_stride(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    const CollectionData *coll = ChunkedList_collection(x);

    return ClColl_stride(coll);
}

u32 ChunkedList_getChunkCount(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return atomic_load(ChunkedList_chunkCountPtr(x));
}

u32 ChunkedList_getRowsPerChunk(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return ChunkedList_rowsPerChunk(x);
}

u32 ChunkedList_getChunkBytes(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return ChunkedList_chunkBytes(x);
}

u32 ChunkedList_getLevels(ChunkedList self)
{
    ChunkedListData *x = self.pointer;
    if(!x || x == FREED)
        return 0u;

    return ChunkedList_levels(x);
}
