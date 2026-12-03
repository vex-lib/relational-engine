#ifndef STRUCT_COLLECTION_H
#define STRUCT_COLLECTION_H

#include "vex.h"

/**
 * struct/collection.h, the Collection metadata class, ported from
 * struct/Collection.java.
 *
 * Every collection (List, Array, Stack, Deque, Queue, Map, Set, Graph) embeds
 * CollectionData as its first member (base), so a handle to any of them can be
 * viewed as a Collection handle via Collection_of(obj). The type itself lives
 * in the block header (Memory_type), so Collection_type() walks back to it,
 * one subtract, nothing more.
 */

/**
 * u64 typeId               - mirror of the block-header type (for debug)
 * u32 activeCount          - number of live elements
 * u32 elementClass         - class of elements (Map: key class)
 * u32 stride               - Bytes per element (Map: val class)
 * u32 capacity             - element capacity (or slot capacity)
 * u32 head                 - circular head index (Deque/Queue); else 0
 * u8 *data                 - element / slot buffer
 * u64 exhaustionCount      - refusals since construction/reset
 * bool exhaustionReported  - the epoch's one diagnostic was emitted
 */
;;CLASSNAME("Collection")
CLASS(Collection) {
    u64 typeId;
    u32 activeCount;
    u32 elementClass;
    u32 stride;
    u32 capacity;
    u32 head;
    u8 *data;
    u64 exhaustionCount;
    bool exhaustionReported;
};

static inline Collection Collection_zero()
{
    Collection c;
    c.id = 0;
    c.pointer = nullptr;
    return c;
}

static inline Collection Collection_fromRaw(u64 id, any ptr)
{
    Collection c;
    c.id = id;
    c.pointer = (CollectionData*) ptr;
    return c;
}

#define Collection_of(obj) Collection_fromRaw((obj).id, (obj).pointer)

u64 Collection_type(Collection c);
u32 Collection_size(Collection c);
u32 Collection_length(Collection c);
bool Collection_isEmpty(Collection c);
u32 Collection_elementClassId(Collection c);
u32 Collection_keyClassId(Collection c);
u32 Collection_stride(Collection c);
u32 Collection_valClassId(Collection c);
u32 Collection_capacity(Collection c);
u32 Collection_head(Collection c);
u8 *Collection_dataBuffer(Collection c);

/**
 * --- Exhaustion observability (the Exhaustion Loudness Law) ---
 * Called by a container when its buffer could not grow: counts the refusal and
 * emits the epoch's single THROW naming the requested bytes. Always returns
 * false so a caller can `return collection_reportExhaustion(...)`. A collection
 * constructed (or reset) starts a fresh epoch.
 */
;;VALIDATOR
bool Collection_reportExhaustion(Collection c, bytes requestedBytes);
/** The number of refused grows since the collection was constructed or reset. */
;;TEST
u64 Collection_exhaustionCount(Collection c);
/** Start a fresh exhaustion epoch (count zeroed, diagnostic armed again). */
;;TEST
fn Collection_resetExhaustion(Collection c);

;;VALIDATOR
bool collection_reportExhaustion(CollectionData *c, bytes requestedBytes);
;;TEST
u64 collection_exhaustionCount(const CollectionData *c);
;;TEST
fn collection_resetExhaustion(CollectionData *c);

/**
 * Generic slot read/write for the scalar/pointer collections. Reads the slot at
 * index with the collection's stride, widening small ints (legacy readSlot).
 */
u64 Collection_readSlot(Collection c, bytes index);
fn Collection_writeSlot(Collection c, bytes index, u64 value);

/** Slot read/write without bounds checks (legacy unsafeGet/setUnsafe). */
u64 Collection_readSlotUnsafe(Collection c, bytes index);
fn Collection_writeSlotUnsafe(Collection c, bytes index, u64 value);

#endif
