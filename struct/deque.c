#include "vex.h"
#include <stdckdint.h>

#include "nio/mem.h"
#include "struct/deque.h"
#include "struct/exhaustion.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: Deque
 * ============================================================================
 * Polymorphic double-ended queue owned by Relational Engine (lifetime tier)
 * providing two arena-backed implementations behind one handle: ArrayDeque
 * (default circular buffer with geometric growth and O(1) indexed reads) and
 * LinkedDeque (32-byte doubly-linked nodes with pointer stability and
 * bidirectional indexed walks).
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: Deque (struct/deque.c)
 * ============================================================================
 * Double-ended queue supporting ArrayDeque (ring) and LinkedDeque (node chain).
 *
 * --CONSTANTS----------------------------
 * public   const u32 ARRAY_DEQUE_DEFAULT_CAPACITY  default array slots (16)
 *
 * --FIELDS-------------------------------
 * public   Collection    collection                embedded Collection, 1:1
 * public   DequeKind     kind                      concrete backing tag
 * public   MemoryArena  *arena                     borrows MemoryArena, 1:1
 * public   ElementLayout layout                    element layout metadata
 * private  DequeNode    *headNode                  owns linked chain front, 1:N
 * private  DequeNode    *tailNode                  borrows linked chain back, 1:1
 *
 * --CONSTRUCTORS-------------------------
 * public   ArrayDeque_newLayout(...)               circular array deque
 * public   LinkedDeque_newLayout(...)              doubly-linked node deque
 *
 * --FUNCTIONS----------------------------
 * public   ArrayDeque_isArrayDeque(...)            checks DEQUE_KIND_ARRAY
 * public   LinkedDeque_isLinkedDeque(...)          checks DEQUE_KIND_LINKED
 * public   Deque_addFirstBytes / addLastBytes      stride-checked front/back push
 * public   Deque_emplaceFirst / emplaceLast        zeroed slot front/back push
 * public   Deque_peekFirst / peekLast              front/back element pointers
 * public   Deque_peekFirstCopyOut / peekLastCopyOut stride-checked front/back copy
 * public   Deque_removeFirst / removeLast          removes front/back element
 * public   Deque_popFirstCopyOut / popLastCopyOut  copies out and removes
 * public   Deque_get / copyOut                     logical indexed read
 * public   Deque_clear / reserve / free            lifecycle operations
 * public   Deque_toString / toStringStruct         cold projections
 * private  arrayDequeGrow(...)                     linearizing ring growth
 *
 * --GETTERS------------------------------
 * public   Deque_count / size / length / capacity / isEmpty / stride / typeName
 * public   Deque_kind / kindName / arena / layout / exhaustionCount
 * private  DqNode_* / Dq_* / DqColl_*
 *
 * --SETTERS------------------------------
 * private  DqNode_set* / Dq_set* / DqColl_set*
 * ============================================================================
 */

;;GETTER
static inline DequeNode *DqNode_prev(const DequeNode *n)
{
    return (*n).prev;
}

;;GETTER
static inline DequeNode *DqNode_next(const DequeNode *n)
{
    return (*n).next;
}

;;SETTER
static inline fn DqNode_setPrev(DequeNode *n, DequeNode *prev)
{
    (*n).prev = prev;
}

;;SETTER
static inline fn DqNode_setNext(DequeNode *n, DequeNode *next)
{
    (*n).next = next;
}

;;SETTER
static inline fn DqNode_setPads(DequeNode *n)
{
    (*n).pad0 = 0;
    (*n).pad1 = 0;
}

;;GETTER
static inline DequeNode *Dq_headNode(const DequeData *d)
{
    return (*d).headNode;
}

;;GETTER
static inline DequeNode *Dq_tailNode(const DequeData *d)
{
    return (*d).tailNode;
}

;;GETTER
static inline DequeKind dq_kind(const DequeData *self)
{
    return (*self).kind;
}

;;GETTER
static inline MemoryArena *dq_arena(const DequeData *self)
{
    return (*self).arena;
}

;;GETTER
static inline ElementLayout dq_layout(const DequeData *self)
{
    return (*self).layout;
}

;;GETTER
static inline bytes dq_stride(const DequeData *self)
{
    return ElementLayout_stride((*self).layout);
}

;;SETTER
static inline fn Dq_setKind(DequeData *d, DequeKind kind)
{
    (*d).kind = kind;
}

;;SETTER
static inline fn Dq_setArena(DequeData *d, MemoryArena *arena)
{
    (*d).arena = arena;
}

;;SETTER
static inline fn Dq_setLayout(DequeData *d, ElementLayout layout)
{
    (*d).layout = layout;
}

;;SETTER
static inline fn Dq_setHeadNode(DequeData *d, DequeNode *node)
{
    (*d).headNode = node;
}

;;SETTER
static inline fn Dq_setTailNode(DequeData *d, DequeNode *node)
{
    (*d).tailNode = node;
}

;;GETTER
static inline u32 DqColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;GETTER
static inline u32 DqColl_capacity(const CollectionData *c)
{
    return (*c).capacity;
}

;;GETTER
static inline u32 DqColl_head(const CollectionData *c)
{
    return (*c).head;
}

;;GETTER
static inline u8 *DqColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn DqColl_setTypeId(CollectionData *c, u64 typeId)
{
    (*c).typeId = typeId;
}

;;SETTER
static inline fn DqColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn DqColl_setElementClass(CollectionData *c, u32 cls)
{
    (*c).elementClass = cls;
}

;;SETTER
static inline fn DqColl_setStride(CollectionData *c, u32 stride)
{
    (*c).stride = stride;
}

;;SETTER
static inline fn DqColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn DqColl_setHead(CollectionData *c, u32 head)
{
    (*c).head = head;
}

;;SETTER
static inline fn DqColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

;;SETTER
static inline fn DqColl_setExhaustionCount(CollectionData *c, u64 count)
{
    (*c).exhaustionCount = count;
}

;;SETTER
static inline fn DqColl_setExhaustionReported(CollectionData *c, bool rep)
{
    (*c).exhaustionReported = rep;
}

static inline u8 *dqNodeElem(DequeNode *node)
{
    return ((u8*) node) + sizeof(DequeNode);
}

static fn formatWrite(utf8 *dest, bytes cap, bool *outTruncated, i32 needed)
{
    if(outTruncated)
        *outTruncated = needed < 0 || (bytes) needed >= cap;

    if(cap > 0 && needed < 0)
        dest[0] = '\0';
}

static fn initDequeCollection(CollectionData *c, u64 typeId, bytes stride)
{
    DqColl_setTypeId(c, typeId);
    DqColl_setActiveCount(c, 0);
    DqColl_setElementClass(c, 0);
    DqColl_setStride(c, (u32) stride);
    DqColl_setCapacity(c, 0);
    DqColl_setHead(c, 0);
    DqColl_setData(c, nullptr);
    DqColl_setExhaustionCount(c, 0);
    DqColl_setExhaustionReported(c, false);
}

static bool arrayDequeGrow(DequeData *self, bytes minCapacity)
{
    CollectionData *c = (CollectionData*) self;
    u32 oldCap = DqColl_capacity(c);
    bytes newCap = oldCap == 0 ? ARRAY_DEQUE_DEFAULT_CAPACITY : (bytes) oldCap;

    while(newCap < minCapacity) {
        if(newCap > ((bytes) UINT32_MAX >> 1u)) {
            if(minCapacity <= (bytes) UINT32_MAX) {
                newCap = minCapacity;
                break;
            }

            return collection_reportExhaustion(c, 0);
        }

        newCap <<= 1u;
    }

    if(newCap > (bytes) UINT32_MAX)
        return collection_reportExhaustion(c, 0);

    bytes stride = dq_stride(self);
    bytes allocBytes = 0;

    if(ckd_mul(&allocBytes, newCap, stride))
        return collection_reportExhaustion(c, 0);

    MemoryArena *arena = dq_arena(self);
    u8 *newBuf = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, arena, allocBytes);

    if(!newBuf)
        return collection_reportExhaustion(c, allocBytes);

    u8 *oldBuf = DqColl_data(c);
    u32 active = DqColl_activeCount(c);
    u32 head = DqColl_head(c);

    if(oldBuf && active > 0 && oldCap > 0) {
        u32 firstChunk = oldCap - head;

        if(firstChunk > active)
            firstChunk = active;

        memcpy(newBuf, oldBuf + ((bytes) head * stride), (bytes) firstChunk * stride);
        u32 remain = active - firstChunk;

        if(remain > 0) {
            memcpy(newBuf + ((bytes) firstChunk * stride), oldBuf,
                   (bytes) remain * stride);
        }
    }

    if(oldBuf)
        MemoryArena_free(arena, oldBuf);

    DqColl_setData(c, newBuf);
    DqColl_setCapacity(c, (u32) newCap);
    DqColl_setHead(c, 0);

    return true;
}

;;CONSTRUCTOR
Deque ArrayDeque_newLayout(ElementLayout layout, bytes initialCapacity, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("ArrayDeque: invalid layout for '%s'", ElementLayout_typeName(layout));

        return Deque_zero();
    }

    if(initialCapacity > (bytes) UINT32_MAX) {
        THROW("ArrayDeque: initial capacity %zu overflows u32", initialCapacity);

        return Deque_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Deque_zero();

    bytes stride = ElementLayout_stride(layout);
    bytes cap = initialCapacity;
    bytes allocBytes = 0;

    if(cap > 0 && ckd_mul(&allocBytes, cap, stride)) {
        THROW("ArrayDeque: initial allocation overflow");

        return Deque_zero();
    }

    DequeData *d = (DequeData*) Memory_alloc(TYPE_ARRAY_DEQUE, targetArena, sizeof(DequeData));

    if(!d)
        return Deque_zero();

    CollectionData *c = (CollectionData*) d;
    initDequeCollection(c, TYPE_ARRAY_DEQUE, stride);
    Dq_setKind(d, DEQUE_KIND_ARRAY);
    Dq_setArena(d, targetArena);
    Dq_setLayout(d, layout);
    Dq_setHeadNode(d, nullptr);
    Dq_setTailNode(d, nullptr);

    if(cap > 0) {
        u8 *buf = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, targetArena, allocBytes);

        if(!buf) {
            MemoryArena_free(targetArena, d);

            return Deque_zero();
        }

        DqColl_setData(c, buf);
        DqColl_setCapacity(c, (u32) cap);
    }

    Deque out;
    out.id = TYPE_ARRAY_DEQUE;
    out.pointer = d;

    return out;
}

;;CONSTRUCTOR
Deque LinkedDeque_newLayout(ElementLayout layout, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("LinkedDeque: invalid layout for '%s'", ElementLayout_typeName(layout));

        return Deque_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Deque_zero();

    DequeData *d = (DequeData*) Memory_alloc(TYPE_LINKED_DEQUE, targetArena, sizeof(DequeData));

    if(!d)
        return Deque_zero();

    CollectionData *c = (CollectionData*) d;
    initDequeCollection(c, TYPE_LINKED_DEQUE, ElementLayout_stride(layout));
    Dq_setKind(d, DEQUE_KIND_LINKED);
    Dq_setArena(d, targetArena);
    Dq_setLayout(d, layout);
    Dq_setHeadNode(d, nullptr);
    Dq_setTailNode(d, nullptr);

    Deque out;
    out.id = TYPE_LINKED_DEQUE;
    out.pointer = d;

    return out;
}

bool ArrayDeque_isArrayDeque(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return dq_kind(self) == DEQUE_KIND_ARRAY;
}

bool LinkedDeque_isLinkedDeque(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return dq_kind(self) == DEQUE_KIND_LINKED;
}

any Deque_emplaceFirst(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    CollectionData *c = (CollectionData*) self;
    bytes stride = dq_stride(self);
    u32 active = DqColl_activeCount(c);

    if(active == UINT32_MAX) {
        (discard) collection_reportExhaustion(c, 0);

        return nullptr;
    }

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);

        if(active >= cap) {
            if(!arrayDequeGrow(self, (bytes) active + 1u))
                return nullptr;

            cap = DqColl_capacity(c);
        }

        u32 head = DqColl_head(c);
        u32 newHead = head == 0 ? (cap - 1u) : (head - 1u);
        u8 *slot = DqColl_data(c) + ((bytes) newHead * stride);
        memset(slot, 0, stride);
        DqColl_setHead(c, newHead);
        DqColl_setActiveCount(c, active + 1u);

        return slot;
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        bytes nodeBytes = sizeof(DequeNode) + stride;
        DequeNode *node = (DequeNode*) Memory_alloc(TYPE_LINKED_NODE, dq_arena(self), nodeBytes);

        if(!node) {
            (discard) collection_reportExhaustion(c, nodeBytes);

            return nullptr;
        }

        DequeNode *oldHead = Dq_headNode(self);
        DqNode_setPrev(node, nullptr);
        DqNode_setNext(node, oldHead);
        DqNode_setPads(node);
        u8 *elem = dqNodeElem(node);
        memset(elem, 0, stride);

        if(oldHead)
            DqNode_setPrev(oldHead, node);
        else
            Dq_setTailNode(self, node);

        Dq_setHeadNode(self, node);
        DqColl_setActiveCount(c, active + 1u);

        return elem;
    }

    return nullptr;
}

any Deque_emplaceLast(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    CollectionData *c = (CollectionData*) self;
    bytes stride = dq_stride(self);
    u32 active = DqColl_activeCount(c);

    if(active == UINT32_MAX) {
        (discard) collection_reportExhaustion(c, 0);

        return nullptr;
    }

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);

        if(active >= cap) {
            if(!arrayDequeGrow(self, (bytes) active + 1u))
                return nullptr;

            cap = DqColl_capacity(c);
        }

        bytes phys = ((bytes) DqColl_head(c) + (bytes) active) % (bytes) cap;
        u8 *slot = DqColl_data(c) + (phys * stride);
        memset(slot, 0, stride);
        DqColl_setActiveCount(c, active + 1u);

        return slot;
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        bytes nodeBytes = sizeof(DequeNode) + stride;
        DequeNode *node = (DequeNode*) Memory_alloc(TYPE_LINKED_NODE, dq_arena(self), nodeBytes);

        if(!node) {
            (discard) collection_reportExhaustion(c, nodeBytes);

            return nullptr;
        }

        DequeNode *oldTail = Dq_tailNode(self);
        DqNode_setPrev(node, oldTail);
        DqNode_setNext(node, nullptr);
        DqNode_setPads(node);
        u8 *elem = dqNodeElem(node);
        memset(elem, 0, stride);

        if(oldTail)
            DqNode_setNext(oldTail, node);
        else
            Dq_setHeadNode(self, node);

        Dq_setTailNode(self, node);
        DqColl_setActiveCount(c, active + 1u);

        return elem;
    }

    return nullptr;
}

bool Deque_addFirstBytes(Deque selfHandle, const_any elem, bytes elemBytes)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED || !elem)
        return false;

    if(elemBytes != dq_stride(self)) {
        THROW("Deque_addFirst: width %zu does not match '%s' stride %zu",
              elemBytes, ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    any slot = Deque_emplaceFirst(selfHandle);

    if(!slot)
        return false;

    memcpy(slot, elem, elemBytes);

    return true;
}

bool Deque_addLastBytes(Deque selfHandle, const_any elem, bytes elemBytes)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED || !elem)
        return false;

    if(elemBytes != dq_stride(self)) {
        THROW("Deque_addLast: width %zu does not match '%s' stride %zu",
              elemBytes, ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    any slot = Deque_emplaceLast(selfHandle);

    if(!slot)
        return false;

    memcpy(slot, elem, elemBytes);

    return true;
}

;;HOTCODE
any Deque_peekFirst(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    const CollectionData *c = (const CollectionData*) self;

    if(DqColl_activeCount(c) == 0)
        return nullptr;

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u8 *buf = DqColl_data(c);

        if(!buf)
            return nullptr;

        return buf + ((bytes) DqColl_head(c) * dq_stride(self));
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        DequeNode *head = Dq_headNode(self);

        if(!head)
            return nullptr;

        return dqNodeElem(head);
    }

    return nullptr;
}

;;HOTCODE
any Deque_peekLast(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    const CollectionData *c = (const CollectionData*) self;
    u32 active = DqColl_activeCount(c);

    if(active == 0)
        return nullptr;

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);
        u8 *buf = DqColl_data(c);

        if(!buf || cap == 0)
            return nullptr;

        bytes phys = ((bytes) DqColl_head(c) + (bytes) active - 1u) % (bytes) cap;

        return buf + (phys * dq_stride(self));
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        DequeNode *tail = Dq_tailNode(self);

        if(!tail)
            return nullptr;

        return dqNodeElem(tail);
    }

    return nullptr;
}

bool Deque_peekFirstCopyOut(Deque selfHandle, any dest, bytes elemBytes, string typeName)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED || !dest)
        return false;

    if(elemBytes != dq_stride(self)) {
        THROW("Deque_peekFirstAs: width %zu for '%s' does not match '%s' stride %zu",
              elemBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    any slot = Deque_peekFirst(selfHandle);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

bool Deque_peekLastCopyOut(Deque selfHandle, any dest, bytes elemBytes, string typeName)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED || !dest)
        return false;

    if(elemBytes != dq_stride(self)) {
        THROW("Deque_peekLastAs: width %zu for '%s' does not match '%s' stride %zu",
              elemBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    any slot = Deque_peekLast(selfHandle);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

bool Deque_popFirstCopyOut(Deque selfHandle, any dest, bytes elemBytes, string typeName)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    if(dest && elemBytes != dq_stride(self)) {
        THROW("Deque_popFirstAs: width %zu for '%s' does not match '%s' stride %zu",
              elemBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    CollectionData *c = (CollectionData*) self;
    u32 active = DqColl_activeCount(c);

    if(active == 0)
        return false;

    bytes stride = dq_stride(self);

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);
        u32 head = DqColl_head(c);
        u8 *buf = DqColl_data(c);

        if(!buf || cap == 0)
            return false;

        if(dest)
            memcpy(dest, buf + ((bytes) head * stride), stride);

        u32 nextHead = head + 1u;

        if(nextHead >= cap)
            nextHead = 0;

        DqColl_setHead(c, active == 1u ? 0u : nextHead);
        DqColl_setActiveCount(c, active - 1u);

        return true;
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        DequeNode *head = Dq_headNode(self);

        if(!head)
            return false;

        if(dest)
            memcpy(dest, dqNodeElem(head), stride);

        DequeNode *next = DqNode_next(head);
        Dq_setHeadNode(self, next);

        if(next)
            DqNode_setPrev(next, nullptr);
        else
            Dq_setTailNode(self, nullptr);

        DqColl_setActiveCount(c, active - 1u);
        MemoryArena_free(dq_arena(self), head);

        return true;
    }

    return false;
}

bool Deque_popLastCopyOut(Deque selfHandle, any dest, bytes elemBytes, string typeName)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    if(dest && elemBytes != dq_stride(self)) {
        THROW("Deque_popLastAs: width %zu for '%s' does not match '%s' stride %zu",
              elemBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    CollectionData *c = (CollectionData*) self;
    u32 active = DqColl_activeCount(c);

    if(active == 0)
        return false;

    bytes stride = dq_stride(self);

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);
        u8 *buf = DqColl_data(c);

        if(!buf || cap == 0)
            return false;

        bytes phys = ((bytes) DqColl_head(c) + (bytes) active - 1u) % (bytes) cap;

        if(dest)
            memcpy(dest, buf + (phys * stride), stride);

        DqColl_setActiveCount(c, active - 1u);

        if(active == 1u)
            DqColl_setHead(c, 0);

        return true;
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        DequeNode *tail = Dq_tailNode(self);

        if(!tail)
            return false;

        if(dest)
            memcpy(dest, dqNodeElem(tail), stride);

        DequeNode *prev = DqNode_prev(tail);
        Dq_setTailNode(self, prev);

        if(prev)
            DqNode_setNext(prev, nullptr);
        else
            Dq_setHeadNode(self, nullptr);

        DqColl_setActiveCount(c, active - 1u);
        MemoryArena_free(dq_arena(self), tail);

        return true;
    }

    return false;
}

bool Deque_removeFirst(Deque selfHandle)
{
    return Deque_popFirstCopyOut(selfHandle, nullptr, 0, nullptr);
}

bool Deque_removeLast(Deque selfHandle)
{
    return Deque_popLastCopyOut(selfHandle, nullptr, 0, nullptr);
}

;;HOTCODE
any Deque_get(Deque selfHandle, bytes index)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    const CollectionData *c = (const CollectionData*) self;
    u32 active = DqColl_activeCount(c);

    if(index >= (bytes) active)
        return nullptr;

    if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u32 cap = DqColl_capacity(c);
        u8 *buf = DqColl_data(c);

        if(!buf || cap == 0)
            return nullptr;

        bytes phys = ((bytes) DqColl_head(c) + index) % (bytes) cap;

        return buf + (phys * dq_stride(self));
    }

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        DequeNode *cur = nullptr;

        if(index <= ((bytes) active >> 1u)) {
            cur = Dq_headNode(self);
            bytes i = 0;

            while(cur && i < index) {
                cur = DqNode_next(cur);
                i++;
            }
        } else {
            cur = Dq_tailNode(self);
            bytes steps = (bytes) active - 1u - index;

            while(cur && steps > 0) {
                cur = DqNode_prev(cur);
                steps--;
            }
        }

        if(!cur)
            return nullptr;

        return dqNodeElem(cur);
    }

    return nullptr;
}

bool Deque_copyOut(Deque selfHandle, bytes index, any dest, bytes elemBytes, string typeName)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED || !dest)
        return false;

    if(elemBytes != dq_stride(self)) {
        THROW("Deque_getAs: width %zu for '%s' does not match '%s' stride %zu",
              elemBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(dq_layout(self)), dq_stride(self));

        return false;
    }

    any slot = Deque_get(selfHandle, index);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

fn Deque_clear(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    CollectionData *c = (CollectionData*) self;

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        MemoryArena *arena = dq_arena(self);
        DequeNode *cur = Dq_headNode(self);

        while(cur) {
            DequeNode *next = DqNode_next(cur);
            MemoryArena_free(arena, cur);
            cur = next;
        }

        Dq_setHeadNode(self, nullptr);
        Dq_setTailNode(self, nullptr);
    }

    DqColl_setActiveCount(c, 0);
    DqColl_setHead(c, 0);
}

bool Deque_reserve(Deque selfHandle, bytes minCapacity)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    if(dq_kind(self) == DEQUE_KIND_LINKED)
        return true;

    if(dq_kind(self) != DEQUE_KIND_ARRAY)
        return false;

    CollectionData *c = (CollectionData*) self;

    if(minCapacity <= (bytes) DqColl_capacity(c))
        return true;

    return arrayDequeGrow(self, minCapacity);
}

;;DECONSTRUCT
fn Deque_releaseBacking(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    MemoryArena *arena = dq_arena(self);
    CollectionData *c = (CollectionData*) self;

    if(dq_kind(self) == DEQUE_KIND_LINKED) {
        Deque_clear(selfHandle);
    } else if(dq_kind(self) == DEQUE_KIND_ARRAY) {
        u8 *buf = DqColl_data(c);

        if(buf) {
            MemoryArena_free(arena, buf);
            DqColl_setData(c, nullptr);
        }
    }
}

bytes Deque_count(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return (bytes) DqColl_activeCount((const CollectionData*) self);
}

bytes Deque_size(Deque selfHandle)
{
    return Deque_count(selfHandle);
}

bytes Deque_length(Deque selfHandle)
{
    return Deque_count(selfHandle);
}

bytes Deque_capacity(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    if(dq_kind(self) == DEQUE_KIND_LINKED)
        return Deque_count(selfHandle);

    return (bytes) DqColl_capacity((const CollectionData*) self);
}

bool Deque_isEmpty(Deque selfHandle)
{
    return Deque_count(selfHandle) == 0;
}

bytes Deque_stride(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return dq_stride(self);
}

string Deque_typeName(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return "nullptr";

    return ElementLayout_typeName(dq_layout(self));
}

;;GETTER
DequeKind Deque_kind(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return DEQUE_KIND_UNKNOWN;

    return (*self).kind;
}

string Deque_kindName(Deque selfHandle)
{
    DequeKind k = Deque_kind(selfHandle);

    if(k == DEQUE_KIND_ARRAY)
        return "ArrayDeque";

    if(k == DEQUE_KIND_LINKED)
        return "LinkedDeque";

    return "UnknownDeque";
}

;;GETTER
MemoryArena *Deque_arena(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return (*self).arena;
}

;;GETTER
ElementLayout Deque_layout(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return ElementLayout_make(0, 0, nullptr);

    return (*self).layout;
}

;;TEST
u64 Deque_exhaustionCount(Deque selfHandle)
{
    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return collection_exhaustionCount((const CollectionData*) self);
}

fn Deque_toString(Deque selfHandle, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED) {
        i32 needed = snprintf(dest, cap, "Deque(nullptr)");
        formatWrite(dest, cap, outTruncated, needed);

        return;
    }

    i32 needed = snprintf(dest, cap, "%s<%s>(count=%zu, capacity=%zu)",
                          Deque_kindName(selfHandle),
                          Deque_typeName(selfHandle),
                          Deque_count(selfHandle),
                          Deque_capacity(selfHandle));
    formatWrite(dest, cap, outTruncated, needed);
}

fn Deque_toStringStruct(Deque selfHandle, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    DequeData *self = selfHandle.pointer;
    if(!self || self == FREED) {
        i32 needed = snprintf(dest, cap, "Deque{nullptr}");
        formatWrite(dest, cap, outTruncated, needed);

        return;
    }

    i32 needed = snprintf(dest, cap,
                          "Deque{kind=%s, type=%s, stride=%zu, count=%zu, capacity=%zu, exhausted=%llu}",
                          Deque_kindName(selfHandle),
                          Deque_typeName(selfHandle),
                          Deque_stride(selfHandle),
                          Deque_count(selfHandle),
                          Deque_capacity(selfHandle),
                          (u64) Deque_exhaustionCount(selfHandle));
    formatWrite(dest, cap, outTruncated, needed);
}
