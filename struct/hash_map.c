#include "vex.h"
#include <stdckdint.h>

#include "atomic/atomic.h"
#include "nio/mem.h"
#include "struct/array_list.h"
#include "struct/exhaustion.h"
#include "struct/hash_map.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: HashMap
 * ============================================================================
 * Array-backed open-addressing HashMap implementing the polymorphic Map
 * interface (default Map backing). Every slot holds [hash:8][state:1][pad]
 * [key:keyStride][pad][val:valStride] aligned to max(8, keyAlign, valAlign)
 * inside one flat 32-byte-aligned MemoryArena buffer. Rehashes cleanly past
 * 0.75 combined (active + tombstone) load factor so deleted tombstones never
 * wedge probe loops.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: HashMap (struct/hash_map.c)
 * ============================================================================
 * Flat open-addressing array HashMap over arbitrary inline K and V types.
 *
 * --CONSTANTS----------------------------
 * public   const u32 HASH_MAP_DEFAULT_CAPACITY  default initial capacity (16)
 * private  const u8  HM_STATE_EMPTY             empty slot marker (0)
 * private  const u8  HM_STATE_OCCUPIED          live entry marker (1)
 * private  const u8  HM_STATE_DELETED           tombstone marker (2)
 *
 * --FIELDS-------------------------------
 * public   Map   base                      embedded polymorphic Map, 1:1
 * private  bytes keyOffset                 aligned key offset inside slot
 * private  bytes valOffset                 aligned value offset inside slot
 * private  bytes slotStride                aligned byte width of one slot
 * private  u32   tombstones                live tombstone slot count
 *
 * --CONSTRUCTORS-------------------------
 * public   HashMap_newLayout(...)          constructs array-backed HashMap
 *
 * --FUNCTIONS----------------------------
 * public   HashMap_isHashMap(...)          checks MAP_KIND_HASH
 * public   HashMap_putBytes(...)           insert or update entry
 * public   HashMap_emplaceBytes(...)       insert zeroed value if absent
 * public   HashMap_getBytes(...)           linear-probing lookup
 * public   HashMap_containsKeyBytes(...)   presence predicate
 * public   HashMap_removeBytes(...)        tombstone removal
 * public   HashMap_clear(...)              zeros all slots
 * public   HashMap_reserve(...)            grows table to hold minCapacity
 * public   HashMap_keys(...)               exports keys as ArrayList
 * public   HashMap_values(...)             exports values as ArrayList
 * public   HashMap_forEach(...)            visits occupied slots
 * public   HashMap_free(...)               releases buffer and handle
 * private  hashMapOps(...)                 lazy thread-safe vtable singleton
 * private  hashMapRehash(...)              allocates and re-indexes slots
 * private  pow2Capacity(...)               power-of-two capacity rounding
 *
 * --GETTERS------------------------------
 * private  Hm_keyOffset / Hm_valOffset / Hm_slotStride / Hm_tombstones
 * private  HmColl_activeCount / HmColl_capacity / HmColl_data
 *
 * --SETTERS------------------------------
 * private  Hm_setKeyOffset / Hm_setValOffset / Hm_setSlotStride / Hm_setTombstones
 * private  HmColl_setActiveCount / HmColl_setCapacity / HmColl_setData
 * ============================================================================
 */

;;GETTER
static inline const MapOps *hmMap_ops(const MapData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *hmMap_arena(const MapData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout hmMap_keyLayout(const MapData *x)
{
    return (*x).keyLayout;
}

;;GETTER
static inline ElementLayout hmMap_valLayout(const MapData *x)
{
    return (*x).valLayout;
}

;;GETTER
static inline MapKind hmOps_kind(const MapOps *ops)
{
    return (*ops).kind;
}

;;GETTER
static inline MapData *hmObj_base(HashMapData *obj)
{
    return &(*obj).base;
}

;;GETTER
static inline const MapData *hmObj_baseConst(const HashMapData *obj)
{
    return &(*obj).base;
}


static const u8 HM_STATE_EMPTY = 0u;
static const u8 HM_STATE_OCCUPIED = 1u;
static const u8 HM_STATE_DELETED = 2u;

static MapOps s_hashMapOps;
static SpinLock s_hashMapOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_hashMapOpsReady = false;

;;GETTER
static inline bytes Hm_keyOffset(const HashMapData *hm)
{
    return (*hm).keyOffset;
}

;;SETTER
static inline fn Hm_setKeyOffset(HashMapData *hm, bytes off)
{
    (*hm).keyOffset = off;
}

;;GETTER
static inline bytes Hm_valOffset(const HashMapData *hm)
{
    return (*hm).valOffset;
}

;;SETTER
static inline fn Hm_setValOffset(HashMapData *hm, bytes off)
{
    (*hm).valOffset = off;
}

;;GETTER
static inline bytes Hm_slotStride(const HashMapData *hm)
{
    return (*hm).slotStride;
}

;;SETTER
static inline fn Hm_setSlotStride(HashMapData *hm, bytes stride)
{
    (*hm).slotStride = stride;
}

;;GETTER
static inline u32 Hm_tombstones(const HashMapData *hm)
{
    return (*hm).tombstones;
}

;;SETTER
static inline fn Hm_setTombstones(HashMapData *hm, u32 tombs)
{
    (*hm).tombstones = tombs;
}

;;GETTER
static inline u32 HmColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;SETTER
static inline fn HmColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;GETTER
static inline u32 HmColl_capacity(const CollectionData *c)
{
    return (*c).capacity;
}

;;SETTER
static inline fn HmColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;GETTER
static inline u8 *HmColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn HmColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

static bytes pow2Capacity(bytes requested)
{
    bytes cap = 8u;

    while(cap < requested && cap <= ((bytes) UINT32_MAX / 2u))
        cap *= 2u;

    if(cap < requested)
        return 0;

    return cap;
}

static inline u8 *hmSlot(const HashMapData *hm, u8 *base, bytes index)
{
    return base + (index * Hm_slotStride(hm));
}

static inline u64 hmSlotHash(const u8 *slot)
{
    u64 h = 0;
    memcpy(&h, slot, sizeof(u64));

    return h;
}

static inline fn hmSetSlotHash(u8 *slot, u64 hash)
{
    memcpy(slot, &hash, sizeof(u64));
}

static inline u8 hmSlotState(const u8 *slot)
{
    return slot[sizeof(u64)];
}

static inline fn hmSetSlotState(u8 *slot, u8 state)
{
    slot[sizeof(u64)] = state;
}

static bool hashMapRehash(HashMapData *hm, bytes newCap)
{
    if(newCap == 0 || newCap > (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion((CollectionData*) hm, SIZE_MAX);

        return false;
    }

    bytes slotStride = Hm_slotStride(hm);
    bytes totalBytes = 0;

    if(ckd_mul(&totalBytes, newCap, slotStride)) {
        (discard) collection_reportExhaustion((CollectionData*) hm, SIZE_MAX);

        return false;
    }

    MemoryArena *arena = hmMap_arena(hmObj_baseConst(hm));
    u8 *nextData = (u8*) MemoryArena_alloc(arena, TYPE_HASH_MAP, totalBytes);

    if(!nextData) {
        (discard) collection_reportExhaustion((CollectionData*) hm, totalBytes);

        return false;
    }

    memset(nextData, 0, totalBytes);

    CollectionData *c = (CollectionData*) hm;
    bytes oldCap = (bytes) HmColl_capacity(c);
    u8 *oldData = HmColl_data(c);
    bytes mask = newCap - 1u;

    if(oldData) {
        for(bytes i = 0; i < oldCap; i++) {
            u8 *oldSlot = hmSlot(hm, oldData, i);

            if(hmSlotState(oldSlot) == HM_STATE_OCCUPIED) {
                u64 h = hmSlotHash(oldSlot);
                bytes idx = (bytes) (h & mask);

                while(hmSlotState(hmSlot(hm, nextData, idx)) == HM_STATE_OCCUPIED)
                    idx = (idx + 1u) & mask;

                memcpy(hmSlot(hm, nextData, idx), oldSlot, slotStride);
            }
        }

        (discard) MemoryArena_free(arena, oldData);
    }

    HmColl_setData(c, nextData);
    HmColl_setCapacity(c, (u32) newCap);
    Hm_setTombstones(hm, 0);

    return true;
}

static bool hashMapEnsureLoad(HashMapData *hm)
{
    CollectionData *c = (CollectionData*) hm;
    bytes cap = (bytes) HmColl_capacity(c);
    bytes active = (bytes) HmColl_activeCount(c);
    bytes used = active + (bytes) Hm_tombstones(hm);
    bytes limit = cap - (cap / 4u);

    if(cap > 0 && used < limit)
        return true;

    bytes targetCap = cap == 0 ? (bytes) HASH_MAP_DEFAULT_CAPACITY : cap;

    if(active >= (cap / 2u)) {
        if(targetCap > ((bytes) UINT32_MAX / 2u))
            return false;

        targetCap *= 2u;
    }

    return hashMapRehash(hm, targetCap);
}

static bytes hashMapCount(const MapData *self)
{
    if(!self)
        return 0;

    return (bytes) HmColl_activeCount((const CollectionData*) self);
}

static bytes hashMapCapacity(const MapData *self)
{
    if(!self)
        return 0;

    return (bytes) HmColl_capacity((const CollectionData*) self);
}

static bool hashMapIsKind(const MapData *self)
{
    if(!self)
        return false;

    const MapOps *ops = hmMap_ops(self);

    if(!ops)
        return false;

    return hmOps_kind(ops) == MAP_KIND_HASH;
}

static bool hashMapPutBytesRaw(MapData *self, const_any key, bytes keyBytes, const_any val, bytes valBytes);
static any hashMapEmplaceBytesRaw(MapData *self, const_any key, bytes keyBytes, bool *outInserted);
static any hashMapGetBytesRaw(const MapData *self, const_any key, bytes keyBytes);
static bool hashMapContainsKeyBytesRaw(const MapData *self, const_any key, bytes keyBytes);
static bool hashMapRemoveBytesRaw(MapData *self, const_any key, bytes keyBytes);
static fn hashMapClearRaw(MapData *self);
static bool hashMapReserveRaw(MapData *self, bytes minCapacity);
static List hashMapKeysRaw(const MapData *self);
static List hashMapValuesRaw(const MapData *self);
static fn hashMapForEachRaw(MapData *self, MapVisitFn visit, any userdata);
static fn hashMapReleaseBackingRaw(MapData *self);

static const MapOps *hashMapOps()
{
    if(atomic_load_explicit(&s_hashMapOpsReady, memory_order_acquire))
        return &s_hashMapOps;

    SpinLock_lock(&s_hashMapOpsLock);

    if(!atomic_load_explicit(&s_hashMapOpsReady, memory_order_relaxed)) {
        MapOps_setKind(&s_hashMapOps, MAP_KIND_HASH);
        MapOps_setKindName(&s_hashMapOps, "HashMap");
        MapOps_setPutBytes(&s_hashMapOps, hashMapPutBytesRaw);
        MapOps_setEmplaceBytes(&s_hashMapOps, hashMapEmplaceBytesRaw);
        MapOps_setGetBytes(&s_hashMapOps, hashMapGetBytesRaw);
        MapOps_setContainsBytes(&s_hashMapOps, hashMapContainsKeyBytesRaw);
        MapOps_setRemoveBytes(&s_hashMapOps, hashMapRemoveBytesRaw);
        MapOps_setClear(&s_hashMapOps, hashMapClearRaw);
        MapOps_setReserve(&s_hashMapOps, hashMapReserveRaw);
        MapOps_setKeys(&s_hashMapOps, hashMapKeysRaw);
        MapOps_setValues(&s_hashMapOps, hashMapValuesRaw);
        MapOps_setForEach(&s_hashMapOps, hashMapForEachRaw);
        MapOps_setCount(&s_hashMapOps, hashMapCount);
        MapOps_setCapacity(&s_hashMapOps, hashMapCapacity);
        MapOps_setDestroy(&s_hashMapOps, hashMapReleaseBackingRaw);
        atomic_store_explicit(&s_hashMapOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_hashMapOpsLock);

    return &s_hashMapOps;
}

;;CONSTRUCTOR
Map HashMap_newLayout(ElementLayout keyLayout, ElementLayout valLayout,
                      bytes initialCapacity, MemoryArena *arena)
{
    if(!ElementLayout_isValid(keyLayout) || !ElementLayout_isValid(valLayout)) {
        THROW("HashMap: invalid layout for <%s, %s>",
              ElementLayout_typeName(keyLayout),
              ElementLayout_typeName(valLayout));

        return Map_zero();
    }

    bytes req = initialCapacity == 0 ? (bytes) HASH_MAP_DEFAULT_CAPACITY : initialCapacity;
    bytes cap = pow2Capacity(req);

    if(cap == 0) {
        (discard) Struct_reportConstructionExhaustion("HashMap", req);

        return Map_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Map_zero();

    HashMapData *hm = (HashMapData*) Memory_alloc(TYPE_HASH_MAP, targetArena, sizeof(HashMapData));

    if(!hm) {
        (discard) Struct_reportConstructionExhaustion("HashMap", sizeof(HashMapData));

        return Map_zero();
    }

    MapData *map = hmObj_base(hm);

    if(!Map_initBase(map, TYPE_HASH_MAP, hashMapOps(), keyLayout, valLayout, targetArena)) {
        (discard) MemoryArena_free(targetArena, hm);

        return Map_zero();
    }

    bytes keyAlign = ElementLayout_alignment(keyLayout);
    bytes valAlign = ElementLayout_alignment(valLayout);
    bytes maxAlign = 8u;

    if(keyAlign > maxAlign)
        maxAlign = keyAlign;

    if(valAlign > maxAlign)
        maxAlign = valAlign;

    bytes keyOffset = ElementLayout_alignUp(16u, keyAlign);
    bytes valOffset = ElementLayout_alignUp(keyOffset + ElementLayout_stride(keyLayout), valAlign);
    bytes slotStride = ElementLayout_alignUp(valOffset + ElementLayout_stride(valLayout), maxAlign);

    Hm_setKeyOffset(hm, keyOffset);
    Hm_setValOffset(hm, valOffset);
    Hm_setSlotStride(hm, slotStride);
    Hm_setTombstones(hm, 0);

    if(!hashMapRehash(hm, cap)) {
        (discard) Struct_reportConstructionExhaustion("HashMap", cap * slotStride);
        (discard) MemoryArena_free(targetArena, hm);

        return Map_zero();
    }

    Map out;
    out.id = TYPE_HASH_MAP;
    out.pointer = map;

    return out;
}

bool HashMap_isHashMap(Map selfHandle)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashMapIsKind(self);
}

static any hashMapEmplaceBytesRaw(MapData *self, const_any key, bytes keyBytes, bool *outInserted)
{
    if(outInserted)
        *outInserted = false;

    if(!hashMapIsKind(self) || !key)
        return nullptr;

    ElementLayout keyLayout = hmMap_keyLayout(self);
    ElementLayout valLayout = hmMap_valLayout(self);

    if(keyBytes != ElementLayout_stride(keyLayout))
        return nullptr;

    HashMapData *hm = (HashMapData*) self;

    if(!hashMapEnsureLoad(hm))
        return nullptr;

    CollectionData *c = (CollectionData*) self;
    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);
    u64 hash = ElementLayout_hash(keyLayout, key);
    bytes mask = cap - 1u;
    bytes idx = (bytes) (hash & mask);
    bytes firstDeleted = SIZE_MAX;
    bytes keyOff = Hm_keyOffset(hm);
    bytes valOff = Hm_valOffset(hm);

    for(bytes probe = 0; probe < cap; probe++) {
        u8 *slot = hmSlot(hm, data, idx);
        u8 state = hmSlotState(slot);

        if(state == HM_STATE_EMPTY) {
            bytes targetIdx = firstDeleted != SIZE_MAX ? firstDeleted : idx;
            u8 *target = hmSlot(hm, data, targetIdx);

            if(firstDeleted != SIZE_MAX)
                Hm_setTombstones(hm, Hm_tombstones(hm) - 1u);

            hmSetSlotHash(target, hash);
            hmSetSlotState(target, HM_STATE_OCCUPIED);
            memcpy(target + keyOff, key, keyBytes);
            memset(target + valOff, 0, ElementLayout_stride(valLayout));
            HmColl_setActiveCount(c, HmColl_activeCount(c) + 1u);

            if(outInserted)
                *outInserted = true;

            return target + valOff;
        }

        if(state == HM_STATE_DELETED) {
            if(firstDeleted == SIZE_MAX)
                firstDeleted = idx;
        } else if(hmSlotHash(slot) == hash
                  && ElementLayout_bytesEqual(keyLayout, slot + keyOff, key)) {
            return slot + valOff;
        }

        idx = (idx + 1u) & mask;
    }

    return nullptr;
}

static bool hashMapPutBytesRaw(MapData *self, const_any key, bytes keyBytes, const_any val, bytes valBytes)
{
    if(!hashMapIsKind(self) || !key || !val)
        return false;

    if(valBytes != ElementLayout_stride(hmMap_valLayout(self)))
        return false;

    any valSlot = hashMapEmplaceBytesRaw(self, key, keyBytes, nullptr);

    if(!valSlot)
        return false;

    memcpy(valSlot, val, valBytes);

    return true;
}

;;HOTCODE
static any hashMapGetBytesRaw(const MapData *self, const_any key, bytes keyBytes)
{
    if(!hashMapIsKind(self) || !key)
        return nullptr;

    ElementLayout keyLayout = hmMap_keyLayout(self);

    if(keyBytes != ElementLayout_stride(keyLayout))
        return nullptr;

    const HashMapData *hm = (const HashMapData*) self;
    const CollectionData *c = (const CollectionData*) self;
    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);

    if(cap == 0 || !data)
        return nullptr;

    u64 hash = ElementLayout_hash(keyLayout, key);
    bytes mask = cap - 1u;
    bytes idx = (bytes) (hash & mask);
    bytes keyOff = Hm_keyOffset(hm);
    bytes valOff = Hm_valOffset(hm);

    for(bytes probe = 0; probe < cap; probe++) {
        u8 *slot = hmSlot(hm, data, idx);
        u8 state = hmSlotState(slot);

        if(state == HM_STATE_EMPTY)
            return nullptr;

        if(state == HM_STATE_OCCUPIED
           && hmSlotHash(slot) == hash
           && ElementLayout_bytesEqual(keyLayout, slot + keyOff, key))
            return slot + valOff;

        idx = (idx + 1u) & mask;
    }

    return nullptr;
}

static bool hashMapContainsKeyBytesRaw(const MapData *self, const_any key, bytes keyBytes)
{
    return hashMapGetBytesRaw(self, key, keyBytes) != nullptr;
}

static bool hashMapRemoveBytesRaw(MapData *self, const_any key, bytes keyBytes)
{
    if(!hashMapIsKind(self) || !key)
        return false;

    ElementLayout keyLayout = hmMap_keyLayout(self);

    if(keyBytes != ElementLayout_stride(keyLayout))
        return false;

    HashMapData *hm = (HashMapData*) self;
    CollectionData *c = (CollectionData*) self;
    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);

    if(cap == 0 || !data)
        return false;

    u64 hash = ElementLayout_hash(keyLayout, key);
    bytes mask = cap - 1u;
    bytes idx = (bytes) (hash & mask);
    bytes keyOff = Hm_keyOffset(hm);

    for(bytes probe = 0; probe < cap; probe++) {
        u8 *slot = hmSlot(hm, data, idx);
        u8 state = hmSlotState(slot);

        if(state == HM_STATE_EMPTY)
            return false;

        if(state == HM_STATE_OCCUPIED
           && hmSlotHash(slot) == hash
           && ElementLayout_bytesEqual(keyLayout, slot + keyOff, key)) {
            hmSetSlotState(slot, HM_STATE_DELETED);
            HmColl_setActiveCount(c, HmColl_activeCount(c) - 1u);
            Hm_setTombstones(hm, Hm_tombstones(hm) + 1u);

            return true;
        }

        idx = (idx + 1u) & mask;
    }

    return false;
}

static fn hashMapClearRaw(MapData *self)
{
    if(!hashMapIsKind(self))
        return;

    HashMapData *hm = (HashMapData*) self;
    CollectionData *c = (CollectionData*) self;
    u8 *data = HmColl_data(c);
    bytes cap = (bytes) HmColl_capacity(c);

    if(data && cap > 0)
        memset(data, 0, cap * Hm_slotStride(hm));

    HmColl_setActiveCount(c, 0);
    Hm_setTombstones(hm, 0);
}

static bool hashMapReserveRaw(MapData *self, bytes minCapacity)
{
    if(!hashMapIsKind(self))
        return false;

    HashMapData *hm = (HashMapData*) self;
    bytes neededSlots = minCapacity + (minCapacity / 3u) + 2u;
    bytes targetCap = pow2Capacity(neededSlots);

    if(targetCap == 0) {
        (discard) collection_reportExhaustion((CollectionData*) self, SIZE_MAX);

        return false;
    }

    if(targetCap <= (bytes) HmColl_capacity((const CollectionData*) self))
        return true;

    return hashMapRehash(hm, targetCap);
}

static List hashMapKeysRaw(const MapData *self)
{
    if(!hashMapIsKind(self))
        return List_zero();

    const HashMapData *hm = (const HashMapData*) self;
    const CollectionData *c = (const CollectionData*) self;
    bytes active = (bytes) HmColl_activeCount(c);
    ElementLayout keyLayout = hmMap_keyLayout(self);
    List out = ArrayList_newLayout(keyLayout, active, hmMap_arena(self));

    if(!out.pointer)
        return List_zero();

    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);
    bytes keyOff = Hm_keyOffset(hm);
    bytes keyStride = ElementLayout_stride(keyLayout);

    for(bytes i = 0; i < cap; i++) {
        u8 *slot = hmSlot(hm, data, i);

        if(hmSlotState(slot) == HM_STATE_OCCUPIED)
            (discard) ArrayList_addBytes(out, slot + keyOff, keyStride);
    }

    return out;
}

static List hashMapValuesRaw(const MapData *self)
{
    if(!hashMapIsKind(self))
        return List_zero();

    const HashMapData *hm = (const HashMapData*) self;
    const CollectionData *c = (const CollectionData*) self;
    bytes active = (bytes) HmColl_activeCount(c);
    ElementLayout valLayout = hmMap_valLayout(self);
    List out = ArrayList_newLayout(valLayout, active, hmMap_arena(self));

    if(!out.pointer)
        return List_zero();

    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);
    bytes valOff = Hm_valOffset(hm);
    bytes valStride = ElementLayout_stride(valLayout);

    for(bytes i = 0; i < cap; i++) {
        u8 *slot = hmSlot(hm, data, i);

        if(hmSlotState(slot) == HM_STATE_OCCUPIED)
            (discard) ArrayList_addBytes(out, slot + valOff, valStride);
    }

    return out;
}

static fn hashMapForEachRaw(MapData *self, MapVisitFn visit, any userdata)
{
    if(!hashMapIsKind(self) || !visit)
        return;

    HashMapData *hm = (HashMapData*) self;
    CollectionData *c = (CollectionData*) self;
    bytes cap = (bytes) HmColl_capacity(c);
    u8 *data = HmColl_data(c);
    bytes keyOff = Hm_keyOffset(hm);
    bytes valOff = Hm_valOffset(hm);
    bytes visited = 0;

    for(bytes i = 0; i < cap; i++) {
        u8 *slot = hmSlot(hm, data, i);

        if(hmSlotState(slot) == HM_STATE_OCCUPIED) {
            visit(slot + keyOff, slot + valOff, visited, userdata);
            visited++;
        }
    }
}

static fn hashMapReleaseBackingRaw(MapData *self)
{
    if(!hashMapIsKind(self))
        return;

    CollectionData *c = (CollectionData*) self;
    MemoryArena *arena = hmMap_arena(self);
    u8 *data = HmColl_data(c);

    if(data) {
        HmColl_setData(c, nullptr);
        (discard) MemoryArena_free(arena, data);
    }
}

bool HashMap_putBytes(Map selfHandle, const_any key, bytes keyBytes, const_any val, bytes valBytes)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashMapPutBytesRaw(self, key, keyBytes, val, valBytes);
}

any HashMap_emplaceBytes(Map selfHandle, const_any key, bytes keyBytes, bool *outInserted)
{
    if(outInserted)
        *outInserted = false;

    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return hashMapEmplaceBytesRaw(self, key, keyBytes, outInserted);
}

;;HOTCODE
any HashMap_getBytes(Map selfHandle, const_any key, bytes keyBytes)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return hashMapGetBytesRaw(self, key, keyBytes);
}

bool HashMap_containsKeyBytes(Map selfHandle, const_any key, bytes keyBytes)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashMapContainsKeyBytesRaw(self, key, keyBytes);
}

bool HashMap_removeBytes(Map selfHandle, const_any key, bytes keyBytes)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashMapRemoveBytesRaw(self, key, keyBytes);
}

fn HashMap_clear(Map selfHandle)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    hashMapClearRaw(self);
}

bool HashMap_reserve(Map selfHandle, bytes minCapacity)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return hashMapReserveRaw(self, minCapacity);
}

List HashMap_keys(Map selfHandle)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return List_zero();

    return hashMapKeysRaw(self);
}

List HashMap_values(Map selfHandle)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return List_zero();

    return hashMapValuesRaw(self);
}

fn HashMap_forEach(Map selfHandle, MapVisitFn visit, any userdata)
{
    MapData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    hashMapForEachRaw(self, visit, userdata);
}
