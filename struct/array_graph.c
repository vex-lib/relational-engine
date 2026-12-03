#include "vex.h"
#include <stdckdint.h>

#include "atomic/atomic.h"
#include "nio/mem.h"
#include "struct/array_graph.h"
#include "struct/array_list.h"
#include "struct/exhaustion.h"
#include "type/re_type.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ArrayGraph
 * ============================================================================
 * Contiguous, data-oriented Graph implementation (default Graph backing) owned
 * by Relational Engine (lifetime tier). Vertex payloads live in a single flat
 * 32-byte-aligned MemoryArena buffer indexed by dense u32 vertex ids, and each
 * vertex owns a growable contiguous adjacency array storing [u32 to][pad]
 * [edgePayload] records for cache-linear graph traversals.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: ArrayGraph (struct/array_graph.c)
 * ============================================================================
 * Flat DOD Graph with contiguous vertex array and flat adjacency arrays.
 *
 * --CONSTANTS----------------------------
 * public   const u32 ARRAY_GRAPH_DEFAULT_CAPACITY  default vertex capacity (16)
 *
 * --FIELDS-------------------------------
 * public   Graph          base                     embedded Graph header, 1:1
 * private  ArrayGraphAdj *adj                      owns per-vertex buckets, 1:N
 * private  bytes          edgeOffset               aligned edge payload offset
 * private  bytes          edgeSlotStride           aligned edge record stride
 * private  bytes          edgeTotal                active directed edge count
 *
 * --CONSTRUCTORS-------------------------
 * public   ArrayGraph_newLayout(...)               constructs ArrayGraph
 *
 * --FUNCTIONS----------------------------
 * public   ArrayGraph_isArrayGraph(...)            checks GRAPH_KIND_ARRAY
 * public   ArrayGraph_addVertexBytes / emplaceVertex / vertex / setVertexBytes
 * public   ArrayGraph_addEdgeBytes / edge / removeEdge / outDegree
 * public   ArrayGraph_forEachEdge / neighbors / clear / free
 * private  arrayGraphOps(...)                      lazy thread-safe vtable
 * private  arrayGraphGrowVertices(...)             grows vertex + adj arrays
 * private  arrayGraphGrowAdj(...)                  grows one vertex edge array
 *
 * --GETTERS------------------------------
 * private  Ag_* / AgAdj_* / AgColl_*               internal field readers
 *
 * --SETTERS------------------------------
 * private  Ag_set* / AgAdj_set* / AgColl_set*      internal field writers
 * ============================================================================
 */

;;GETTER
static inline const GraphOps *agGraph_ops(const GraphData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *agGraph_arena(const GraphData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout agGraph_vertexLayout(const GraphData *x)
{
    return (*x).vertexLayout;
}

;;GETTER
static inline ElementLayout agGraph_edgeLayout(const GraphData *x)
{
    return (*x).edgeLayout;
}

;;GETTER
static inline GraphKind agOps_kind(const GraphOps *ops)
{
    return (*ops).kind;
}

;;GETTER
static inline GraphData *agObj_base(ArrayGraphData *obj)
{
    return &(*obj).base;
}


static GraphOps s_arrayGraphOps;
static SpinLock s_arrayGraphOpsLock = SPIN_LOCK_INIT;
static atomic_bool s_arrayGraphOpsReady = false;

;;GETTER
static inline ArrayGraphAdj *Ag_adj(const ArrayGraphData *ag)
{
    return (*ag).adj;
}

;;GETTER
static inline bytes Ag_edgeOffset(const ArrayGraphData *ag)
{
    return (*ag).edgeOffset;
}

;;GETTER
static inline bytes Ag_edgeSlotStride(const ArrayGraphData *ag)
{
    return (*ag).edgeSlotStride;
}

;;GETTER
static inline bytes Ag_edgeTotal(const ArrayGraphData *ag)
{
    return (*ag).edgeTotal;
}

;;SETTER
static inline fn Ag_setAdj(ArrayGraphData *ag, ArrayGraphAdj *adj)
{
    (*ag).adj = adj;
}

;;SETTER
static inline fn Ag_setEdgeOffset(ArrayGraphData *ag, bytes offset)
{
    (*ag).edgeOffset = offset;
}

;;SETTER
static inline fn Ag_setEdgeSlotStride(ArrayGraphData *ag, bytes stride)
{
    (*ag).edgeSlotStride = stride;
}

;;SETTER
static inline fn Ag_setEdgeTotal(ArrayGraphData *ag, bytes total)
{
    (*ag).edgeTotal = total;
}

;;GETTER
static inline u8 *AgAdj_edges(const ArrayGraphAdj *b)
{
    return (*b).edges;
}

;;GETTER
static inline u32 AgAdj_count(const ArrayGraphAdj *b)
{
    return (*b).count;
}

;;GETTER
static inline u32 AgAdj_capacity(const ArrayGraphAdj *b)
{
    return (*b).capacity;
}

;;SETTER
static inline fn AgAdj_setEdges(ArrayGraphAdj *b, u8 *edges)
{
    (*b).edges = edges;
}

;;SETTER
static inline fn AgAdj_setCount(ArrayGraphAdj *b, u32 count)
{
    (*b).count = count;
}

;;SETTER
static inline fn AgAdj_setCapacity(ArrayGraphAdj *b, u32 cap)
{
    (*b).capacity = cap;
}

;;GETTER
static inline u32 AgColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;GETTER
static inline u32 AgColl_capacity(const CollectionData *c)
{
    return (*c).capacity;
}

;;GETTER
static inline u8 *AgColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn AgColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn AgColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn AgColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

static inline u8 *agEdgeSlotAt(u8 *edges, bytes slotStride, bytes idx)
{
    return edges + (idx * slotStride);
}

static inline u32 agEdgeTo(const u8 *slot)
{
    u32 to = 0;
    memcpy(&to, slot, sizeof(u32));

    return to;
}

static inline fn agEdgeWriteTo(u8 *slot, u32 to)
{
    memcpy(slot, &to, sizeof(u32));
}

static inline u8 *agEdgePayload(u8 *slot, bytes edgeOffset)
{
    return slot + edgeOffset;
}

static bool arrayGraphGrowVertices(ArrayGraphData *ag, bytes minCap)
{
    GraphData *self = (GraphData*) ag;
    CollectionData *c = (CollectionData*) ag;
    u32 oldCap = AgColl_capacity(c);
    bytes newCap = oldCap == 0 ? ARRAY_GRAPH_DEFAULT_CAPACITY : (bytes) oldCap;

    while(newCap < minCap) {
        if(newCap > ((bytes) (UINT32_MAX - 1u) >> 1u)) {
            if(minCap < (bytes) UINT32_MAX) {
                newCap = minCap;
                break;
            }

            return collection_reportExhaustion(c, 0);
        }

        newCap <<= 1u;
    }

    if(newCap >= (bytes) UINT32_MAX)
        return collection_reportExhaustion(c, 0);

    bytes vStride = ElementLayout_stride(agGraph_vertexLayout(self));
    bytes vBytes = 0;
    bytes adjBytes = 0;

    if(ckd_mul(&vBytes, newCap, vStride)
       || ckd_mul(&adjBytes, newCap, sizeof(ArrayGraphAdj))) {
        return collection_reportExhaustion(c, 0);
    }

    MemoryArena *arena = agGraph_arena(self);
    u8 *newVerts = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, arena, vBytes);

    if(!newVerts)
        return collection_reportExhaustion(c, vBytes);

    ArrayGraphAdj *newAdj = (ArrayGraphAdj*) Memory_alloc(TYPE_BYTE_ARRAY, arena, adjBytes);

    if(!newAdj) {
        MemoryArena_free(arena, newVerts);

        return collection_reportExhaustion(c, adjBytes);
    }

    memset(newAdj, 0, adjBytes);

    u8 *oldVerts = AgColl_data(c);
    ArrayGraphAdj *oldAdj = Ag_adj(ag);
    u32 active = AgColl_activeCount(c);

    if(oldVerts && active > 0)
        memcpy(newVerts, oldVerts, (bytes) active * vStride);

    if(oldAdj && active > 0)
        memcpy(newAdj, oldAdj, (bytes) active * sizeof(ArrayGraphAdj));

    if(oldVerts)
        MemoryArena_free(arena, oldVerts);

    if(oldAdj)
        MemoryArena_free(arena, oldAdj);

    AgColl_setData(c, newVerts);
    AgColl_setCapacity(c, (u32) newCap);
    Ag_setAdj(ag, newAdj);

    return true;
}

static bool arrayGraphGrowAdj(ArrayGraphData *ag, ArrayGraphAdj *bucket, bytes minCap)
{
    GraphData *self = (GraphData*) ag;
    CollectionData *c = (CollectionData*) ag;
    u32 oldCap = AgAdj_capacity(bucket);
    bytes newCap = oldCap == 0 ? 4u : (bytes) oldCap;

    while(newCap < minCap) {
        if(newCap > ((bytes) UINT32_MAX >> 1u))
            return collection_reportExhaustion(c, 0);

        newCap <<= 1u;
    }

    bytes slotStride = Ag_edgeSlotStride(ag);
    bytes allocBytes = 0;

    if(ckd_mul(&allocBytes, newCap, slotStride))
        return collection_reportExhaustion(c, 0);

    MemoryArena *arena = agGraph_arena(self);
    u8 *newEdges = (u8*) Memory_alloc(TYPE_BYTE_ARRAY, arena, allocBytes);

    if(!newEdges)
        return collection_reportExhaustion(c, allocBytes);

    u8 *oldEdges = AgAdj_edges(bucket);
    u32 active = AgAdj_count(bucket);

    if(oldEdges && active > 0)
        memcpy(newEdges, oldEdges, (bytes) active * slotStride);

    if(oldEdges)
        MemoryArena_free(arena, oldEdges);

    AgAdj_setEdges(bucket, newEdges);
    AgAdj_setCapacity(bucket, (u32) newCap);

    return true;
}

static bytes arrayGraphVertexCount(const GraphData *self)
{
    if(!self)
        return 0;

    return (bytes) AgColl_activeCount((const CollectionData*) self);
}

static bool agIsKind(const GraphData *self)
{
    if(!self)
        return false;

    const GraphOps *ops = agGraph_ops(self);

    if(!ops)
        return false;

    return agOps_kind(ops) == GRAPH_KIND_ARRAY;
}

static bytes arrayGraphEdgeCount(const GraphData *self)
{
    if(!agIsKind(self))
        return 0;

    return Ag_edgeTotal((const ArrayGraphData*) self);
}

static u32 agAddVertexBytesRaw(GraphData *self, const_any vertex, bytes vertexBytes);
static any agEmplaceVertexRaw(GraphData *self, u32 *outId);
static any agVertexRaw(const GraphData *self, u32 id);
static bool agSetVertexBytesRaw(GraphData *self, u32 id, const_any vertex, bytes vertexBytes);
static bool agAddEdgeBytesRaw(GraphData *self, u32 from, u32 to, const_any edge, bytes edgeBytes);
static any agEdgeRaw(const GraphData *self, u32 from, u32 to);
static bool agRemoveEdgeRaw(GraphData *self, u32 from, u32 to);
static bytes agOutDegreeRaw(const GraphData *self, u32 from);
static fn agForEachEdgeRaw(GraphData *self, u32 from, GraphEdgeVisitFn visit, any userdata);
static List agNeighborsRaw(const GraphData *self, u32 from);
static fn agClearRaw(GraphData *self);
static fn agReleaseBackingRaw(GraphData *self);

static const GraphOps *arrayGraphOps()
{
    if(atomic_load_explicit(&s_arrayGraphOpsReady, memory_order_acquire))
        return &s_arrayGraphOps;

    SpinLock_lock(&s_arrayGraphOpsLock);

    if(!atomic_load_explicit(&s_arrayGraphOpsReady, memory_order_relaxed)) {
        GraphOps_setKind(&s_arrayGraphOps, GRAPH_KIND_ARRAY);
        GraphOps_setKindName(&s_arrayGraphOps, "ArrayGraph");
        GraphOps_setAddVertexBytes(&s_arrayGraphOps, agAddVertexBytesRaw);
        GraphOps_setEmplaceVertex(&s_arrayGraphOps, agEmplaceVertexRaw);
        GraphOps_setVertex(&s_arrayGraphOps, agVertexRaw);
        GraphOps_setWriteVertexBytes(&s_arrayGraphOps, agSetVertexBytesRaw);
        GraphOps_setAddEdgeBytes(&s_arrayGraphOps, agAddEdgeBytesRaw);
        GraphOps_setEdge(&s_arrayGraphOps, agEdgeRaw);
        GraphOps_setRemoveEdge(&s_arrayGraphOps, agRemoveEdgeRaw);
        GraphOps_setOutDegree(&s_arrayGraphOps, agOutDegreeRaw);
        GraphOps_setForEachEdge(&s_arrayGraphOps, agForEachEdgeRaw);
        GraphOps_setNeighbors(&s_arrayGraphOps, agNeighborsRaw);
        GraphOps_setClear(&s_arrayGraphOps, agClearRaw);
        GraphOps_setVertexCount(&s_arrayGraphOps, arrayGraphVertexCount);
        GraphOps_setEdgeCount(&s_arrayGraphOps, arrayGraphEdgeCount);
        GraphOps_setDestroy(&s_arrayGraphOps, agReleaseBackingRaw);
        atomic_store_explicit(&s_arrayGraphOpsReady, true, memory_order_release);
    }

    SpinLock_unlock(&s_arrayGraphOpsLock);

    return &s_arrayGraphOps;
}

;;CONSTRUCTOR
Graph ArrayGraph_newLayout(ElementLayout vertexLayout, ElementLayout edgeLayout,
                           bytes initialVertices, MemoryArena *arena)
{
    if(!ElementLayout_isValid(vertexLayout) || !ElementLayout_isValid(edgeLayout)) {
        THROW("ArrayGraph: invalid layout for <%s, %s>",
              ElementLayout_typeName(vertexLayout),
              ElementLayout_typeName(edgeLayout));

        return Graph_zero();
    }

    if(initialVertices >= (bytes) UINT32_MAX) {
        THROW("ArrayGraph: initial vertex capacity %zu overflows u32", initialVertices);

        return Graph_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Graph_zero();

    bytes edgeAlign = ElementLayout_alignment(edgeLayout);
    bytes slotAlign = edgeAlign > sizeof(u32) ? edgeAlign : sizeof(u32);
    bytes edgeOffset = ElementLayout_alignUp(sizeof(u32), edgeAlign);
    bytes edgeSlotStride = ElementLayout_alignUp(edgeOffset + ElementLayout_stride(edgeLayout), slotAlign);

    ArrayGraphData *ag = (ArrayGraphData*) Memory_alloc(TYPE_ARRAY_GRAPH, targetArena, sizeof(ArrayGraphData));

    if(!ag)
        return Graph_zero();

    GraphData *base = agObj_base(ag);

    if(!Graph_initBase(base, TYPE_ARRAY_GRAPH, arrayGraphOps(),
                       vertexLayout, edgeLayout, targetArena)) {
        MemoryArena_free(targetArena, ag);

        return Graph_zero();
    }

    Ag_setAdj(ag, nullptr);
    Ag_setEdgeOffset(ag, edgeOffset);
    Ag_setEdgeSlotStride(ag, edgeSlotStride);
    Ag_setEdgeTotal(ag, 0);

    if(initialVertices > 0) {
        if(!arrayGraphGrowVertices(ag, initialVertices)) {
            MemoryArena_free(targetArena, ag);

            return Graph_zero();
        }
    }

    Graph out;
    out.id = TYPE_ARRAY_GRAPH;
    out.pointer = base;

    return out;
}

bool ArrayGraph_isArrayGraph(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return agIsKind(self);
}

static any agEmplaceVertexRaw(GraphData *self, u32 *outId)
{
    if(outId)
        *outId = GRAPH_INVALID_VERTEX;

    if(!agIsKind(self))
        return nullptr;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 active = AgColl_activeCount(c);

    if(active >= UINT32_MAX - 1u) {
        (discard) collection_reportExhaustion(c, 0);

        return nullptr;
    }

    if(active >= AgColl_capacity(c)) {
        if(!arrayGraphGrowVertices(ag, (bytes) active + 1u))
            return nullptr;
    }

    bytes vStride = ElementLayout_stride(agGraph_vertexLayout(self));
    u8 *slot = AgColl_data(c) + ((bytes) active * vStride);
    memset(slot, 0, vStride);

    ArrayGraphAdj *bucket = &Ag_adj(ag)[active];
    AgAdj_setEdges(bucket, nullptr);
    AgAdj_setCount(bucket, 0);
    AgAdj_setCapacity(bucket, 0);

    AgColl_setActiveCount(c, active + 1u);

    if(outId)
        *outId = active;

    return slot;
}

static u32 agAddVertexBytesRaw(GraphData *self, const_any vertex, bytes vertexBytes)
{
    if(!agIsKind(self) || !vertex || vertexBytes != ElementLayout_stride(agGraph_vertexLayout(self)))
        return GRAPH_INVALID_VERTEX;

    u32 id = GRAPH_INVALID_VERTEX;
    any slot = agEmplaceVertexRaw(self, &id);

    if(!slot)
        return GRAPH_INVALID_VERTEX;

    memcpy(slot, vertex, vertexBytes);

    return id;
}

;;HOTCODE
static any agVertexRaw(const GraphData *self, u32 id)
{
    if(!agIsKind(self))
        return nullptr;

    const CollectionData *c = (const CollectionData*) self;

    if(id >= AgColl_activeCount(c))
        return nullptr;

    u8 *data = AgColl_data(c);

    if(!data)
        return nullptr;

    return data + ((bytes) id * ElementLayout_stride(agGraph_vertexLayout(self)));
}

static bool agSetVertexBytesRaw(GraphData *self, u32 id, const_any vertex, bytes vertexBytes)
{
    if(!agIsKind(self) || !vertex || vertexBytes != ElementLayout_stride(agGraph_vertexLayout(self)))
        return false;

    any slot = agVertexRaw(self, id);

    if(!slot)
        return false;

    memcpy(slot, vertex, vertexBytes);

    return true;
}

static bool agAddEdgeBytesRaw(GraphData *self, u32 from, u32 to, const_any edge, bytes edgeBytes)
{
    if(!agIsKind(self) || !edge || edgeBytes != ElementLayout_stride(agGraph_edgeLayout(self)))
        return false;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 active = AgColl_activeCount(c);

    if(from >= active || to >= active)
        return false;

    ArrayGraphAdj *bucket = &Ag_adj(ag)[from];
    u8 *edges = AgAdj_edges(bucket);
    u32 deg = AgAdj_count(bucket);
    bytes slotStride = Ag_edgeSlotStride(ag);
    bytes edgeOffset = Ag_edgeOffset(ag);

    for(u32 i = 0; i < deg; i++) {
        u8 *slot = agEdgeSlotAt(edges, slotStride, i);

        if(agEdgeTo(slot) == to) {
            memcpy(agEdgePayload(slot, edgeOffset), edge, edgeBytes);

            return true;
        }
    }

    if(deg >= AgAdj_capacity(bucket)) {
        if(!arrayGraphGrowAdj(ag, bucket, (bytes) deg + 1u))
            return false;

        edges = AgAdj_edges(bucket);
    }

    u8 *slot = agEdgeSlotAt(edges, slotStride, deg);
    memset(slot, 0, slotStride);
    agEdgeWriteTo(slot, to);
    memcpy(agEdgePayload(slot, edgeOffset), edge, edgeBytes);
    AgAdj_setCount(bucket, deg + 1u);
    Ag_setEdgeTotal(ag, Ag_edgeTotal(ag) + 1u);

    return true;
}

;;HOTCODE
static any agEdgeRaw(const GraphData *self, u32 from, u32 to)
{
    if(!agIsKind(self))
        return nullptr;

    const ArrayGraphData *ag = (const ArrayGraphData*) self;
    const CollectionData *c = (const CollectionData*) self;
    u32 active = AgColl_activeCount(c);

    if(from >= active || to >= active)
        return nullptr;

    const ArrayGraphAdj *bucket = &Ag_adj(ag)[from];
    u8 *edges = AgAdj_edges(bucket);
    u32 deg = AgAdj_count(bucket);
    bytes slotStride = Ag_edgeSlotStride(ag);
    bytes edgeOffset = Ag_edgeOffset(ag);

    for(u32 i = 0; i < deg; i++) {
        u8 *slot = agEdgeSlotAt(edges, slotStride, i);

        if(agEdgeTo(slot) == to)
            return agEdgePayload(slot, edgeOffset);
    }

    return nullptr;
}

static bool agRemoveEdgeRaw(GraphData *self, u32 from, u32 to)
{
    if(!agIsKind(self))
        return false;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;
    u32 active = AgColl_activeCount(c);

    if(from >= active || to >= active)
        return false;

    ArrayGraphAdj *bucket = &Ag_adj(ag)[from];
    u8 *edges = AgAdj_edges(bucket);
    u32 deg = AgAdj_count(bucket);
    bytes slotStride = Ag_edgeSlotStride(ag);

    for(u32 i = 0; i < deg; i++) {
        u8 *slot = agEdgeSlotAt(edges, slotStride, i);

        if(agEdgeTo(slot) == to) {
            u32 lastIdx = deg - 1u;

            if(i < lastIdx) {
                memcpy(slot, agEdgeSlotAt(edges, slotStride, lastIdx), slotStride);
            }

            AgAdj_setCount(bucket, lastIdx);

            if(Ag_edgeTotal(ag) > 0)
                Ag_setEdgeTotal(ag, Ag_edgeTotal(ag) - 1u);

            return true;
        }
    }

    return false;
}

static bytes agOutDegreeRaw(const GraphData *self, u32 from)
{
    if(!agIsKind(self))
        return 0;

    const ArrayGraphData *ag = (const ArrayGraphData*) self;
    const CollectionData *c = (const CollectionData*) self;

    if(from >= AgColl_activeCount(c))
        return 0;

    return (bytes) AgAdj_count(&Ag_adj(ag)[from]);
}

static fn agForEachEdgeRaw(GraphData *self, u32 from, GraphEdgeVisitFn visit, any userdata)
{
    if(!agIsKind(self) || !visit)
        return;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;

    if(from >= AgColl_activeCount(c))
        return;

    ArrayGraphAdj *bucket = &Ag_adj(ag)[from];
    u8 *edges = AgAdj_edges(bucket);
    u32 deg = AgAdj_count(bucket);
    bytes slotStride = Ag_edgeSlotStride(ag);
    bytes edgeOffset = Ag_edgeOffset(ag);

    for(u32 i = 0; i < deg; i++) {
        u8 *slot = agEdgeSlotAt(edges, slotStride, i);
        visit(from, agEdgeTo(slot), agEdgePayload(slot, edgeOffset), i, userdata);
    }
}

static List agNeighborsRaw(const GraphData *self, u32 from)
{
    if(!agIsKind(self))
        return List_zero();

    const ArrayGraphData *ag = (const ArrayGraphData*) self;
    const CollectionData *c = (const CollectionData*) self;

    if(from >= AgColl_activeCount(c))
        return List_zero();

    const ArrayGraphAdj *bucket = &Ag_adj(ag)[from];
    u32 deg = AgAdj_count(bucket);
    List out = ArrayList_newLayout(ElementLayout_of(u32), deg < 4u ? 4u : deg, agGraph_arena(self));

    if(!out.pointer)
        return List_zero();

    u8 *edges = AgAdj_edges(bucket);
    bytes slotStride = Ag_edgeSlotStride(ag);

    for(u32 i = 0; i < deg; i++) {
        u32 to = agEdgeTo(agEdgeSlotAt(edges, slotStride, i));

        if(!List_addBytes(out, &to, sizeof(u32))) {
            List_free(out);

            return List_zero();
        }
    }

    return out;
}

static fn agClearRaw(GraphData *self)
{
    if(!agIsKind(self))
        return;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;
    MemoryArena *arena = agGraph_arena(self);
    ArrayGraphAdj *adj = Ag_adj(ag);
    u32 active = AgColl_activeCount(c);

    if(adj) {
        for(u32 i = 0; i < active; i++) {
            u8 *edges = AgAdj_edges(&adj[i]);

            if(edges) {
                MemoryArena_free(arena, edges);
                AgAdj_setEdges(&adj[i], nullptr);
            }

            AgAdj_setCount(&adj[i], 0);
            AgAdj_setCapacity(&adj[i], 0);
        }
    }

    AgColl_setActiveCount(c, 0);
    Ag_setEdgeTotal(ag, 0);
}

static fn agReleaseBackingRaw(GraphData *self)
{
    if(!agIsKind(self))
        return;

    ArrayGraphData *ag = (ArrayGraphData*) self;
    CollectionData *c = (CollectionData*) self;
    MemoryArena *arena = agGraph_arena(self);
    agClearRaw(self);

    ArrayGraphAdj *adj = Ag_adj(ag);

    if(adj) {
        MemoryArena_free(arena, adj);
        Ag_setAdj(ag, nullptr);
    }

    u8 *verts = AgColl_data(c);

    if(verts) {
        MemoryArena_free(arena, verts);
        AgColl_setData(c, nullptr);
    }
}

u32 ArrayGraph_addVertexBytes(Graph selfHandle, const_any vertex, bytes vertexBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return GRAPH_INVALID_VERTEX;

    return agAddVertexBytesRaw(self, vertex, vertexBytes);
}

any ArrayGraph_emplaceVertex(Graph selfHandle, u32 *outId)
{
    if(outId)
        *outId = GRAPH_INVALID_VERTEX;

    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return agEmplaceVertexRaw(self, outId);
}

;;HOTCODE
any ArrayGraph_vertex(Graph selfHandle, u32 id)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return agVertexRaw(self, id);
}

bool ArrayGraph_setVertexBytes(Graph selfHandle, u32 id, const_any vertex, bytes vertexBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return agSetVertexBytesRaw(self, id, vertex, vertexBytes);
}

bool ArrayGraph_addEdgeBytes(Graph selfHandle, u32 from, u32 to, const_any edge, bytes edgeBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return agAddEdgeBytesRaw(self, from, to, edge, edgeBytes);
}

;;HOTCODE
any ArrayGraph_edge(Graph selfHandle, u32 from, u32 to)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return agEdgeRaw(self, from, to);
}

bool ArrayGraph_removeEdge(Graph selfHandle, u32 from, u32 to)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    return agRemoveEdgeRaw(self, from, to);
}

bytes ArrayGraph_outDegree(Graph selfHandle, u32 from)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return agOutDegreeRaw(self, from);
}

fn ArrayGraph_forEachEdge(Graph selfHandle, u32 from, GraphEdgeVisitFn visit, any userdata)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    agForEachEdgeRaw(self, from, visit, userdata);
}

List ArrayGraph_neighbors(Graph selfHandle, u32 from)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return List_zero();

    return agNeighborsRaw(self, from);
}

fn ArrayGraph_clear(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    agClearRaw(self);
}
