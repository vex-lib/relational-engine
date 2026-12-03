#include "vex.h"
#include <stdckdint.h>

#include "atomic/atomic.h"
#include "nio/mem.h"
#include "struct/array_list.h"
#include "struct/exhaustion.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ArrayList
 * ============================================================================
 * Contiguous, growable DOD implementation of the polymorphic List interface
 * owned by Relational Engine (lifetime tier). Elements are stored inline in a
 * single 32-byte-aligned MemoryArena buffer sized by ElementLayout.stride so
 * hot loops iterate contiguous cache lines with zero pointer chasing. Growth
 * doubles capacity geometrically with checked multiplication guards; refused
 * growth preserves existing state, THROWs once per epoch, and increments the
 * CollectionData exhaustion counter.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: ArrayList (struct/array_list.c)
 * ============================================================================
 * Contiguous growable List backing over a single arena-allocated flat buffer.
 *
 * --CONSTANTS----------------------------
 * public   const u32 ARRAY_LIST_DEFAULT_CAPACITY  default initial slots (16)
 *
 * --FIELDS-------------------------------
 * public   ListData base                          embedded polymorphic List, 1:1
 *
 * --CONSTRUCTORS-------------------------
 * public   ArrayList_newLayout(...)               allocates ArrayListData in arena
 *
 * --FUNCTIONS----------------------------
 * public   ArrayList_isArrayList(...)             kind check against LIST_KIND_ARRAY
 * public   ArrayList_get(...)                     direct O(1) slot pointer read
 * public   ArrayList_emplace(...)                 appends zeroed slot in place
 * public   ArrayList_addBytes(...)                stride-checked append
 * public   ArrayList_setBytes(...)                stride-checked indexed write
 * public   ArrayList_insertBytes(...)             order-preserving insert at index
 * public   ArrayList_remove(...)                  order-preserving remove at index
 * public   ArrayList_swapRemove(...)              O(1) swap-with-last remove
 * public   ArrayList_reserve(...)                 cold buffer growth gate
 * public   ArrayList_shrinkToFit(...)             trims excess capacity to count
 * public   ArrayList_clear(...)                   zeros count without freeing buffer
 * public   ArrayList_toString(...)                cold value projection
 * public   ArrayList_toStringStruct(...)          cold structure projection
 * private  arrayListOps(...)                      lazy thread-safe vtable singleton
 * private  arrayListGrow(...)                     checked geometric buffer growth
 * private  arrayListCount(...)                    vtable count callback
 * private  arrayListCapacity(...)                 vtable capacity callback
 * private  arrayListReleaseBacking(...)           vtable backing release callback
 *
 * --GETTERS------------------------------
 * public   ArrayList_data(...)                    borrowed raw backing buffer
 * private  alColl_activeCount(...)                reads CollectionData.activeCount
 * private  alColl_capacity(...)                   reads CollectionData.capacity
 * private  alColl_data(...)                       reads CollectionData.data
 *
 * --SETTERS------------------------------
 * private  alColl_setActiveCount(...)             writes CollectionData.activeCount
 * private  alColl_setCapacity(...)                writes CollectionData.capacity
 * private  alColl_setData(...)                    writes CollectionData.data
 * ============================================================================
 */

static ListOps s_arrayListOps;
static SpinLock s_arrayListOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_arrayListOpsReady = false;

;;GETTER
static inline u32 alColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;SETTER
static inline fn alColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;GETTER
static inline u32 alColl_capacity(const CollectionData *c)
{
    return (*c).capacity;
}

;;SETTER
static inline fn alColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;GETTER
static inline u8 *alColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn alColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

;;GETTER
static inline CollectionData *alList_base(ListData *self)
{
    return &(*self).base;
}

;;GETTER
static inline const CollectionData *alList_baseConst(const ListData *self)
{
    return &(*self).base;
}

;;GETTER
static inline const ListOps *alList_ops(const ListData *self)
{
    return (*self).ops;
}

;;GETTER
static inline MemoryArena *alList_arena(const ListData *self)
{
    return (*self).arena;
}

;;GETTER
static inline ElementLayout alList_layout(const ListData *self)
{
    return (*self).layout;
}

;;GETTER
static inline ListData *alObj_base(ArrayListData *obj)
{
    return &(*obj).base;
}

;;GETTER
static inline ListKind alOps_kind(const ListOps *ops)
{
    return (*ops).kind;
}

static bool arrayListIsKind(const ListData *self)
{
    if(!self)
        return false;

    const ListOps *ops = alList_ops(self);

    if(!ops)
        return false;

    return alOps_kind(ops) == LIST_KIND_ARRAY;
}

static bool arrayListGrow(ListData *self, bytes minCapacity)
{
    CollectionData *c = alList_base(self);
    bytes currentCap = (bytes) alColl_capacity(c);

    if(minCapacity <= currentCap)
        return true;

    if(minCapacity > (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion(c, minCapacity);

        return false;
    }

    bytes newCap = currentCap == 0 ? (bytes) ARRAY_LIST_DEFAULT_CAPACITY : currentCap;

    while(newCap < minCapacity) {
        if(newCap > ((bytes) UINT32_MAX / 2u)) {
            newCap = minCapacity;
            break;
        }

        newCap *= 2u;
    }

    if(newCap > (bytes) UINT32_MAX)
        newCap = (bytes) UINT32_MAX;

    bytes stride = ElementLayout_stride(alList_layout(self));
    bytes byteCount = 0;

    if(ckd_mul(&byteCount, newCap, stride)) {
        (discard) collection_reportExhaustion(c, SIZE_MAX);

        return false;
    }

    MemoryArena *arena = alList_arena(self);
    u8 *next = (u8*) Memory_alloc(TYPE_ARRAY_LIST, arena, byteCount);

    if(!next) {
        (discard) collection_reportExhaustion(c, byteCount);

        return false;
    }

    u8 *oldData = alColl_data(c);
    bytes active = (bytes) alColl_activeCount(c);

    if(oldData && active > 0)
        memcpy(next, oldData, active * stride);

    if(oldData)
        (discard) MemoryArena_free(arena, oldData);

    alColl_setData(c, next);
    alColl_setCapacity(c, (u32) newCap);

    return true;
}

;;HOTCODE
static any arrayListGet(const ListData *self, bytes index)
{
    if(!arrayListIsKind(self))
        return nullptr;

    const CollectionData *c = alList_baseConst(self);
    bytes active = (bytes) alColl_activeCount(c);

    if(index >= active)
        return nullptr;

    u8 *data = alColl_data(c);

    if(!data)
        return nullptr;

    bytes stride = ElementLayout_stride(alList_layout(self));
    bytes offset = 0;

    if(ckd_mul(&offset, index, stride))
        return nullptr;

    return data + offset;
}

static any arrayListEmplace(ListData *self)
{
    if(!arrayListIsKind(self))
        return nullptr;

    CollectionData *c = alList_base(self);
    bytes active = (bytes) alColl_activeCount(c);

    if(active >= (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion(c, active + 1u);

        return nullptr;
    }

    if(active >= (bytes) alColl_capacity(c)) {
        if(!arrayListGrow(self, active + 1u))
            return nullptr;
    }

    bytes stride = ElementLayout_stride(alList_layout(self));
    u8 *slot = alColl_data(c) + (active * stride);
    memset(slot, 0, stride);
    alColl_setActiveCount(c, (u32) (active + 1u));

    return slot;
}

static bool arrayListAddBytes(ListData *self, const_any src, bytes elemBytes)
{
    if(!arrayListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(alList_layout(self));

    if(elemBytes != stride) {
        THROW("ArrayList_add: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(alList_layout(self)),
              stride);

        return false;
    }

    any slot = arrayListEmplace(self);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool arrayListSetBytes(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!arrayListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(alList_layout(self));

    if(elemBytes != stride) {
        THROW("ArrayList_set: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(alList_layout(self)),
              stride);

        return false;
    }

    any slot = arrayListGet(self, index);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool arrayListInsertBytes(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!arrayListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(alList_layout(self));

    if(elemBytes != stride) {
        THROW("ArrayList_insert: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(alList_layout(self)),
              stride);

        return false;
    }

    CollectionData *c = alList_base(self);
    bytes active = (bytes) alColl_activeCount(c);

    if(index > active)
        return false;

    if(active >= (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion(c, active + 1u);

        return false;
    }

    if(active >= (bytes) alColl_capacity(c)) {
        if(!arrayListGrow(self, active + 1u))
            return false;
    }

    u8 *data = alColl_data(c);
    bytes tail = active - index;

    if(tail > 0) {
        memmove(data + ((index + 1u) * stride),
                data + (index * stride),
                tail * stride);
    }

    memcpy(data + (index * stride), src, stride);
    alColl_setActiveCount(c, (u32) (active + 1u));

    return true;
}

static bool arrayListRemove(ListData *self, bytes index)
{
    if(!arrayListIsKind(self))
        return false;

    CollectionData *c = alList_base(self);
    bytes active = (bytes) alColl_activeCount(c);

    if(index >= active)
        return false;

    bytes stride = ElementLayout_stride(alList_layout(self));
    u8 *data = alColl_data(c);
    bytes tail = active - index - 1u;

    if(tail > 0) {
        memmove(data + (index * stride),
                data + ((index + 1u) * stride),
                tail * stride);
    }

    alColl_setActiveCount(c, (u32) (active - 1u));

    return true;
}

static bool arrayListReserve(ListData *self, bytes minCapacity)
{
    if(!arrayListIsKind(self))
        return false;

    return arrayListGrow(self, minCapacity);
}

static fn arrayListClear(ListData *self)
{
    if(!arrayListIsKind(self))
        return;

    alColl_setActiveCount(alList_base(self), 0);
}

static bytes arrayListCount(const ListData *self)
{
    if(!self)
        return 0;

    return (bytes) alColl_activeCount(alList_baseConst(self));
}

static bytes arrayListCapacity(const ListData *self)
{
    if(!self)
        return 0;

    return (bytes) alColl_capacity(alList_baseConst(self));
}

static fn arrayListReleaseBacking(ListData *self)
{
    if(!arrayListIsKind(self))
        return;

    CollectionData *c = alList_base(self);
    MemoryArena *arena = alList_arena(self);
    u8 *data = alColl_data(c);

    if(data) {
        alColl_setData(c, nullptr);
        alColl_setCapacity(c, 0);
        alColl_setActiveCount(c, 0);
        (discard) MemoryArena_free(arena, data);
    }
}

static const ListOps *arrayListOps()
{
    if(atomic_load_explicit(&s_arrayListOpsReady, memory_order_acquire))
        return &s_arrayListOps;

    SpinLock_lock(&s_arrayListOpsLock);

    if(!atomic_load_explicit(&s_arrayListOpsReady, memory_order_relaxed)) {
        ListOps_setKind(&s_arrayListOps, LIST_KIND_ARRAY);
        ListOps_setKindName(&s_arrayListOps, "ArrayList");
        ListOps_setGet(&s_arrayListOps, arrayListGet);
        ListOps_setSetBytes(&s_arrayListOps, arrayListSetBytes);
        ListOps_setEmplace(&s_arrayListOps, arrayListEmplace);
        ListOps_setAddBytes(&s_arrayListOps, arrayListAddBytes);
        ListOps_setInsertBytes(&s_arrayListOps, arrayListInsertBytes);
        ListOps_setRemoveAt(&s_arrayListOps, arrayListRemove);
        ListOps_setClear(&s_arrayListOps, arrayListClear);
        ListOps_setReserve(&s_arrayListOps, arrayListReserve);
        ListOps_setCount(&s_arrayListOps, arrayListCount);
        ListOps_setCapacity(&s_arrayListOps, arrayListCapacity);
        ListOps_setDestroy(&s_arrayListOps, arrayListReleaseBacking);
        atomic_store_explicit(&s_arrayListOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_arrayListOpsLock);

    return &s_arrayListOps;
}

;;CONSTRUCTOR
List ArrayList_newLayout(ElementLayout layout, bytes initialCapacity, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("ArrayList: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return List_zero();
    }

    if(initialCapacity > (bytes) UINT32_MAX) {
        (discard) Struct_reportConstructionExhaustion("ArrayList", initialCapacity);

        return List_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return List_zero();

    ArrayListData *obj = (ArrayListData*) Memory_alloc(TYPE_ARRAY_LIST, targetArena, sizeof(ArrayListData));

    if(!obj) {
        (discard) Struct_reportConstructionExhaustion("ArrayList", sizeof(ArrayListData));

        return List_zero();
    }

    ListData *list = alObj_base(obj);

    if(!List_initBase(list, TYPE_ARRAY_LIST, arrayListOps(), layout, targetArena)) {
        (discard) MemoryArena_free(targetArena, obj);

        return List_zero();
    }

    if(initialCapacity > 0) {
        bytes byteCount = 0;
        bytes stride = ElementLayout_stride(layout);

        if(ckd_mul(&byteCount, initialCapacity, stride)) {
            (discard) Struct_reportConstructionExhaustion("ArrayList", SIZE_MAX);
            (discard) MemoryArena_free(targetArena, obj);

            return List_zero();
        }

        u8 *data = (u8*) Memory_alloc(TYPE_ARRAY_LIST, targetArena, byteCount);

        if(!data) {
            (discard) Struct_reportConstructionExhaustion("ArrayList", byteCount);
            (discard) MemoryArena_free(targetArena, obj);

            return List_zero();
        }

        memset(data, 0, byteCount);
        alColl_setData(alList_base(list), data);
        alColl_setCapacity(alList_base(list), (u32) initialCapacity);
    }

    List out;
    out.id = TYPE_ARRAY_LIST;
    out.pointer = list;

    return out;
}

bool ArrayList_isArrayList(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListIsKind(x);
}

;;HOTCODE
any ArrayList_get(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return arrayListGet(x, index);
}

any ArrayList_emplace(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return arrayListEmplace(x);
}

bool ArrayList_addBytes(List self, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListAddBytes(x, src, elemBytes);
}

bool ArrayList_setBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListSetBytes(x, index, src, elemBytes);
}

bool ArrayList_insertBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListInsertBytes(x, index, src, elemBytes);
}

bool ArrayList_remove(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListRemove(x, index);
}

bool ArrayList_swapRemove(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !arrayListIsKind(x))
        return false;

    CollectionData *c = alList_base(x);
    bytes active = (bytes) alColl_activeCount(c);

    if(index >= active)
        return false;

    bytes last = active - 1u;

    if(index != last) {
        bytes stride = ElementLayout_stride(alList_layout(x));
        u8 *data = alColl_data(c);
        memcpy(data + (index * stride), data + (last * stride), stride);
    }

    alColl_setActiveCount(c, (u32) last);

    return true;
}

bool ArrayList_reserve(List self, bytes minCapacity)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return arrayListReserve(x, minCapacity);
}

bool ArrayList_shrinkToFit(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !arrayListIsKind(x))
        return false;

    CollectionData *c = alList_base(x);
    bytes active = (bytes) alColl_activeCount(c);
    bytes cap = (bytes) alColl_capacity(c);

    if(active == cap)
        return true;

    MemoryArena *arena = alList_arena(x);
    u8 *oldData = alColl_data(c);

    if(active == 0) {
        if(oldData)
            (discard) MemoryArena_free(arena, oldData);

        alColl_setData(c, nullptr);
        alColl_setCapacity(c, 0);

        return true;
    }

    bytes stride = ElementLayout_stride(alList_layout(x));
    bytes byteCount = active * stride;
    u8 *shrunk = (u8*) Memory_alloc(TYPE_ARRAY_LIST, arena, byteCount);

    if(!shrunk) {
        (discard) collection_reportExhaustion(c, byteCount);

        return false;
    }

    memcpy(shrunk, oldData, byteCount);
    (discard) MemoryArena_free(arena, oldData);

    alColl_setData(c, shrunk);
    alColl_setCapacity(c, (u32) active);

    return true;
}

fn ArrayList_clear(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return;

    arrayListClear(x);
}

;;GETTER
u8 *ArrayList_data(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !arrayListIsKind(x))
        return nullptr;

    return alColl_data(alList_base(x));
}

fn ArrayList_toString(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toString(self, dest, cap, outTruncated);
}

fn ArrayList_toStringStruct(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toStringStruct(self, dest, cap, outTruncated);
}
