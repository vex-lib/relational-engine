#include "vex.h"
#include <stdckdint.h>

#include "atomic/atomic.h"
#include "nio/mem.h"
#include "struct/array_list.h"
#include "struct/exhaustion.h"
#include "struct/hash_set.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: HashSet
 * ============================================================================
 * Array-backed open-addressing HashSet implementing the polymorphic Set
 * interface (default Set backing). Every slot stores [hash:8][state:1][pad]
 * [elem:stride] aligned to max(8, elemAlign) inside one flat 32-byte-aligned
 * MemoryArena buffer. Rehashes cleanly past 0.75 combined load factor so
 * deleted tombstones never wedge probe loops.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: HashSet (struct/hash_set.c)
 * ============================================================================
 * Flat open-addressing array HashSet over arbitrary inline element types.
 *
 * --CONSTANTS----------------------------
 * public   const u32 HASH_SET_DEFAULT_CAPACITY  default initial capacity (16)
 * private  const u8  HS_STATE_EMPTY             empty slot marker (0)
 * private  const u8  HS_STATE_OCCUPIED          live entry marker (1)
 * private  const u8  HS_STATE_DELETED           tombstone marker (2)
 *
 * --FIELDS-------------------------------
 * public   Set   base                           embedded polymorphic Set, 1:1
 * private  bytes elemOffset                     aligned element offset in slot
 * private  bytes slotStride                     aligned byte width of one slot
 * private  u32   tombstones                     live tombstone count
 *
 * --CONSTRUCTORS-------------------------
 * public   HashSet_newLayout(...)               constructs array-backed HashSet
 *
 * --FUNCTIONS----------------------------
 * public   HashSet_isHashSet(...)               checks SET_KIND_HASH
 * public   HashSet_addBytes(...)                inserts unique element
 * public   HashSet_containsBytes(...)           membership predicate
 * public   HashSet_getBytes(...)                linear-probing lookup
 * public   HashSet_removeBytes(...)             tombstone removal
 * public   HashSet_clear(...)                   zeros all slots
 * public   HashSet_reserve(...)                 grows table for minCapacity
 * public   HashSet_toList(...)                  exports elements as ArrayList
 * public   HashSet_forEach(...)                 visits occupied slots
 * public   HashSet_free(...)                    releases buffer and handle
 * private  hashSetOps(...)                      lazy thread-safe vtable singleton
 * private  hashSetRehash(...)                   allocates and re-indexes slots
 * private  pow2Capacity(...)                    power-of-two capacity rounding
 *
 * --GETTERS------------------------------
 * private  Hs_elemOffset / Hs_slotStride / Hs_tombstones
 * private  HsColl_activeCount / HsColl_capacity / HsColl_data
 *
 * --SETTERS------------------------------
 * private  Hs_setElemOffset / Hs_setSlotStride / Hs_setTombstones
 * private  HsColl_setActiveCount / HsColl_setCapacity / HsColl_setData
 * ============================================================================
 */

;;GETTER
static inline const SetOps *hsSet_ops(const SetData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *hsSet_arena(const SetData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout hsSet_layout(const SetData *x)
{
    return (*x).layout;
}

;;GETTER
static inline SetKind hsOps_kind(const SetOps *ops)
{
    return (*ops).kind;
}

;;GETTER
static inline SetData *hsObj_base(HashSetData *obj)
{
    return &(*obj).base;
}


static const u8 HS_STATE_EMPTY = 0u;
static const u8 HS_STATE_OCCUPIED = 1u;
static const u8 HS_STATE_DELETED = 2u;

static SetOps s_hashSetOps;
static SpinLock s_hashSetOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_hashSetOpsReady = false;

;;GETTER
static inline bytes Hs_elemOffset(const HashSetData *hs)
{
    return (*hs).elemOffset;
}

;;GETTER
static inline bytes Hs_slotStride(const HashSetData *hs)
{
    return (*hs).slotStride;
}

;;GETTER
static inline u32 Hs_tombstones(const HashSetData *hs)
{
    return (*hs).tombstones;
}

;;SETTER
static inline fn Hs_setElemOffset(HashSetData *hs, bytes offset)
{
    (*hs).elemOffset = offset;
}

;;SETTER
static inline fn Hs_setSlotStride(HashSetData *hs, bytes stride)
{
    (*hs).slotStride = stride;
}

;;SETTER
static inline fn Hs_setTombstones(HashSetData *hs, u32 tombstones)
{
    (*hs).tombstones = tombstones;
}

;;GETTER
static inline u32 HsColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;GETTER
static inline u32 HsColl_capacity(const CollectionData *c)
{
    return (*c).capacity;
}

;;GETTER
static inline u8 *HsColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn HsColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn HsColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn HsColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

static bytes pow2Capacity(bytes requested)
{
    bytes cap = 4u;

    while(cap < requested) {
        if(cap > ((bytes) UINT32_MAX >> 1u))
            return 0;

        cap <<= 1u;
    }

    return cap;
}

static inline u8 *hsSlotAt(u8 *data, bytes slotStride, bytes index)
{
    return data + (index * slotStride);
}

static inline u64 hsSlotHash(const u8 *slot)
{
    u64 hash = 0;
    memcpy(&hash, slot, sizeof(u64));

    return hash;
}

static inline fn hsSlotWriteHash(u8 *slot, u64 hash)
{
    memcpy(slot, &hash, sizeof(u64));
}

static inline u8 hsSlotState(const u8 *slot)
{
    return slot[sizeof(u64)];
}

static inline fn hsSlotWriteState(u8 *slot, u8 state)
{
    slot[sizeof(u64)] = state;
}

static inline u8 *hsSlotElem(u8 *slot, bytes elemOffset)
{
    return slot + elemOffset;
}

static bool hashSetRehash(HashSetData *hs, bytes requestedCap)
{
    SetData *self = (SetData*) hs;
    CollectionData *c = (CollectionData*) hs;
    bytes newCap = pow2Capacity(requestedCap);

    if(newCap == 0 || newCap > (bytes) UINT32_MAX) {
        return collection_reportExhaustion(c, 0);
    }

    bytes slotStride = Hs_slotStride(hs);
    bytes allocBytes = 0;

    if(ckd_mul(&allocBytes, newCap, slotStride))
        return collection_reportExhaustion(c, 0);

    MemoryArena *arena = hsSet_arena(self);
    u8 *newBuf = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, arena, allocBytes);

    if(!newBuf)
        return collection_reportExhaustion(c, allocBytes);

    memset(newBuf, 0, allocBytes);

    u8 *oldBuf = HsColl_data(c);
    u32 oldCap = HsColl_capacity(c);
    bytes elemOffset = Hs_elemOffset(hs);
    bytes stride = ElementLayout_stride(hsSet_layout(self));
    bytes mask = newCap - 1u;

    for(u32 i = 0; i < oldCap; i++) {
        u8 *oldSlot = hsSlotAt(oldBuf, slotStride, i);

        if(hsSlotState(oldSlot) != HS_STATE_OCCUPIED)
            continue;

        u64 hash = hsSlotHash(oldSlot);
        bytes idx = (bytes) hash & mask;

        for(bytes step = 0; step < newCap; step++) {
            u8 *dst = hsSlotAt(newBuf, slotStride, idx);

            if(hsSlotState(dst) == HS_STATE_EMPTY) {
                hsSlotWriteHash(dst, hash);
                hsSlotWriteState(dst, HS_STATE_OCCUPIED);
                memcpy(hsSlotElem(dst, elemOffset),
                       hsSlotElem(oldSlot, elemOffset), stride);
                break;
            }

            idx = (idx + 1u) & mask;
        }
    }

    if(oldBuf)
        MemoryArena_free(arena, oldBuf);

    HsColl_setData(c, newBuf);
    HsColl_setCapacity(c, (u32) newCap);
    Hs_setTombstones(hs, 0);

    return true;
}

static bytes hashSetCount(const SetData *self)
{
    if(!self)
        return 0;

    return (bytes) HsColl_activeCount((const CollectionData*) self);
}

static bytes hashSetCapacity(const SetData *self)
{
    if(!self)
        return 0;

    return (bytes) HsColl_capacity((const CollectionData*) self);
}

static bool hashSetIsKind(const SetData *self)
{
    if(!self)
        return false;

    const SetOps *ops = hsSet_ops(self);

    if(!ops)
        return false;

    return hsOps_kind(ops) == SET_KIND_HASH;
}

static bool hashSetAddBytesRaw(SetData *self, const_any elem, bytes elemBytes);
static any hashSetGetBytesRaw(const SetData *self, const_any elem, bytes elemBytes);
static bool hashSetContainsBytesRaw(const SetData *self, const_any elem, bytes elemBytes);
static bool hashSetRemoveBytesRaw(SetData *self, const_any elem, bytes elemBytes);
static fn hashSetClearRaw(SetData *self);
static bool hashSetReserveRaw(SetData *self, bytes minCapacity);
static List hashSetToListRaw(const SetData *self);
static fn hashSetForEachRaw(SetData *self, SetVisitFn visit, any userdata);
static fn hashSetReleaseBackingRaw(SetData *self);

static const SetOps *hashSetOps()
{
    if(atomic_load_explicit(&s_hashSetOpsReady, memory_order_acquire))
        return &s_hashSetOps;

    SpinLock_lock(&s_hashSetOpsLock);

    if(!atomic_load_explicit(&s_hashSetOpsReady, memory_order_relaxed)) {
        SetOps_setKind(&s_hashSetOps, SET_KIND_HASH);
        SetOps_setKindName(&s_hashSetOps, "HashSet");
        SetOps_setAddBytes(&s_hashSetOps, hashSetAddBytesRaw);
        SetOps_setContainsBytes(&s_hashSetOps, hashSetContainsBytesRaw);
        SetOps_setGetBytes(&s_hashSetOps, hashSetGetBytesRaw);
        SetOps_setRemoveBytes(&s_hashSetOps, hashSetRemoveBytesRaw);
        SetOps_setClear(&s_hashSetOps, hashSetClearRaw);
        SetOps_setReserve(&s_hashSetOps, hashSetReserveRaw);
        SetOps_setToList(&s_hashSetOps, hashSetToListRaw);
        SetOps_setForEach(&s_hashSetOps, hashSetForEachRaw);
        SetOps_setCount(&s_hashSetOps, hashSetCount);
        SetOps_setCapacity(&s_hashSetOps, hashSetCapacity);
        SetOps_setDestroy(&s_hashSetOps, hashSetReleaseBackingRaw);
        atomic_store_explicit(&s_hashSetOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_hashSetOpsLock);

    return &s_hashSetOps;
}

;;CONSTRUCTOR
Set HashSet_newLayout(ElementLayout layout, bytes initialCapacity, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("HashSet: invalid layout for '%s'", ElementLayout_typeName(layout));

        return Set_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Set_zero();

    bytes req = initialCapacity < 4u ? 4u : initialCapacity;
    bytes cap = pow2Capacity(req);

    if(cap == 0 || cap > (bytes) UINT32_MAX) {
        THROW("HashSet: initial capacity %zu overflows u32", initialCapacity);

        return Set_zero();
    }

    bytes elemAlign = ElementLayout_alignment(layout);
    bytes slotAlign = elemAlign > sizeof(u64) ? elemAlign : sizeof(u64);
    bytes headerBytes = sizeof(u64) + 1u;
    bytes elemOffset = ElementLayout_alignUp(headerBytes, elemAlign);
    bytes rawStride = elemOffset + ElementLayout_stride(layout);
    bytes slotStride = ElementLayout_alignUp(rawStride, slotAlign);

    bytes allocBytes = 0;

    if(ckd_mul(&allocBytes, cap, slotStride)) {
        THROW("HashSet: initial allocation overflow");

        return Set_zero();
    }

    HashSetData *hs = (HashSetData*) Memory_alloc(TYPE_HASH_SET, targetArena, sizeof(HashSetData));

    if(!hs)
        return Set_zero();

    SetData *base = hsObj_base(hs);

    if(!Set_initBase(base, TYPE_HASH_SET, hashSetOps(), layout, targetArena)) {
        MemoryArena_free(targetArena, hs);

        return Set_zero();
    }

    u8 *buf = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, targetArena, allocBytes);

    if(!buf) {
        MemoryArena_free(targetArena, hs);

        return Set_zero();
    }

    memset(buf, 0, allocBytes);

    CollectionData *c = (CollectionData*) hs;
    HsColl_setData(c, buf);
    HsColl_setCapacity(c, (u32) cap);
    Hs_setElemOffset(hs, elemOffset);
    Hs_setSlotStride(hs, slotStride);
    Hs_setTombstones(hs, 0);

    Set out;
    out.id = TYPE_HASH_SET;
    out.pointer = base;

    return out;
}

bool HashSet_isHashSet(Set selfHandle)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashSetIsKind(self);
}

static bool hashSetAddBytesRaw(SetData *self, const_any elem, bytes elemBytes)
{
    if(!hashSetIsKind(self) || !elem || elemBytes != ElementLayout_stride(hsSet_layout(self)))
        return false;

    HashSetData *hs = (HashSetData*) self;
    CollectionData *c = (CollectionData*) self;
    ElementLayout layout = hsSet_layout(self);
    u32 cap = HsColl_capacity(c);
    u32 active = HsColl_activeCount(c);
    u32 tombs = Hs_tombstones(hs);

    if(cap == 0 || ((bytes) active + (bytes) tombs + 1u) * 4u >= (bytes) cap * 3u) {
        bytes nextCap = cap == 0 ? 4u : ((bytes) active * 2u >= (bytes) cap ? (bytes) cap * 2u : (bytes) cap);

        if(!hashSetRehash(hs, nextCap))
            return false;

        cap = HsColl_capacity(c);
    }

    u8 *buf = HsColl_data(c);
    bytes slotStride = Hs_slotStride(hs);
    bytes elemOffset = Hs_elemOffset(hs);
    u64 hash = ElementLayout_hash(layout, elem);
    bytes mask = (bytes) cap - 1u;
    bytes idx = (bytes) hash & mask;
    bytes firstTomb = (bytes) cap;

    for(u32 step = 0; step < cap; step++) {
        u8 *slot = hsSlotAt(buf, slotStride, idx);
        u8 state = hsSlotState(slot);

        if(state == HS_STATE_EMPTY) {
            bytes targetIdx = firstTomb < (bytes) cap ? firstTomb : idx;
            u8 *target = hsSlotAt(buf, slotStride, targetIdx);

            if(hsSlotState(target) == HS_STATE_DELETED && Hs_tombstones(hs) > 0)
                Hs_setTombstones(hs, Hs_tombstones(hs) - 1u);

            hsSlotWriteHash(target, hash);
            hsSlotWriteState(target, HS_STATE_OCCUPIED);
            memcpy(hsSlotElem(target, elemOffset), elem, elemBytes);
            HsColl_setActiveCount(c, active + 1u);

            return true;
        }

        if(state == HS_STATE_DELETED) {
            if(firstTomb == (bytes) cap)
                firstTomb = idx;
        } else if(hsSlotHash(slot) == hash
                  && ElementLayout_bytesEqual(layout, hsSlotElem(slot, elemOffset), elem)) {
            return false;
        }

        idx = (idx + 1u) & mask;
    }

    if(firstTomb < (bytes) cap) {
        u8 *target = hsSlotAt(buf, slotStride, firstTomb);

        if(Hs_tombstones(hs) > 0)
            Hs_setTombstones(hs, Hs_tombstones(hs) - 1u);

        hsSlotWriteHash(target, hash);
        hsSlotWriteState(target, HS_STATE_OCCUPIED);
        memcpy(hsSlotElem(target, elemOffset), elem, elemBytes);
        HsColl_setActiveCount(c, active + 1u);

        return true;
    }

    return false;
}

;;HOTCODE
static any hashSetGetBytesRaw(const SetData *self, const_any elem, bytes elemBytes)
{
    if(!hashSetIsKind(self) || !elem || elemBytes != ElementLayout_stride(hsSet_layout(self)))
        return nullptr;

    const HashSetData *hs = (const HashSetData*) self;
    const CollectionData *c = (const CollectionData*) self;
    u32 cap = HsColl_capacity(c);
    u8 *buf = HsColl_data(c);

    if(cap == 0 || !buf || HsColl_activeCount(c) == 0)
        return nullptr;

    ElementLayout layout = hsSet_layout(self);
    bytes slotStride = Hs_slotStride(hs);
    bytes elemOffset = Hs_elemOffset(hs);
    u64 hash = ElementLayout_hash(layout, elem);
    bytes mask = (bytes) cap - 1u;
    bytes idx = (bytes) hash & mask;

    for(u32 step = 0; step < cap; step++) {
        u8 *slot = hsSlotAt(buf, slotStride, idx);
        u8 state = hsSlotState(slot);

        if(state == HS_STATE_EMPTY)
            return nullptr;

        if(state == HS_STATE_OCCUPIED
           && hsSlotHash(slot) == hash
           && ElementLayout_bytesEqual(layout, hsSlotElem(slot, elemOffset), elem)) {
            return hsSlotElem(slot, elemOffset);
        }

        idx = (idx + 1u) & mask;
    }

    return nullptr;
}

;;HOTCODE
static bool hashSetContainsBytesRaw(const SetData *self, const_any elem, bytes elemBytes)
{
    return hashSetGetBytesRaw(self, elem, elemBytes) != nullptr;
}

static bool hashSetRemoveBytesRaw(SetData *self, const_any elem, bytes elemBytes)
{
    if(!hashSetIsKind(self) || !elem || elemBytes != ElementLayout_stride(hsSet_layout(self)))
        return false;

    HashSetData *hs = (HashSetData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 cap = HsColl_capacity(c);
    u8 *buf = HsColl_data(c);

    if(cap == 0 || !buf || HsColl_activeCount(c) == 0)
        return false;

    ElementLayout layout = hsSet_layout(self);
    bytes slotStride = Hs_slotStride(hs);
    bytes elemOffset = Hs_elemOffset(hs);
    u64 hash = ElementLayout_hash(layout, elem);
    bytes mask = (bytes) cap - 1u;
    bytes idx = (bytes) hash & mask;

    for(u32 step = 0; step < cap; step++) {
        u8 *slot = hsSlotAt(buf, slotStride, idx);
        u8 state = hsSlotState(slot);

        if(state == HS_STATE_EMPTY)
            return false;

        if(state == HS_STATE_OCCUPIED
           && hsSlotHash(slot) == hash
           && ElementLayout_bytesEqual(layout, hsSlotElem(slot, elemOffset), elem)) {
            hsSlotWriteState(slot, HS_STATE_DELETED);
            HsColl_setActiveCount(c, HsColl_activeCount(c) - 1u);
            Hs_setTombstones(hs, Hs_tombstones(hs) + 1u);

            return true;
        }

        idx = (idx + 1u) & mask;
    }

    return false;
}

static fn hashSetClearRaw(SetData *self)
{
    if(!hashSetIsKind(self))
        return;

    HashSetData *hs = (HashSetData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 cap = HsColl_capacity(c);
    u8 *buf = HsColl_data(c);

    if(buf && cap > 0)
        memset(buf, 0, (bytes) cap * Hs_slotStride(hs));

    HsColl_setActiveCount(c, 0);
    Hs_setTombstones(hs, 0);
}

static bool hashSetReserveRaw(SetData *self, bytes minCapacity)
{
    if(!hashSetIsKind(self))
        return false;

    HashSetData *hs = (HashSetData*) self;
    CollectionData *c = (CollectionData*) self;
    bytes neededSlots = 0;

    if(ckd_mul(&neededSlots, minCapacity, (bytes) 4u))
        return collection_reportExhaustion(c, 0);

    neededSlots = (neededSlots + 2u) / 3u;

    if(neededSlots <= (bytes) HsColl_capacity(c))
        return true;

    return hashSetRehash(hs, neededSlots);
}

static List hashSetToListRaw(const SetData *self)
{
    if(!hashSetIsKind(self))
        return List_zero();

    const HashSetData *hs = (const HashSetData*) self;
    const CollectionData *c = (const CollectionData*) self;
    u32 active = HsColl_activeCount(c);
    ElementLayout layout = hsSet_layout(self);
    List out = ArrayList_newLayout(layout, active < 4u ? 4u : active, hsSet_arena(self));

    if(!out.pointer)
        return List_zero();

    u32 cap = HsColl_capacity(c);
    u8 *buf = HsColl_data(c);
    bytes slotStride = Hs_slotStride(hs);
    bytes elemOffset = Hs_elemOffset(hs);
    bytes stride = ElementLayout_stride(hsSet_layout(self));

    for(u32 i = 0; i < cap; i++) {
        u8 *slot = hsSlotAt(buf, slotStride, i);

        if(hsSlotState(slot) != HS_STATE_OCCUPIED)
            continue;

        if(!List_addBytes(out, hsSlotElem(slot, elemOffset), stride)) {
            List_free(out);

            return List_zero();
        }
    }

    return out;
}

static fn hashSetForEachRaw(SetData *self, SetVisitFn visit, any userdata)
{
    if(!hashSetIsKind(self) || !visit)
        return;

    HashSetData *hs = (HashSetData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 cap = HsColl_capacity(c);
    u8 *buf = HsColl_data(c);
    bytes slotStride = Hs_slotStride(hs);
    bytes elemOffset = Hs_elemOffset(hs);
    bytes ordinal = 0;

    for(u32 i = 0; i < cap; i++) {
        u8 *slot = hsSlotAt(buf, slotStride, i);

        if(hsSlotState(slot) != HS_STATE_OCCUPIED)
            continue;

        visit(hsSlotElem(slot, elemOffset), ordinal, userdata);
        ordinal++;
    }
}

static fn hashSetReleaseBackingRaw(SetData *self)
{
    if(!hashSetIsKind(self))
        return;

    MemoryArena *arena = hsSet_arena(self);
    CollectionData *c = (CollectionData*) self;
    u8 *buf = HsColl_data(c);

    if(buf) {
        MemoryArena_free(arena, buf);
        HsColl_setData(c, nullptr);
    }
}

bool HashSet_addBytes(Set selfHandle, const_any elem, bytes elemBytes)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashSetAddBytesRaw(self, elem, elemBytes);
}

;;HOTCODE
any HashSet_getBytes(Set selfHandle, const_any elem, bytes elemBytes)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return hashSetGetBytesRaw(self, elem, elemBytes);
}

;;HOTCODE
bool HashSet_containsBytes(Set selfHandle, const_any elem, bytes elemBytes)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashSetContainsBytesRaw(self, elem, elemBytes);
}

bool HashSet_removeBytes(Set selfHandle, const_any elem, bytes elemBytes)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashSetRemoveBytesRaw(self, elem, elemBytes);
}

fn HashSet_clear(Set selfHandle)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    hashSetClearRaw(self);
}

bool HashSet_reserve(Set selfHandle, bytes minCapacity)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashSetReserveRaw(self, minCapacity);
}

List HashSet_toList(Set selfHandle)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return List_zero();

    return hashSetToListRaw(self);
}

fn HashSet_forEach(Set selfHandle, SetVisitFn visit, any userdata)
{
    SetData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    hashSetForEachRaw(self, visit, userdata);
}
