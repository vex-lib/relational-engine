#include "vex.h"
#include "nio/mem.h"

#include <stdckdint.h>

#include "struct/collection.h"
#include "struct/exhaustion.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: Collection
 * ============================================================================
 * The Collection metadata class, ported from struct/Collection.java: a
 * 16-byte handle pointing to a typed element buffer header (type id, active
 * count, element class, stride, capacity, circular head index, and data
 * pointer). Provides stride-aware slot read/write (bounded and unsafe
 * variants) plus size/length/capacity/head/data introspection. Subclasses
 * embed CollectionData as their first member (base) and reuse its slot and
 * exhaustion machinery. Lives at R2 as a leaf container behavior.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: Collection (struct/collection.c)
 * ============================================================================
 * 16-byte generational handle { u64 id; CollectionData *pointer; } over
 * CollectionData metadata and slot buffer.
 *
 * --FIELDS-------------------------------
 * public   u64  typeId              mirror of the block-header type (for debug)
 * public   u32  activeCount         number of live elements
 * public   u32  elementClass        class of elements (Map: key class)
 * public   u32  stride              Bytes per element (Map: val class)
 * public   u32  capacity            element capacity (or slot capacity)
 * public   u32  head                circular head index (Deque/Queue); else 0
 * public   u8  *data                borrows element / slot buffer
 * public   u64  exhaustionCount     refusals since construction/reset
 * public   bool exhaustionReported  the epoch's one diagnostic was emitted
 *
 * --FUNCTIONS----------------------------
 * public   Collection_type(...)              block-header type id
 * public   Collection_size(...)              active element count
 * public   Collection_length(...)            alias for size
 * public   Collection_isEmpty(...)           true when size == 0
 * public   Collection_elementClassId(...)    element class id
 * public   Collection_keyClassId(...)        alias for elementClassId
 * public   Collection_stride(...)            element byte stride
 * public   Collection_valClassId(...)        alias for stride
 * public   Collection_capacity(...)          slot capacity
 * public   Collection_head(...)              circular head index
 * public   Collection_dataBuffer(...)        backing data pointer
 * public   Collection_reportExhaustion(...)  count refusal and THROW once
 * public   Collection_exhaustionCount(...)   refused-grow count
 * public   Collection_resetExhaustion(...)   arm fresh exhaustion epoch
 * public   Collection_readSlot(...)          bounded slot read
 * public   Collection_writeSlot(...)         bounded slot write
 * public   Collection_readSlotUnsafe(...)    unchecked slot read
 * public   Collection_writeSlotUnsafe(...)   unchecked slot write
 * private  collection_reportExhaustion(...)  internal CollectionData* refusal
 * private  collection_exhaustionCount(...)   internal CollectionData* count
 * private  collection_resetExhaustion(...)   internal CollectionData* reset
 * ============================================================================
 */

;;GETTER
static inline u32 collection_strideField(const CollectionData *c)
{
    return (*c).stride;
}

;;GETTER
static inline u32 collection_capacityField(const CollectionData *c)
{
    return (*c).capacity;
}

;;GETTER
static inline u64 *collection_exhaustionCountMut(CollectionData *c)
{
    return &(*c).exhaustionCount;
}

;;GETTER
static inline bool *collection_exhaustionReportedMut(CollectionData *c)
{
    return &(*c).exhaustionReported;
}

;;GETTER
static inline u8 *collection_data(const CollectionData *c)
{
    return (*c).data;
}

static u64 readSlotAt(const u8 *data, bytes stride)
{
    switch (stride) {
        case 1:  return (u64) (*(const u8*) data);
        case 2:  return (u64) (*(const u16*) data);
        case 4:  return (u64) (*(const u32*) data);
        default: return *(const u64*) data;
    }
}

static fn writeSlotAt(u8 *data, bytes stride, u64 value)
{
    switch (stride) {
        case 1:
            *(u8*) data = (u8) value;
            break;
        case 2:
            *(u16*) data = (u16) value;
            break;
        case 4:
            *(u32*) data = (u32) value;
            break;
        default:
            *(u64*) data = value;
            break;
    }
}

u64 Collection_type(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return Memory_type(x);
}

;;GETTER
u32 Collection_size(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return (*x).activeCount;
}

u32 Collection_length(Collection c)
{
    return Collection_size(c);
}

bool Collection_isEmpty(Collection c)
{
    return Collection_size(c) == 0;
}

;;GETTER
u32 Collection_elementClassId(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return (*x).elementClass;
}

u32 Collection_keyClassId(Collection c)
{
    return Collection_elementClassId(c);
}

;;GETTER
u32 Collection_stride(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return (*x).stride;
}

u32 Collection_valClassId(Collection c)
{
    return Collection_stride(c);
}

;;GETTER
u32 Collection_capacity(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return (*x).capacity;
}

;;VALIDATOR
bool collection_reportExhaustion(CollectionData *c, bytes requestedBytes)
{
    if (!c || c == FREED) {
        THROW("collection: grow refused on a null collection (%zu bytes)", requestedBytes);

        return false;
    }

    return Struct_reportExhaustion(collection_exhaustionCountMut(c),
                                   collection_exhaustionReportedMut(c),
                                   "collection", requestedBytes,
                                   (bytes) collection_capacityField(c) * collection_strideField(c));
}

;;VALIDATOR
bool Collection_reportExhaustion(Collection c, bytes requestedBytes)
{
    return collection_reportExhaustion(c.pointer, requestedBytes);
}

;;GETTER
u64 collection_exhaustionCount(const CollectionData *c)
{
    if (!c || c == FREED)
        return 0;

    return (*c).exhaustionCount;
}

;;TEST
u64 Collection_exhaustionCount(Collection c)
{
    return collection_exhaustionCount(c.pointer);
}

;;TEST
fn collection_resetExhaustion(CollectionData *c)
{
    if (!c || c == FREED)
        return;

    Struct_resetExhaustion(collection_exhaustionCountMut(c), collection_exhaustionReportedMut(c));
}

;;TEST
fn Collection_resetExhaustion(Collection c)
{
    collection_resetExhaustion(c.pointer);
}

;;GETTER
u32 Collection_head(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    return (*x).head;
}

;;GETTER
u8 *Collection_dataBuffer(Collection c)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return nullptr;

    return (*x).data;
}

u64 Collection_readSlot(Collection c, bytes index)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    u32 cap = collection_capacityField(x);
    if (index >= cap) {
        THROW("collection readSlot: index %zu out of capacity (%u)",
              index, cap);
        return 0;
    }

    bytes offset = 0;
    u32 stride = collection_strideField(x);

    if (ckd_mul(&offset, index, (bytes) stride)) {
        THROW("collection readSlot: index %zu * stride %u overflows", index, stride);

        return 0;
    }

    return readSlotAt(collection_data(x) + offset, stride);
}

fn Collection_writeSlot(Collection c, bytes index, u64 value)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return;

    u32 cap = collection_capacityField(x);
    if (index >= cap) {
        THROW("collection writeSlot: index %zu out of capacity (%u)",
              index, cap);
        return;
    }

    bytes offset = 0;
    u32 stride = collection_strideField(x);

    if (ckd_mul(&offset, index, (bytes) stride)) {
        THROW("collection writeSlot: index %zu * stride %u overflows", index, stride);

        return;
    }

    writeSlotAt(collection_data(x) + offset, stride, value);
}

u64 Collection_readSlotUnsafe(Collection c, bytes index)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return 0;

    u32 stride = collection_strideField(x);
    return readSlotAt(collection_data(x) + index * stride, stride);
}

fn Collection_writeSlotUnsafe(Collection c, bytes index, u64 value)
{
    CollectionData *x = c.pointer;
    if (!x || x == FREED)
        return;

    u32 stride = collection_strideField(x);
    writeSlotAt(collection_data(x) + index * stride, stride, value);
}
