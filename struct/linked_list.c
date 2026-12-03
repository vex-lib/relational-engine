#include "vex.h"
#include <stdckdint.h>

#include "atomic/atomic.h"
#include "nio/mem.h"
#include "struct/exhaustion.h"
#include "struct/linked_list.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: LinkedList
 * ============================================================================
 * Doubly-linked arena-backed implementation of the polymorphic List interface
 * owned by Relational Engine (lifetime tier). Each node allocates a 32-byte
 * LinkedListNode header followed immediately by ElementLayout.stride payload
 * bytes inside a single MemoryArena allocation, preserving the 32-byte
 * alignment floor for every payload and guaranteeing stable element addresses
 * across insertions and removals. Indexed walks traverse from whichever end
 * (head or tail) is closer.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: LinkedList (struct/linked_list.c)
 * ============================================================================
 * Doubly-linked List backing with O(1) head/tail operations and stable pointers.
 *
 * --FIELDS-------------------------------
 * public   ListData        base            embedded polymorphic List, 1:1
 * private  LinkedListNode *head            owns LinkedListNode chain, 1:N
 * private  LinkedListNode *tail            borrows tail LinkedListNode, 1:1
 *
 * --CONSTRUCTORS-------------------------
 * public   LinkedList_newLayout(...)       allocates LinkedListData in arena
 *
 * --FUNCTIONS----------------------------
 * public   LinkedList_isLinkedList(...)    kind check against LIST_KIND_LINKED
 * public   LinkedList_get(...)             bidirectional indexed node lookup
 * public   LinkedList_peekFirst(...)       O(1) pointer to head payload
 * public   LinkedList_peekLast(...)        O(1) pointer to tail payload
 * public   LinkedList_emplaceFirst(...)    O(1) prepend zeroed node
 * public   LinkedList_emplaceLast(...)     O(1) append zeroed node
 * public   LinkedList_addFirstBytes(...)   O(1) stride-checked prepend
 * public   LinkedList_addLastBytes(...)    O(1) stride-checked append
 * public   LinkedList_setBytes(...)        stride-checked overwrite at index
 * public   LinkedList_insertBytes(...)     stride-checked insert at index
 * public   LinkedList_removeFirst(...)     O(1) unlink and free head node
 * public   LinkedList_removeLast(...)      O(1) unlink and free tail node
 * public   LinkedList_remove(...)          unlink and free node at index
 * public   LinkedList_clear(...)           frees all nodes, keeps handle live
 * public   LinkedList_toString(...)        cold value projection
 * public   LinkedList_toStringStruct(...)  cold structure projection
 * private  linkedListOps(...)              lazy thread-safe vtable singleton
 * private  nodeAlloc(...)                  allocates zeroed node + payload
 * private  nodePayload(...)                returns payload pointer past header
 * private  nodeAt(...)                     bidirectional index traversal
 * private  unlinkNode(...)                 unlinks and frees one node
 * private  linkedListReserve(...)          no-op reserve callback
 * private  linkedListCount(...)            vtable count callback
 * private  linkedListReleaseBacking(...)   vtable backing release callback
 *
 * --GETTERS------------------------------
 * private  llNode_prev(...)                reads LinkedListNode.prev
 * private  llNode_next(...)                reads LinkedListNode.next
 * private  ll_head(...)                    reads LinkedListData.head
 * private  ll_tail(...)                    reads LinkedListData.tail
 * private  llColl_activeCount(...)         reads CollectionData.activeCount
 *
 * --SETTERS------------------------------
 * private  llNode_setPrev(...)             writes LinkedListNode.prev
 * private  llNode_setNext(...)             writes LinkedListNode.next
 * private  ll_setHead(...)                 writes LinkedListData.head
 * private  ll_setTail(...)                 writes LinkedListData.tail
 * private  llColl_setActiveCount(...)      writes CollectionData.activeCount
 * private  llColl_setCapacity(...)         writes CollectionData.capacity
 * ============================================================================
 */

static ListOps s_linkedListOps;
static SpinLock s_linkedListOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_linkedListOpsReady = false;

;;GETTER
static inline LinkedListNode *llNode_prev(const LinkedListNode *node)
{
    return (*node).prev;
}

;;SETTER
static inline fn llNode_setPrev(LinkedListNode *node, LinkedListNode *prev)
{
    (*node).prev = prev;
}

;;GETTER
static inline LinkedListNode *llNode_next(const LinkedListNode *node)
{
    return (*node).next;
}

;;SETTER
static inline fn llNode_setNext(LinkedListNode *node, LinkedListNode *next)
{
    (*node).next = next;
}

;;GETTER
static inline LinkedListNode *ll_head(const LinkedListData *ll)
{
    return (*ll).head;
}

;;SETTER
static inline fn ll_setHead(LinkedListData *ll, LinkedListNode *head)
{
    (*ll).head = head;
}

;;GETTER
static inline LinkedListNode *ll_tail(const LinkedListData *ll)
{
    return (*ll).tail;
}

;;SETTER
static inline fn ll_setTail(LinkedListData *ll, LinkedListNode *tail)
{
    (*ll).tail = tail;
}

;;GETTER
static inline u32 llColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;SETTER
static inline fn llColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn llColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;GETTER
static inline CollectionData *llList_base(ListData *x)
{
    return &(*x).base;
}

;;GETTER
static inline const CollectionData *llList_baseConst(const ListData *x)
{
    return &(*x).base;
}

;;GETTER
static inline const ListOps *llList_ops(const ListData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *llList_arena(const ListData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout llList_layout(const ListData *x)
{
    return (*x).layout;
}

;;GETTER
static inline ListKind llOps_kind(const ListOps *ops)
{
    return (*ops).kind;
}

;;GETTER
static inline ListData *llObj_base(LinkedListData *obj)
{
    return &(*obj).base;
}

;;GETTER
static inline const ListData *llObj_baseConst(const LinkedListData *obj)
{
    return &(*obj).base;
}

static bool linkedListIsKind(const ListData *self)
{
    if(!self)
        return false;

    const ListOps *ops = llList_ops(self);

    if(!ops)
        return false;

    return llOps_kind(ops) == LIST_KIND_LINKED;
}

static inline any nodePayload(LinkedListNode *node)
{
    if(!node)
        return nullptr;

    return ((u8*) node) + sizeof(LinkedListNode);
}

static LinkedListNode *nodeAlloc(ListData *self)
{
    CollectionData *c = llList_base(self);
    bytes active = (bytes) llColl_activeCount(c);

    if(active >= (bytes) UINT32_MAX) {
        (discard) collection_reportExhaustion(c, active + 1u);

        return nullptr;
    }

    bytes stride = ElementLayout_stride(llList_layout(self));
    bytes totalBytes = 0;

    if(ckd_add(&totalBytes, sizeof(LinkedListNode), stride)) {
        (discard) collection_reportExhaustion(c, SIZE_MAX);

        return nullptr;
    }

    MemoryArena *arena = llList_arena(self);
    LinkedListNode *node = (LinkedListNode*) Memory_alloc(TYPE_LINKED_LIST_NODE, arena, totalBytes);

    if(!node) {
        (discard) collection_reportExhaustion(c, totalBytes);

        return nullptr;
    }

    memset(node, 0, totalBytes);

    return node;
}

static LinkedListNode *nodeAt(const LinkedListData *ll, bytes index)
{
    bytes count = (bytes) llColl_activeCount(llList_baseConst(llObj_baseConst(ll)));

    if(index >= count)
        return nullptr;

    if(index <= (count / 2u)) {
        LinkedListNode *cur = ll_head(ll);

        for(bytes i = 0; i < index && cur; i++)
            cur = llNode_next(cur);

        return cur;
    }

    LinkedListNode *cur = ll_tail(ll);
    bytes steps = count - 1u - index;

    for(bytes i = 0; i < steps && cur; i++)
        cur = llNode_prev(cur);

    return cur;
}

static fn unlinkNode(LinkedListData *ll, LinkedListNode *node)
{
    LinkedListNode *prev = llNode_prev(node);
    LinkedListNode *next = llNode_next(node);

    if(prev) {
        llNode_setNext(prev, next);
    } else {
        ll_setHead(ll, next);
    }

    if(next) {
        llNode_setPrev(next, prev);
    } else {
        ll_setTail(ll, prev);
    }

    CollectionData *c = llList_base(llObj_base(ll));
    u32 active = llColl_activeCount(c);

    if(active > 0) {
        u32 nextCount = active - 1u;
        llColl_setActiveCount(c, nextCount);
        llColl_setCapacity(c, nextCount);
    }

    (discard) MemoryArena_free(llList_arena(llObj_baseConst(ll)), node);
}

;;HOTCODE
static any linkedListGet(const ListData *self, bytes index)
{
    if(!linkedListIsKind(self))
        return nullptr;

    LinkedListNode *node = nodeAt((const LinkedListData*) self, index);

    return nodePayload(node);
}

static any linkedListEmplaceFirst(ListData *self)
{
    if(!linkedListIsKind(self))
        return nullptr;

    LinkedListNode *node = nodeAlloc(self);

    if(!node)
        return nullptr;

    LinkedListData *ll = (LinkedListData*) self;
    LinkedListNode *oldHead = ll_head(ll);

    llNode_setPrev(node, nullptr);
    llNode_setNext(node, oldHead);

    if(oldHead) {
        llNode_setPrev(oldHead, node);
    } else {
        ll_setTail(ll, node);
    }

    ll_setHead(ll, node);

    CollectionData *c = llList_base(self);
    u32 nextCount = llColl_activeCount(c) + 1u;
    llColl_setActiveCount(c, nextCount);
    llColl_setCapacity(c, nextCount);

    return nodePayload(node);
}

static any linkedListEmplaceLast(ListData *self)
{
    if(!linkedListIsKind(self))
        return nullptr;

    LinkedListNode *node = nodeAlloc(self);

    if(!node)
        return nullptr;

    LinkedListData *ll = (LinkedListData*) self;
    LinkedListNode *oldTail = ll_tail(ll);

    llNode_setPrev(node, oldTail);
    llNode_setNext(node, nullptr);

    if(oldTail) {
        llNode_setNext(oldTail, node);
    } else {
        ll_setHead(ll, node);
    }

    ll_setTail(ll, node);

    CollectionData *c = llList_base(self);
    u32 nextCount = llColl_activeCount(c) + 1u;
    llColl_setActiveCount(c, nextCount);
    llColl_setCapacity(c, nextCount);

    return nodePayload(node);
}

static bool linkedListAddFirstBytes(ListData *self, const_any src, bytes elemBytes)
{
    if(!linkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(llList_layout(self));

    if(elemBytes != stride) {
        THROW("LinkedList_addFirst: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(llList_layout(self)),
              stride);

        return false;
    }

    any slot = linkedListEmplaceFirst(self);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool linkedListAddLastBytes(ListData *self, const_any src, bytes elemBytes)
{
    if(!linkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(llList_layout(self));

    if(elemBytes != stride) {
        THROW("LinkedList_addLast: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(llList_layout(self)),
              stride);

        return false;
    }

    any slot = linkedListEmplaceLast(self);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool linkedListSetBytes(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!linkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(llList_layout(self));

    if(elemBytes != stride) {
        THROW("LinkedList_set: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(llList_layout(self)),
              stride);

        return false;
    }

    any slot = linkedListGet(self, index);

    if(!slot)
        return false;

    memcpy(slot, src, stride);

    return true;
}

static bool linkedListInsertBytes(ListData *self, bytes index, const_any src, bytes elemBytes)
{
    if(!linkedListIsKind(self) || !src)
        return false;

    bytes stride = ElementLayout_stride(llList_layout(self));

    if(elemBytes != stride) {
        THROW("LinkedList_insert: value width %zu does not match '%s' stride %zu",
              elemBytes,
              ElementLayout_typeName(llList_layout(self)),
              stride);

        return false;
    }

    bytes active = (bytes) llColl_activeCount(llList_base(self));

    if(index > active)
        return false;

    if(index == 0)
        return linkedListAddFirstBytes(self, src, elemBytes);

    if(index == active)
        return linkedListAddLastBytes(self, src, elemBytes);

    LinkedListData *ll = (LinkedListData*) self;
    LinkedListNode *target = nodeAt(ll, index);

    if(!target)
        return false;

    LinkedListNode *node = nodeAlloc(self);

    if(!node)
        return false;

    LinkedListNode *prev = llNode_prev(target);
    llNode_setPrev(node, prev);
    llNode_setNext(node, target);
    llNode_setPrev(target, node);

    if(prev) {
        llNode_setNext(prev, node);
    } else {
        ll_setHead(ll, node);
    }

    memcpy(nodePayload(node), src, stride);

    CollectionData *c = llList_base(self);
    u32 nextCount = (u32) (active + 1u);
    llColl_setActiveCount(c, nextCount);
    llColl_setCapacity(c, nextCount);

    return true;
}

static bool linkedListRemove(ListData *self, bytes index)
{
    if(!linkedListIsKind(self))
        return false;

    LinkedListData *ll = (LinkedListData*) self;
    LinkedListNode *node = nodeAt(ll, index);

    if(!node)
        return false;

    unlinkNode(ll, node);

    return true;
}

static fn linkedListClear(ListData *self)
{
    if(!linkedListIsKind(self))
        return;

    LinkedListData *ll = (LinkedListData*) self;
    MemoryArena *arena = llList_arena(self);
    LinkedListNode *cur = ll_head(ll);

    while(cur) {
        LinkedListNode *next = llNode_next(cur);
        (discard) MemoryArena_free(arena, cur);
        cur = next;
    }

    ll_setHead(ll, nullptr);
    ll_setTail(ll, nullptr);

    CollectionData *c = llList_base(self);
    llColl_setActiveCount(c, 0);
    llColl_setCapacity(c, 0);
}

static bool linkedListReserve(ListData *self, bytes minCapacity)
{
    (discard) minCapacity;

    return linkedListIsKind(self);
}

static bytes linkedListCount(const ListData *self)
{
    if(!self)
        return 0;

    return (bytes) llColl_activeCount(llList_baseConst(self));
}

static const ListOps *linkedListOps()
{
    if(atomic_load_explicit(&s_linkedListOpsReady, memory_order_acquire))
        return &s_linkedListOps;

    SpinLock_lock(&s_linkedListOpsLock);

    if(!atomic_load_explicit(&s_linkedListOpsReady, memory_order_relaxed)) {
        ListOps_setKind(&s_linkedListOps, LIST_KIND_LINKED);
        ListOps_setKindName(&s_linkedListOps, "LinkedList");
        ListOps_setGet(&s_linkedListOps, linkedListGet);
        ListOps_setSetBytes(&s_linkedListOps, linkedListSetBytes);
        ListOps_setEmplace(&s_linkedListOps, linkedListEmplaceLast);
        ListOps_setAddBytes(&s_linkedListOps, linkedListAddLastBytes);
        ListOps_setInsertBytes(&s_linkedListOps, linkedListInsertBytes);
        ListOps_setRemoveAt(&s_linkedListOps, linkedListRemove);
        ListOps_setClear(&s_linkedListOps, linkedListClear);
        ListOps_setReserve(&s_linkedListOps, linkedListReserve);
        ListOps_setCount(&s_linkedListOps, linkedListCount);
        ListOps_setCapacity(&s_linkedListOps, linkedListCount);
        ListOps_setDestroy(&s_linkedListOps, linkedListClear);
        atomic_store_explicit(&s_linkedListOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_linkedListOpsLock);

    return &s_linkedListOps;
}

;;CONSTRUCTOR
List LinkedList_newLayout(ElementLayout layout, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("LinkedList: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return List_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return List_zero();

    LinkedListData *obj = (LinkedListData*) Memory_alloc(TYPE_LINKED_LIST, targetArena, sizeof(LinkedListData));

    if(!obj) {
        (discard) Struct_reportConstructionExhaustion("LinkedList", sizeof(LinkedListData));

        return List_zero();
    }

    ListData *list = llObj_base(obj);

    if(!List_initBase(list, TYPE_LINKED_LIST, linkedListOps(), layout, targetArena)) {
        (discard) MemoryArena_free(targetArena, obj);

        return List_zero();
    }

    ll_setHead(obj, nullptr);
    ll_setTail(obj, nullptr);

    List out;
    out.id = TYPE_LINKED_LIST;
    out.pointer = list;

    return out;
}

bool LinkedList_isLinkedList(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListIsKind(x);
}

;;HOTCODE
any LinkedList_get(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return linkedListGet(x, index);
}

;;HOTCODE
any LinkedList_peekFirst(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !linkedListIsKind(x))
        return nullptr;

    return nodePayload(ll_head((const LinkedListData*) x));
}

;;HOTCODE
any LinkedList_peekLast(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !linkedListIsKind(x))
        return nullptr;

    return nodePayload(ll_tail((const LinkedListData*) x));
}

any LinkedList_emplaceFirst(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return linkedListEmplaceFirst(x);
}

any LinkedList_emplaceLast(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return linkedListEmplaceLast(x);
}

bool LinkedList_addFirstBytes(List self, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListAddFirstBytes(x, src, elemBytes);
}

bool LinkedList_addLastBytes(List self, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListAddLastBytes(x, src, elemBytes);
}

bool LinkedList_setBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListSetBytes(x, index, src, elemBytes);
}

bool LinkedList_insertBytes(List self, bytes index, const_any src, bytes elemBytes)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListInsertBytes(x, index, src, elemBytes);
}

bool LinkedList_removeFirst(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !linkedListIsKind(x))
        return false;

    LinkedListData *ll = (LinkedListData*) x;
    LinkedListNode *head = ll_head(ll);

    if(!head)
        return false;

    unlinkNode(ll, head);

    return true;
}

bool LinkedList_removeLast(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED || !linkedListIsKind(x))
        return false;

    LinkedListData *ll = (LinkedListData*) x;
    LinkedListNode *tail = ll_tail(ll);

    if(!tail)
        return false;

    unlinkNode(ll, tail);

    return true;
}

bool LinkedList_remove(List self, bytes index)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return false;

    return linkedListRemove(x, index);
}

fn LinkedList_clear(List self)
{
    ListData *x = self.pointer;
    if(!x || x == FREED)
        return;

    linkedListClear(x);
}

fn LinkedList_toString(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toString(self, dest, cap, outTruncated);
}

fn LinkedList_toStringStruct(List self, utf8 *dest, bytes cap, bool *outTruncated)
{
    List_toStringStruct(self, dest, cap, outTruncated);
}
