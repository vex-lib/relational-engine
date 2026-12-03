#include "vex.h"
#include "nio/mem.h"
#include "struct/graph.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: Graph
 * ============================================================================
 * Polymorphic directed/undirected Graph interface owned by Relational Engine
 * (lifetime tier). Concrete implementations (ArrayGraph, LinkedGraph) embed
 * Graph at offset zero, register a GraphOps vtable, and store arbitrary inline
 * vertex payloads (V) and edge payloads (E, defaulting to f32 weight) inside
 * the owning MemoryArena.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: Graph (struct/graph.c)
 * ============================================================================
 * Polymorphic Graph interface over Collection + GraphOps + V/E layouts.
 *
 * --CONSTANTS----------------------------
 * public   const u32 GRAPH_INVALID_VERTEX      sentinel vertex id (UINT32_MAX)
 *
 * --FIELDS-------------------------------
 * public   Collection      collection          embedded Collection header, 1:1
 * public   const GraphOps *ops                 borrows GraphOps vtable, 1:1
 * public   MemoryArena    *arena               borrows MemoryArena, 1:1
 * public   ElementLayout   vertexLayout        vertex type layout
 * public   ElementLayout   edgeLayout          edge type layout
 *
 * --CONSTRUCTORS-------------------------
 * public   Graph_initBase(...)                 initializes embedded Graph base
 *
 * --FUNCTIONS----------------------------
 * public   Graph_addVertexBytes / emplaceVertex / vertex / vertexCopyOut / setVertexBytes
 * public   Graph_addEdgeBytes / addBiEdgeBytes / edge / edgeCopyOut / hasEdge / removeEdge
 * public   Graph_outDegree / forEachEdge / neighbors / clear / free
 * public   Graph_toString / toStringStruct     cold projections
 * private  formatWrite(...)                    bounded snprintf helper
 *
 * --GETTERS------------------------------
 * public   Graph_vertexCount / edgeCount / isEmpty
 * public   Graph_vertexStride / edgeStride / vertexTypeName / edgeTypeName
 * public   Graph_kind / kindName / arena / ops / vertexLayout / edgeLayout / exhaustionCount
 * private  GraphOps_*                          vtable field readers
 *
 * --SETTERS------------------------------
 * public   GraphOps_set*(...)                  vtable population setters
 * private  Graph_set* / GraphColl_set*         internal field writers
 * ============================================================================
 */

;;GETTER
static inline GraphKind GraphOps_kind(const GraphOps *ops)
{
    if(!ops)
        return GRAPH_KIND_UNKNOWN;

    return (*ops).kind;
}

;;GETTER
static inline string GraphOps_kindName(const GraphOps *ops)
{
    if(!ops || !(*ops).kindName)
        return "UnknownGraph";

    return (*ops).kindName;
}

;;GETTER
static inline GraphAddVertexBytesFn GraphOps_addVertexBytes(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).addVertexBytes;
}

;;GETTER
static inline GraphEmplaceVertexFn GraphOps_emplaceVertex(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).emplaceVertex;
}

;;GETTER
static inline GraphVertexFn GraphOps_vertex(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).vertex;
}

;;GETTER
static inline GraphWriteVertexBytesFn GraphOps_writeVertexBytes(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).writeVertexBytes;
}

;;GETTER
static inline GraphAddEdgeBytesFn GraphOps_addEdgeBytes(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).addEdgeBytes;
}

;;GETTER
static inline GraphEdgeFn GraphOps_edge(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).edge;
}

;;GETTER
static inline GraphRemoveEdgeFn GraphOps_removeEdge(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).removeEdge;
}

;;GETTER
static inline GraphOutDegreeFn GraphOps_outDegree(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).outDegree;
}

;;GETTER
static inline GraphForEachEdgeFn GraphOps_forEachEdge(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).forEachEdge;
}

;;GETTER
static inline GraphNeighborsFn GraphOps_neighbors(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).neighbors;
}

;;GETTER
static inline GraphClearFn GraphOps_clear(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).clear;
}

;;GETTER
static inline GraphVertexCountFn GraphOps_vertexCount(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).vertexCount;
}

;;GETTER
static inline GraphEdgeCountFn GraphOps_edgeCount(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).edgeCount;
}

;;GETTER
static inline GraphDestroyFn GraphOps_destroy(const GraphOps *ops)
{
    if(!ops)
        return nullptr;

    return (*ops).destroy;
}

;;SETTER
fn GraphOps_setKind(GraphOps *ops, GraphKind kind)
{
    if(!ops)
        return;

    (*ops).kind = kind;
}

;;SETTER
fn GraphOps_setKindName(GraphOps *ops, string kindName)
{
    if(!ops)
        return;

    (*ops).kindName = kindName;
}

;;SETTER
fn GraphOps_setAddVertexBytes(GraphOps *ops, GraphAddVertexBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).addVertexBytes = fnPtr;
}

;;SETTER
fn GraphOps_setEmplaceVertex(GraphOps *ops, GraphEmplaceVertexFn fnPtr)
{
    if(!ops)
        return;

    (*ops).emplaceVertex = fnPtr;
}

;;SETTER
fn GraphOps_setVertex(GraphOps *ops, GraphVertexFn fnPtr)
{
    if(!ops)
        return;

    (*ops).vertex = fnPtr;
}

;;SETTER
fn GraphOps_setWriteVertexBytes(GraphOps *ops, GraphWriteVertexBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).writeVertexBytes = fnPtr;
}

;;SETTER
fn GraphOps_setAddEdgeBytes(GraphOps *ops, GraphAddEdgeBytesFn fnPtr)
{
    if(!ops)
        return;

    (*ops).addEdgeBytes = fnPtr;
}

;;SETTER
fn GraphOps_setEdge(GraphOps *ops, GraphEdgeFn fnPtr)
{
    if(!ops)
        return;

    (*ops).edge = fnPtr;
}

;;SETTER
fn GraphOps_setRemoveEdge(GraphOps *ops, GraphRemoveEdgeFn fnPtr)
{
    if(!ops)
        return;

    (*ops).removeEdge = fnPtr;
}

;;SETTER
fn GraphOps_setOutDegree(GraphOps *ops, GraphOutDegreeFn fnPtr)
{
    if(!ops)
        return;

    (*ops).outDegree = fnPtr;
}

;;SETTER
fn GraphOps_setForEachEdge(GraphOps *ops, GraphForEachEdgeFn fnPtr)
{
    if(!ops)
        return;

    (*ops).forEachEdge = fnPtr;
}

;;SETTER
fn GraphOps_setNeighbors(GraphOps *ops, GraphNeighborsFn fnPtr)
{
    if(!ops)
        return;

    (*ops).neighbors = fnPtr;
}

;;SETTER
fn GraphOps_setClear(GraphOps *ops, GraphClearFn fnPtr)
{
    if(!ops)
        return;

    (*ops).clear = fnPtr;
}

;;SETTER
fn GraphOps_setVertexCount(GraphOps *ops, GraphVertexCountFn fnPtr)
{
    if(!ops)
        return;

    (*ops).vertexCount = fnPtr;
}

;;SETTER
fn GraphOps_setEdgeCount(GraphOps *ops, GraphEdgeCountFn fnPtr)
{
    if(!ops)
        return;

    (*ops).edgeCount = fnPtr;
}

;;SETTER
fn GraphOps_setDestroy(GraphOps *ops, GraphDestroyFn fnPtr)
{
    if(!ops)
        return;

    (*ops).destroy = fnPtr;
}

;;SETTER
static inline fn Graph_setOps(GraphData *self, const GraphOps *ops)
{
    (*self).ops = ops;
}

;;SETTER
static inline fn Graph_setArena(GraphData *self, MemoryArena *arena)
{
    (*self).arena = arena;
}

;;SETTER
static inline fn Graph_setVertexLayout(GraphData *self, ElementLayout layout)
{
    (*self).vertexLayout = layout;
}

;;SETTER
static inline fn Graph_setEdgeLayout(GraphData *self, ElementLayout layout)
{
    (*self).edgeLayout = layout;
}

;;SETTER
static inline fn GraphColl_setTypeId(CollectionData *c, u64 typeId)
{
    (*c).typeId = typeId;
}

;;SETTER
static inline fn GraphColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn GraphColl_setElementClass(CollectionData *c, u32 cls)
{
    (*c).elementClass = cls;
}

;;SETTER
static inline fn GraphColl_setStride(CollectionData *c, u32 stride)
{
    (*c).stride = stride;
}

;;SETTER
static inline fn GraphColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn GraphColl_setHead(CollectionData *c, u32 head)
{
    (*c).head = head;
}

;;SETTER
static inline fn GraphColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

;;SETTER
static inline fn GraphColl_setExhaustionCount(CollectionData *c, u64 count)
{
    (*c).exhaustionCount = count;
}

;;SETTER
static inline fn GraphColl_setExhaustionReported(CollectionData *c, bool rep)
{
    (*c).exhaustionReported = rep;
}

;;GETTER
static inline CollectionData *graphData_base(GraphData *x)
{
    return &(*x).base;
}

;;GETTER
static inline const GraphOps *graphData_ops(const GraphData *x)
{
    return (*x).ops;
}

;;GETTER
static inline MemoryArena *graphData_arena(const GraphData *x)
{
    return (*x).arena;
}

;;GETTER
static inline ElementLayout graphData_vertexLayout(const GraphData *x)
{
    return (*x).vertexLayout;
}

;;GETTER
static inline ElementLayout graphData_edgeLayout(const GraphData *x)
{
    return (*x).edgeLayout;
}

;;GETTER
const GraphOps *Graph_ops(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return graphData_ops(self);
}

;;GETTER
MemoryArena *Graph_arena(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    return graphData_arena(self);
}

;;GETTER
ElementLayout Graph_vertexLayout(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return ElementLayout_make(0, 0, nullptr);

    return graphData_vertexLayout(self);
}

;;GETTER
ElementLayout Graph_edgeLayout(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return ElementLayout_make(0, 0, nullptr);

    return graphData_edgeLayout(self);
}

static fn formatWrite(utf8 *dest, bytes cap, bool *outTruncated, i32 needed)
{
    if(outTruncated)
        *outTruncated = needed < 0 || (bytes) needed >= cap;

    if(cap > 0 && needed < 0)
        dest[0] = '\0';
}

;;CONSTRUCTOR
bool Graph_initBase(GraphData *self, u64 typeId, const GraphOps *ops,
                    ElementLayout vertexLayout, ElementLayout edgeLayout, MemoryArena *arena)
{
    if(!self || !ops)
        return false;

    if(!ElementLayout_isValid(vertexLayout) || !ElementLayout_isValid(edgeLayout)) {
        THROW("Graph_initBase: invalid layout for <%s, %s>",
              ElementLayout_typeName(vertexLayout),
              ElementLayout_typeName(edgeLayout));

        return false;
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return false;

    CollectionData *c = graphData_base(self);
    GraphColl_setTypeId(c, typeId);
    GraphColl_setActiveCount(c, 0);
    GraphColl_setElementClass(c, 0);
    GraphColl_setStride(c, (u32) ElementLayout_stride(vertexLayout));
    GraphColl_setCapacity(c, 0);
    GraphColl_setHead(c, 0);
    GraphColl_setData(c, nullptr);
    GraphColl_setExhaustionCount(c, 0);
    GraphColl_setExhaustionReported(c, false);

    Graph_setOps(self, ops);
    Graph_setArena(self, targetArena);
    Graph_setVertexLayout(self, vertexLayout);
    Graph_setEdgeLayout(self, edgeLayout);

    return true;
}

u32 Graph_addVertexBytes(Graph selfHandle, const_any vertex, bytes vertexBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !vertex)
        return GRAPH_INVALID_VERTEX;

    bytes vStride = ElementLayout_stride(graphData_vertexLayout(self));

    if(vertexBytes != vStride) {
        THROW("Graph_addVertex: width %zu does not match vertex '%s' stride %zu",
              vertexBytes, ElementLayout_typeName(graphData_vertexLayout(self)), vStride);

        return GRAPH_INVALID_VERTEX;
    }

    GraphAddVertexBytesFn addFn = GraphOps_addVertexBytes(graphData_ops(self));

    if(!addFn)
        return GRAPH_INVALID_VERTEX;

    return addFn(self, vertex, vertexBytes);
}

any Graph_emplaceVertex(Graph selfHandle, u32 *outId)
{
    if(outId)
        *outId = GRAPH_INVALID_VERTEX;

    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    GraphEmplaceVertexFn empFn = GraphOps_emplaceVertex(graphData_ops(self));

    if(!empFn)
        return nullptr;

    return empFn(self, outId);
}

;;HOTCODE
any Graph_vertex(Graph selfHandle, u32 id)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    GraphVertexFn vFn = GraphOps_vertex(graphData_ops(self));

    if(!vFn)
        return nullptr;

    return vFn(self, id);
}

bool Graph_vertexCopyOut(Graph selfHandle, u32 id, any dest, bytes vertexBytes, string typeName)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !dest)
        return false;

    bytes vStride = ElementLayout_stride(graphData_vertexLayout(self));

    if(vertexBytes != vStride) {
        THROW("Graph_vertexAs: width %zu for '%s' does not match vertex '%s' stride %zu",
              vertexBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(graphData_vertexLayout(self)), vStride);

        return false;
    }

    any slot = Graph_vertex(selfHandle, id);

    if(!slot)
        return false;

    memcpy(dest, slot, vertexBytes);

    return true;
}

bool Graph_setVertexBytes(Graph selfHandle, u32 id, const_any vertex, bytes vertexBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !vertex)
        return false;

    bytes vStride = ElementLayout_stride(graphData_vertexLayout(self));

    if(vertexBytes != vStride) {
        THROW("Graph_setVertex: width %zu does not match vertex '%s' stride %zu",
              vertexBytes, ElementLayout_typeName(graphData_vertexLayout(self)), vStride);

        return false;
    }

    GraphWriteVertexBytesFn writeFn = GraphOps_writeVertexBytes(graphData_ops(self));

    if(!writeFn)
        return false;

    return writeFn(self, id, vertex, vertexBytes);
}

bool Graph_addEdgeBytes(Graph selfHandle, u32 from, u32 to, const_any edge, bytes edgeBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !edge)
        return false;

    bytes eStride = ElementLayout_stride(graphData_edgeLayout(self));

    if(edgeBytes != eStride) {
        THROW("Graph_addEdge: width %zu does not match edge '%s' stride %zu",
              edgeBytes, ElementLayout_typeName(graphData_edgeLayout(self)), eStride);

        return false;
    }

    GraphAddEdgeBytesFn addFn = GraphOps_addEdgeBytes(graphData_ops(self));

    if(!addFn)
        return false;

    return addFn(self, from, to, edge, edgeBytes);
}

bool Graph_addBiEdgeBytes(Graph selfHandle, u32 a, u32 b, const_any edge, bytes edgeBytes)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !edge)
        return false;

    bool hadAb = Graph_hasEdge(selfHandle, a, b);

    if(!Graph_addEdgeBytes(selfHandle, a, b, edge, edgeBytes))
        return false;

    if(a == b)
        return true;

    if(!Graph_addEdgeBytes(selfHandle, b, a, edge, edgeBytes)) {
        if(!hadAb)
            (discard) Graph_removeEdge(selfHandle, a, b);

        return false;
    }

    return true;
}

;;HOTCODE
any Graph_edge(Graph selfHandle, u32 from, u32 to)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return nullptr;

    GraphEdgeFn eFn = GraphOps_edge(graphData_ops(self));

    if(!eFn)
        return nullptr;

    return eFn(self, from, to);
}

bool Graph_edgeCopyOut(Graph selfHandle, u32 from, u32 to, any dest, bytes edgeBytes, string typeName)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !dest)
        return false;

    bytes eStride = ElementLayout_stride(graphData_edgeLayout(self));

    if(edgeBytes != eStride) {
        THROW("Graph_edgeAs: width %zu for '%s' does not match edge '%s' stride %zu",
              edgeBytes, typeName ? typeName : "unknown",
              ElementLayout_typeName(graphData_edgeLayout(self)), eStride);

        return false;
    }

    any slot = Graph_edge(selfHandle, from, to);

    if(!slot)
        return false;

    memcpy(dest, slot, edgeBytes);

    return true;
}

bool Graph_hasEdge(Graph selfHandle, u32 from, u32 to)
{
    return Graph_edge(selfHandle, from, to) != nullptr;
}

bool Graph_removeEdge(Graph selfHandle, u32 from, u32 to)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return false;

    GraphRemoveEdgeFn remFn = GraphOps_removeEdge(graphData_ops(self));

    if(!remFn)
        return false;

    return remFn(self, from, to);
}

bytes Graph_outDegree(Graph selfHandle, u32 from)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    GraphOutDegreeFn degFn = GraphOps_outDegree(graphData_ops(self));

    if(!degFn)
        return 0;

    return degFn(self, from);
}

fn Graph_forEachEdge(Graph selfHandle, u32 from, GraphEdgeVisitFn visit, any userdata)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED || !visit)
        return;

    GraphForEachEdgeFn eachFn = GraphOps_forEachEdge(graphData_ops(self));

    if(eachFn)
        eachFn(self, from, visit, userdata);
}

List Graph_neighbors(Graph selfHandle, u32 from)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return List_zero();

    GraphNeighborsFn nFn = GraphOps_neighbors(graphData_ops(self));

    if(!nFn)
        return List_zero();

    return nFn(self, from);
}

fn Graph_clear(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    GraphClearFn clearFn = GraphOps_clear(graphData_ops(self));

    if(clearFn)
        clearFn(self);
}

;;DECONSTRUCT
fn Graph_releaseBacking(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return;

    GraphDestroyFn destroyFn = GraphOps_destroy(graphData_ops(self));

    if(destroyFn)
        destroyFn(self);
}

bytes Graph_vertexCount(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    GraphVertexCountFn vcFn = GraphOps_vertexCount(graphData_ops(self));

    if(!vcFn)
        return 0;

    return vcFn(self);
}

bytes Graph_edgeCount(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    GraphEdgeCountFn ecFn = GraphOps_edgeCount(graphData_ops(self));

    if(!ecFn)
        return 0;

    return ecFn(self);
}

bool Graph_isEmpty(Graph selfHandle)
{
    return Graph_vertexCount(selfHandle) == 0;
}

bytes Graph_vertexStride(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return ElementLayout_stride(graphData_vertexLayout(self));
}

bytes Graph_edgeStride(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return ElementLayout_stride(graphData_edgeLayout(self));
}

string Graph_vertexTypeName(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return "nullptr";

    return ElementLayout_typeName(graphData_vertexLayout(self));
}

string Graph_edgeTypeName(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return "nullptr";

    return ElementLayout_typeName(graphData_edgeLayout(self));
}

GraphKind Graph_kind(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return GRAPH_KIND_UNKNOWN;

    return GraphOps_kind(graphData_ops(self));
}

string Graph_kindName(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return "nullptr";

    return GraphOps_kindName(graphData_ops(self));
}

;;TEST
u64 Graph_exhaustionCount(Graph selfHandle)
{
    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED)
        return 0;

    return collection_exhaustionCount(graphData_base(self));
}

fn Graph_toString(Graph selfHandle, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED) {
        i32 needed = snprintf(dest, cap, "Graph(nullptr)");
        formatWrite(dest, cap, outTruncated, needed);

        return;
    }

    i32 needed = snprintf(dest, cap, "%s<%s, %s>(vertices=%zu, edges=%zu)",
                          Graph_kindName(selfHandle),
                          Graph_vertexTypeName(selfHandle),
                          Graph_edgeTypeName(selfHandle),
                          Graph_vertexCount(selfHandle),
                          Graph_edgeCount(selfHandle));
    formatWrite(dest, cap, outTruncated, needed);
}

fn Graph_toStringStruct(Graph selfHandle, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    GraphData *self = selfHandle.pointer;
    if(!self || self == FREED) {
        i32 needed = snprintf(dest, cap, "Graph{nullptr}");
        formatWrite(dest, cap, outTruncated, needed);

        return;
    }

    i32 needed = snprintf(dest, cap,
                          "Graph{kind=%s, vertex=%s(%zu), edge=%s(%zu), vertices=%zu, edges=%zu, exhausted=%llu}",
                          Graph_kindName(selfHandle),
                          Graph_vertexTypeName(selfHandle),
                          Graph_vertexStride(selfHandle),
                          Graph_edgeTypeName(selfHandle),
                          Graph_edgeStride(selfHandle),
                          Graph_vertexCount(selfHandle),
                          Graph_edgeCount(selfHandle),
                          (u64) Graph_exhaustionCount(selfHandle));
    formatWrite(dest, cap, outTruncated, needed);
}
