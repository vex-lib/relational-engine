#include "vex.h"
#include "nio/mem.h"
#include "struct/list.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: List
 * ============================================================================
 * Polymorphic List interface and ElementLayout descriptor owned by Relational
 * Engine (lifetime tier). Concrete implementations (ArrayList, LinkedList,
 * ChunkedList) embed ListData at offset zero, populate a static ListOps vtable,
 * and carry their owning MemoryArena plus ElementLayout (stride, alignment,
 * type hash, type name). Hot reads and mutations dispatch cleanly through the
 * vtable without global registries or numeric element-class IDs; cold paths
 * validate alignment against the 32-byte payload floor and provide toString /
 * toStringStruct diagnostics.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: List (struct/list.c)
 * ============================================================================
 * 16-byte generational handle { u64 id; ListData *pointer; } over
 * CollectionData + ListOps vtable + ElementLayout.
 *
 * --FIELDS-------------------------------
 * public   CollectionData base             embedded CollectionData header, 1:1
 * public   const ListOps *ops              borrows ListOps vtable, 1:1
 * public   MemoryArena   *arena            borrows MemoryArena, 1:1
 * public   ElementLayout  layout           element stride, align, hash, name
 *
 * --CONSTRUCTORS-------------------------
 * public   List_initBase(...)              initializes embedded ListData base
 *
 * --FUNCTIONS----------------------------
 * public   List_get(...)                   polymorphic slot pointer read
 * public   List_copyOut(...)               stride-checked copy out into dest
 * public   List_first(...)                 pointer to element 0
 * public   List_last(...)                  pointer to last element
 * public   List_emplace(...)               appends zeroed slot, returns pointer
 * public   List_addBytes(...)              stride-checked append by bytes
 * public   List_addPtr(...)                append stride bytes from pointer
 * public   List_setBytes(...)              stride-checked overwrite by bytes
 * public   List_setPtr(...)                overwrite stride bytes from pointer
 * public   List_insertBytes(...)           stride-checked insert at index
 * public   List_insertPtr(...)             insert stride bytes at index
 * public   List_remove(...)                removes element at index
 * public   List_clear(...)                 clears all active elements
 * public   List_reserve(...)               ensures minimum element capacity
 * public   List_releaseBacking(...)        releases backing storage via vtable
 * public   List_compare(...)               element-wise equality across any Lists
 * public   List_indexOfBytes(...)          linear byte search for first match
 * public   List_containsBytes(...)         boolean containment check
 * public   List_forEach(...)               visits every element in order
 * public   List_matchesLayout(...)         checks layout compatibility
 * public   List_toString(...)              cold value projection
 * public   List_toStringStruct(...)        cold structure projection
 * private  formatWrite(...)                bounded snprintf helper with truncation
 *
 * --GETTERS------------------------------
 * public   List_count(...)                 active element count
 * public   List_size(...)                  alias for List_count
 * public   List_length(...)                alias for List_count
 * public   List_capacity(...)              allocated element capacity
 * public   List_isEmpty(...)               true when count == 0
 * public   List_stride(...)                element stride in bytes
 * public   List_alignment(...)             element alignment in bytes
 * public   List_typeName(...)              element C type name
 * public   List_typeHash(...)              element layout hash
 * public   List_kind(...)                  concrete ListKind discriminator
 * public   List_kindName(...)              concrete backing name
 * public   List_arena(...)                 owning MemoryArena pointer
 * public   List_ops(...)                   borrowed ListOps vtable
 * public   List_layout(...)                ElementLayout by value
 * public   List_exhaustionCount(...)       refused-grow count since creation
 *
 * --SETTERS------------------------------
 * public   ListOps_setKind(...)            sets vtable kind
 * public   ListOps_setKindName(...)        sets vtable kindName
 * public   ListOps_setGet(...)             sets vtable get callback
 * public   ListOps_setSetBytes(...)        sets vtable setBytes callback
 * public   ListOps_setEmplace(...)         sets vtable emplace callback
 * public   ListOps_setAddBytes(...)        sets vtable addBytes callback
 * public   ListOps_setInsertBytes(...)     sets vtable insertBytes callback
 * public   ListOps_setRemoveAt(...)        sets vtable removeAt callback
 * public   ListOps_setClear(...)           sets vtable clear callback
 * public   ListOps_setReserve(...)         sets vtable reserve callback
 * public   ListOps_setCount(...)           sets vtable count callback
 * public   ListOps_setCapacity(...)        sets vtable capacity callback
 * public   ListOps_setDestroy(...)         sets vtable destroy callback
 * ============================================================================
 */

;;GETTER
static inline ListKind ListOps_kind(const ListOps *ops)
{
    if(!ops)
        return LIST_KIND_UNKNOWN;

    return (*ops).kind;
}

;;GETTER
static inline string ListOps_kindName(const ListOps *ops)
{
    if(!ops || !(*ops).kindName)
        return "UnknownList";

    return (*ops).kindName;
}

;;GETTER
static inline ListGetFn ListOps_get(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).get;
}

;;GETTER
static inline ListSetBytesFn ListOps_writeBytes(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).setBytes;
}

;;GETTER
static inline ListEmplaceFn ListOps_emplace(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).emplace;
}

;;GETTER
static inline ListAddBytesFn ListOps_addBytes(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).addBytes;
}

;;GETTER
static inline ListInsertBytesFn ListOps_insertBytes(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).insertBytes;
}

;;GETTER
static inline ListRemoveAtFn ListOps_removeAt(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).removeAt;
}

;;GETTER
static inline ListClearFn ListOps_clear(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).clear;
}

;;GETTER
static inline ListReserveFn ListOps_reserve(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).reserve;
}

;;GETTER
static inline ListCountFn ListOps_count(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).count;
}

;;GETTER
static inline ListCapacityFn ListOps_capacity(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).capacity;
}

;;GETTER
static inline ListDestroyFn ListOps_destroy(const ListOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).destroy;
}

;;SETTER
fn ListOps_setKind(ListOps *ops, ListKind kind)
{
    if(!ops)
        return;

    (*ops).kind = kind;
}

;;SETTER
fn ListOps_setKindName(ListOps *ops, string kindName)
{
    if(!ops)
        return;

    (*ops).kindName = kindName;
}

;;SETTER
fn ListOps_setGet(ListOps *ops, ListGetFn fnPtr)
{
    if(!ops)
        return;

    (*ops).get = fnPtr;
}

;;SETTER
fn ListOps_setSetBytes(ListOps *ops, ListSetBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).setBytes = fnPtr;
}

;;SETTER
fn ListOps_setEmplace(ListOps *ops, ListEmplaceFn fnPtr)
{
    if(!ops)
        return;

    (*ops).emplace = fnPtr;
}

;;SETTER
fn ListOps_setAddBytes(ListOps *ops, ListAddBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).addBytes = fnPtr;
}

;;SETTER
fn ListOps_setInsertBytes(ListOps *ops, ListInsertBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).insertBytes = fnPtr;
}

;;SETTER
fn ListOps_setRemoveAt(ListOps *ops, ListRemoveAtFn fnPtr)
{
    if(!ops)
        return;

    (*ops).removeAt = fnPtr;
}

;;SETTER
fn ListOps_setClear(ListOps *ops, ListClearFn fnPtr)
{
    if(!ops)
        return;

    (*ops).clear = fnPtr;
}

;;SETTER
fn ListOps_setReserve(ListOps *ops, ListReserveFn fnPtr)
{
    if(!ops)
        return;

    (*ops).reserve = fnPtr;
}

;;SETTER
fn ListOps_setCount(ListOps *ops, ListCountFn fnPtr)
{
    if(!ops)
        return;

    (*ops).count = fnPtr;
}

;;SETTER
fn ListOps_setCapacity(ListOps *ops, ListCapacityFn fnPtr)
{
    if(!ops)
        return;

    (*ops).capacity = fnPtr;
}

;;SETTER
fn ListOps_setDestroy(ListOps *ops, ListDestroyFn fnPtr)
{
    if(!ops)
        return;

    (*ops).destroy = fnPtr;
}

;;SETTER
static inline fn list_setOps(ListData *self, const ListOps *ops)
{
    (*self).ops = ops;
}

;;SETTER
static inline fn list_setArena(ListData *self, MemoryArena *arena)
{
    (*self).arena = arena;
}

;;SETTER
static inline fn list_setLayout(ListData *self, ElementLayout layout)
{
    (*self).layout = layout;
}

;;SETTER
static inline fn listColl_setTypeId(CollectionData *c, u64 typeId)
{
    (*c).typeId = typeId;
}

;;SETTER
static inline fn listColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn listColl_setElementClass(CollectionData *c, u32 cls)
{
    (*c).elementClass = cls;
}

;;SETTER
static inline fn listColl_setStride(CollectionData *c, u32 stride)
{
    (*c).stride = stride;
}

;;SETTER
static inline fn listColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn listColl_setHead(CollectionData *c, u32 head)
{
    (*c).head = head;
}

;;SETTER
static inline fn listColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

;;SETTER
static inline fn listColl_setExhaustionCount(CollectionData *c, u64 count)
{
    (*c).exhaustionCount = count;
}

;;SETTER
static inline fn listColl_setExhaustionReported(CollectionData *c, bool rep)
{
    (*c).exhaustionReported = rep;
}

;;GETTER
static inline CollectionData *listData_base(ListData *x)
{
    return &(*x).base;
}

;;GETTER
static inline const ListOps *listData_ops(const ListData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *listData_arena(const ListData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout listData_layout(const ListData *x)
{
    return (*x).layout;
}

;;GETTER
const ListOps *List_ops(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return listData_ops(x);
}

;;GETTER
MemoryArena *List_arena(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return listData_arena(x);
}

;;GETTER
ElementLayout List_layout(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return ElementLayout_make(0, 0, nullptr);

    return listData_layout(x);
}

;;CONSTRUCTOR
bool List_initBase(ListData *self, u64 typeId, const ListOps *ops, ElementLayout layout, MemoryArena *arena)
{
    if(!self || !ops)
        return false;

    if(!ElementLayout_isValid(layout)) {
        THROW("List_initBase: invalid layout for '%s' (stride=%zu, align=%zu, floor=%u)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout),
              MEMORY_PAYLOAD_ALIGN);

        return false;
    }

    bytes stride = ElementLayout_stride(layout);

    if(stride > (bytes) UINT32_MAX) {
        THROW("List_initBase: element stride %zu exceeds u32 range for '%s'",
              stride,
              ElementLayout_typeName(layout));

        return false;
    }

    MemoryArena *resolvedArena = arena ? arena : Re_arena();

    if(!resolvedArena)
        return false;

    CollectionData *c = listData_base(self);
    listColl_setTypeId(c, typeId);
    listColl_setActiveCount(c, 0);
    listColl_setElementClass(c, 0);
    listColl_setStride(c, (u32) stride);
    listColl_setCapacity(c, 0);
    listColl_setHead(c, 0);
    listColl_setData(c, nullptr);
    listColl_setExhaustionCount(c, 0);
    listColl_setExhaustionReported(c, false);

    list_setOps(self, ops);
    list_setArena(self, resolvedArena);
    list_setLayout(self, layout);

    return true;
}

;;HOTCODE
any List_get(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return nullptr;

    ListGetFn getFn = ListOps_get(ops);

    if(!getFn)
        return nullptr;

    return getFn(x, index);
}

bool List_copyOut(List self, bytes index, any dest, bytes elemBytes, string typeName)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !dest)
        return false;

    bytes stride = ElementLayout_stride(listData_layout(x));

    if(elemBytes != stride) {
        THROW("List_getAs: size mismatch for '%s' (%zu bytes) on list of '%s' (%zu bytes)",
              typeName ? typeName : "unknown",
              elemBytes,
              ElementLayout_typeName(listData_layout(x)),
              stride);

        return false;
    }

    any slot = List_get(self, index);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

;;HOTCODE
any List_first(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    if(List_count(self) == 0)
        return nullptr;

    return List_get(self, 0);
}

;;HOTCODE
any List_last(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    bytes count = List_count(self);

    if(count == 0)
        return nullptr;

    return List_get(self, count - 1u);
}

any List_emplace(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return nullptr;

    ListEmplaceFn emplaceFn = ListOps_emplace(ops);

    if(!emplaceFn)
        return nullptr;

    return emplaceFn(x);
}

bool List_addBytes(List self, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(listData_layout(x));

    if(elemBytes != stride) {
        THROW("List_add: value width %zu does not match list '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(listData_layout(x)),
              stride);

        return false;
    }

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return false;

    ListAddBytesFn addFn = ListOps_addBytes(ops);

    if(!addFn)
        return false;

    return addFn(x, src, elemBytes);
}

bool List_addPtr(List self, const_any src)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    return List_addBytes(self, src, ElementLayout_stride(listData_layout(x)));
}

bool List_setBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(listData_layout(x));

    if(elemBytes != stride) {
        THROW("List_set: value width %zu does not match list '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(listData_layout(x)),
              stride);

        return false;
    }

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return false;

    ListSetBytesFn setFn = ListOps_writeBytes(ops);

    if(!setFn)
        return false;

    return setFn(x, index, src, elemBytes);
}

bool List_setPtr(List self, bytes index, const_any src)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    return List_setBytes(self, index, src, ElementLayout_stride(listData_layout(x)));
}

bool List_insertBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(listData_layout(x));

    if(elemBytes != stride) {
        THROW("List_insert: value width %zu does not match list '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(listData_layout(x)),
              stride);

        return false;
    }

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return false;

    ListInsertBytesFn insertFn = ListOps_insertBytes(ops);

    if(!insertFn)
        return false;

    return insertFn(x, index, src, elemBytes);
}

bool List_insertPtr(List self, bytes index, const_any src)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !src)
        return false;

    return List_insertBytes(self, index, src, ElementLayout_stride(listData_layout(x)));
}

bool List_remove(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return false;

    ListRemoveAtFn removeFn = ListOps_removeAt(ops);

    if(!removeFn)
        return false;

    return removeFn(x, index);
}

fn List_clear(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return;

    ListClearFn clearFn = ListOps_clear(ops);

    if(!clearFn)
        return;

    clearFn(x);
}

bool List_reserve(List self, bytes minCapacity)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return false;

    ListReserveFn reserveFn = ListOps_reserve(ops);

    if(!reserveFn)
        return false;

    return reserveFn(x, minCapacity);
}

;;DECONSTRUCT
fn List_releaseBacking(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return;

    ListDestroyFn destroyFn = ListOps_destroy(ops);

    if(!destroyFn)
        return;

    destroyFn(x);
}

bool List_compare(List a, List b)
{
    if(a.pointer == b.pointer)
        return true;

    ListData *da = a.pointer;
    ListData *db = b.pointer;
    if(!da || da == FREED || !db || db == FREED)
        return false;

    bytes countA = List_count(a);

    if(countA != List_count(b))
        return false;

    bytes strideA = List_stride(a);

    if(strideA != List_stride(b))
        return false;

    for(bytes i = 0; i < countA; i++) {
        const_any slotA = List_get(a, i);
        const_any slotB = List_get(b, i);

        if(!slotA || !slotB)
            return false;

        if(memcmp(slotA, slotB, strideA) != 0)
            return false;
    }

    return true;
}

i64 List_indexOfBytes(List self, const_any needle, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !needle)
        return -1;

    bytes stride = ElementLayout_stride(listData_layout(x));

    if(elemBytes != stride)
        return -1;

    bytes count = List_count(self);

    for(bytes i = 0; i < count; i++) {
        const_any slot = List_get(self, i);

        if(slot && memcmp(slot, needle, stride) == 0)
            return (i64) i;
    }

    return -1;
}

bool List_containsBytes(List self, const_any needle, bytes elemBytes)
{
    return List_indexOfBytes(self, needle, elemBytes) >= 0;
}

fn List_forEach(List self, ListVisitFn visit, any userdata)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !visit)
        return;

    bytes count = List_count(self);

    for(bytes i = 0; i < count; i++) {
        any slot = List_get(self, i);

        if(slot)
            visit(slot, i, userdata);
    }
}

bool List_matchesLayout(List self, ElementLayout layout)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return ElementLayout_equals(listData_layout(x), layout);
}

;;HOTCODE
bytes List_count(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return 0;

    ListCountFn countFn = ListOps_count(ops);

    if(!countFn)
        return 0;

    return countFn(x);
}

bytes List_size(List self)
{
    return List_count(self);
}

bytes List_length(List self)
{
    return List_count(self);
}

bytes List_capacity(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    const ListOps *ops = listData_ops(x);

    if(!ops)
        return 0;

    ListCapacityFn capFn = ListOps_capacity(ops);

    if(!capFn)
        return 0;

    return capFn(x);
}

bool List_isEmpty(List self)
{
    return List_count(self) == 0;
}

bytes List_stride(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_stride(listData_layout(x));
}

bytes List_alignment(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_alignment(listData_layout(x));
}

string List_typeName(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return "nullptr";

    return ElementLayout_typeName(listData_layout(x));
}

u64 List_typeHash(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_typeHash(listData_layout(x));
}

ListKind List_kind(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return LIST_KIND_UNKNOWN;

    return ListOps_kind(listData_ops(x));
}

string List_kindName(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return "nullptr";

    return ListOps_kindName(listData_ops(x));
}

;;TEST
u64 List_exhaustionCount(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return collection_exhaustionCount(listData_base(x));
}

static fn formatWrite(utf8 *dest, bytes cap, bool *outTruncated, i32 needed)
{
    if(outTruncated)
        *outTruncated = needed < 0 || (bytes) needed >= cap;

    if(cap > 0 && needed < 0)
        dest[0] = '\0';
}

fn List_toString(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    ListData *x = self.pointer;
    if(!x || x == FREED) {
        i32 n = snprintf(dest, cap, "List(nullptr)");
        formatWrite(dest, cap, outTruncated, n);

        return;
    }

    i32 n = snprintf(dest, cap, "%s<%s>(count=%zu, capacity=%zu)",
                     List_kindName(self),
                     List_typeName(self),
                     List_count(self),
                     List_capacity(self));
    formatWrite(dest, cap, outTruncated, n);
}

fn List_toStringStruct(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    ListData *x = self.pointer;
    if(!x || x == FREED) {
        i32 n = snprintf(dest, cap, "List{nullptr}");
        formatWrite(dest, cap, outTruncated, n);

        return;
    }

    i32 n = snprintf(dest, cap,
                     "List{kind=%s, type=%s, stride=%zu, align=%zu, count=%zu, capacity=%zu, hash=0x%" PRIx64 "}",
                     List_kindName(self),
                     List_typeName(self),
                     List_stride(self),
                     List_alignment(self),
                     List_count(self),
                     List_capacity(self),
                     List_typeHash(self));
    formatWrite(dest, cap, outTruncated, n);
}
