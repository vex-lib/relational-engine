#include "vex.h"
#include <stdckdint.h>

#include "nio/mem.h"
#include "struct/array.h"
#include "struct/stride.h"
#include "type/re_type.h"
#include "struct/exhaustion.h"
#include "exception/try_value.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: Array / Array2D / Array3D / arrayOf
 * ============================================================================
 * Flat, contiguous, 32-byte-aligned arena arrays owned by Relational Engine
 * (lifetime tier). Ships four forms sharing the same ElementLayout contract:
 *   1. arrayOf(T, count[, arena]): raw typed T* backed directly by
 *      MemoryArena_alloc whose length is recovered in O(1) from the 32-byte
 *      self-describing MemoryHeader (arrayLength / arrayBytes / arrayResize).
 *   2. Array(T, length[, arena]): fixed-length 1D container over Collection.
 *   3. Array2D(T, w, h[, arena]): flat row-major 2D matrix (y * w + x).
 *   4. Array3D(T, w, h, d[, arena]): flat slice-major 3D volume ((z * h + y) * w + x).
 * All byte-count and index multiplications use checked C23 arithmetic so
 * overflows fail closed without wrapping.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: Array / Array2D / Array3D (struct/array.c)
 * ============================================================================
 * Raw arena-backed typed arrays and fixed-length 1D/2D/3D DOD arrays.
 *
 * --FIELDS-------------------------------
 * public   Collection    collection        embedded Collection base, 1:1
 * public   MemoryArena  *arena             borrows owning MemoryArena, 1:1
 * public   ElementLayout layout            element stride, align, hash, name
 * public   bytes         width             X extent (Array2D, Array3D)
 * public   bytes         height            Y extent (Array2D, Array3D)
 * public   bytes         depth             Z extent (Array3D)
 *
 * --CONSTRUCTORS-------------------------
 * public   Array_allocRaw(...)             allocates raw typed arrayOf buffer
 * public   Array_newLayout(...)            constructs fixed 1D Array
 * public   Array_2(...)                    legacy ID-based 1D Array constructor
 * public   Array2D_newLayout(...)          constructs flat 2D Array2D
 * public   Array3D_newLayout(...)          constructs flat 3D Array3D
 *
 * --FUNCTIONS----------------------------
 * public   Array_resizeRaw(...)            resizes raw arrayOf buffer + zeros tail
 * public   Array_rawLength(...)            O(1) element count from MemoryHeader
 * public   Array_freeRaw(...)              releases raw arrayOf buffer
 * public   Array_freeRawIn(...)            releases raw buffer to explicit arena
 * public   Array_free(...)                 releases 1D Array and buffer
 * public   Array_get(...)                  O(1) bounds-checked slot pointer
 * public   Array_copyOut(...)              stride-checked copy out for Array_getAs
 * public   Array_setBytes(...)             stride-checked indexed write
 * public   Array_setPtr(...)               stride-sized indexed copy from ptr
 * public   Array_fillBytes(...)            fills every slot with one value
 * public   Array_getTry(...)               checked scalar read returning TryValue
 * public   Array_slot(...)                 mutable byte pointer to element
 * public   Array_toString(...)             cold value projection
 * public   Array_toStringStruct(...)       cold structure projection
 * public   Array2D_free(...)               releases 2D array and buffer
 * public   Array2D_get(...)                O(1) (x, y) slot pointer
 * public   Array2D_copyOut(...)            stride-checked (x, y) copy out
 * public   Array2D_setBytes(...)           stride-checked (x, y) write
 * public   Array2D_fillBytes(...)          fills every 2D cell
 * public   Array2D_toString(...)           cold value projection
 * public   Array2D_toStringStruct(...)     cold structure projection
 * public   Array3D_free(...)               releases 3D array and buffer
 * public   Array3D_get(...)                O(1) (x, y, z) slot pointer
 * public   Array3D_copyOut(...)            stride-checked (x, y, z) copy out
 * public   Array3D_setBytes(...)           stride-checked (x, y, z) write
 * public   Array3D_fillBytes(...)          fills every 3D voxel
 * public   Array3D_toString(...)           cold value projection
 * public   Array3D_toStringStruct(...)     cold structure projection
 * private  formatWrite(...)                bounded snprintf helper
 * private  initCollection(...)             populates embedded Collection fields
 *
 * --GETTERS------------------------------
 * public   Array_isEmpty(...)              true when count == 0
 * public   Array_count(...)                element count
 * public   Array_size(...)                 alias for count
 * public   Array_length(...)               alias for count
 * public   Array_capacity(...)             element capacity
 * public   Array_elementClassId(...)       legacy element class ID
 * public   Array_stride(...)               element stride in bytes
 * public   Array_alignment(...)            element alignment in bytes
 * public   Array_typeName(...)             element C type name
 * public   Array_data(...)                 borrowed flat data buffer
 * public   Array_dataBuffer(...)           alias for Array_data
 * public   Array_arena(...)                borrowed MemoryArena
 * public   Array2D_width(...)              X extent
 * public   Array2D_height(...)             Y extent
 * public   Array2D_count(...)              width * height
 * public   Array2D_stride(...)             element stride
 * public   Array2D_typeName(...)           element C type name
 * public   Array2D_data(...)               borrowed flat 2D buffer
 * public   Array2D_arena(...)              borrowed MemoryArena
 * public   Array3D_width(...)              X extent
 * public   Array3D_height(...)             Y extent
 * public   Array3D_depth(...)              Z extent
 * public   Array3D_count(...)              width * height * depth
 * public   Array3D_stride(...)             element stride
 * public   Array3D_typeName(...)           element C type name
 * public   Array3D_data(...)               borrowed flat 3D buffer
 * public   Array3D_arena(...)              borrowed MemoryArena
 *
 * --SETTERS------------------------------
 * private  ArrColl_set* / Arr_set*         internal field setters
 * ============================================================================
 */

;;SETTER
static inline fn ArrColl_setTypeId(CollectionData *c, u64 typeId)
{
    (*c).typeId = typeId;
}

;;GETTER
static inline u32 ArrColl_activeCount(const CollectionData *c)
{
    return (*c).activeCount;
}

;;SETTER
static inline fn ArrColl_setActiveCount(CollectionData *c, u32 count)
{
    (*c).activeCount = count;
}

;;SETTER
static inline fn ArrColl_setElementClass(CollectionData *c, u32 cls)
{
    (*c).elementClass = cls;
}

;;SETTER
static inline fn ArrColl_setStride(CollectionData *c, u32 stride)
{
    (*c).stride = stride;
}

;;SETTER
static inline fn ArrColl_setCapacity(CollectionData *c, u32 cap)
{
    (*c).capacity = cap;
}

;;SETTER
static inline fn ArrColl_setHead(CollectionData *c, u32 head)
{
    (*c).head = head;
}

;;SETTER
static inline fn ArrColl_setExhaustionCount(CollectionData *c, u64 count)
{
    (*c).exhaustionCount = count;
}

;;SETTER
static inline fn ArrColl_setExhaustionReported(CollectionData *c, bool rep)
{
    (*c).exhaustionReported = rep;
}

;;GETTER
static inline u8 *ArrColl_data(const CollectionData *c)
{
    return (*c).data;
}

;;SETTER
static inline fn ArrColl_setData(CollectionData *c, u8 *data)
{
    (*c).data = data;
}

;;GETTER
static inline CollectionData *Arr_base(ArrayData *self)
{
    return &(*self).base;
}

;;GETTER
static inline const CollectionData *Arr_baseConst(const ArrayData *self)
{
    return &(*self).base;
}

;;GETTER
static inline MemoryArena *Arr_arena(const ArrayData *self)
{
    return (*self).arena;
}

;;GETTER
static inline ElementLayout Arr_layout(const ArrayData *self)
{
    return (*self).layout;
}

;;GETTER
static inline CollectionData *Arr2_base(Array2DData *self)
{
    return &(*self).base;
}

;;GETTER
static inline MemoryArena *Arr2_arena(const Array2DData *self)
{
    return (*self).arena;
}

;;GETTER
static inline ElementLayout Arr2_layout(const Array2DData *self)
{
    return (*self).layout;
}

;;GETTER
static inline bytes Arr2_width(const Array2DData *self)
{
    return (*self).width;
}

;;GETTER
static inline bytes Arr2_height(const Array2DData *self)
{
    return (*self).height;
}

;;GETTER
static inline CollectionData *Arr3_base(Array3DData *self)
{
    return &(*self).base;
}

;;GETTER
static inline MemoryArena *Arr3_arena(const Array3DData *self)
{
    return (*self).arena;
}

;;GETTER
static inline ElementLayout Arr3_layout(const Array3DData *self)
{
    return (*self).layout;
}

;;GETTER
static inline bytes Arr3_width(const Array3DData *self)
{
    return (*self).width;
}

;;GETTER
static inline bytes Arr3_height(const Array3DData *self)
{
    return (*self).height;
}

;;GETTER
static inline bytes Arr3_depth(const Array3DData *self)
{
    return (*self).depth;
}

;;SETTER
static inline fn Array_setArena(ArrayData *self, MemoryArena *arena)
{
    (*self).arena = arena;
}

;;SETTER
static inline fn Array_setLayout(ArrayData *self, ElementLayout layout)
{
    (*self).layout = layout;
}

;;GETTER
static inline ElementLayout Array_layoutField(const ArrayData *self)
{
    return (*self).layout;
}

;;SETTER
static inline fn Array2D_setArena(Array2DData *self, MemoryArena *arena)
{
    (*self).arena = arena;
}

;;SETTER
static inline fn Array2D_setLayout(Array2DData *self, ElementLayout layout)
{
    (*self).layout = layout;
}

;;GETTER
static inline ElementLayout Array2D_layoutField(const Array2DData *self)
{
    return (*self).layout;
}

;;SETTER
static inline fn Array2D_setWidth(Array2DData *self, bytes width)
{
    (*self).width = width;
}

;;SETTER
static inline fn Array2D_setHeight(Array2DData *self, bytes height)
{
    (*self).height = height;
}

;;SETTER
static inline fn Array3D_setArena(Array3DData *self, MemoryArena *arena)
{
    (*self).arena = arena;
}

;;SETTER
static inline fn Array3D_setLayout(Array3DData *self, ElementLayout layout)
{
    (*self).layout = layout;
}

;;GETTER
static inline ElementLayout Array3D_layoutField(const Array3DData *self)
{
    return (*self).layout;
}

;;SETTER
static inline fn Array3D_setWidth(Array3DData *self, bytes width)
{
    (*self).width = width;
}

;;SETTER
static inline fn Array3D_setHeight(Array3DData *self, bytes height)
{
    (*self).height = height;
}

;;SETTER
static inline fn Array3D_setDepth(Array3DData *self, bytes depth)
{
    (*self).depth = depth;
}

static fn initCollection(CollectionData *c, u64 typeId, u32 elementClass, bytes stride, bytes count, u8 *data)
{
    ArrColl_setTypeId(c, typeId);
    ArrColl_setActiveCount(c, (u32) count);
    ArrColl_setElementClass(c, elementClass);
    ArrColl_setStride(c, (u32) stride);
    ArrColl_setCapacity(c, (u32) count);
    ArrColl_setHead(c, 0);
    ArrColl_setExhaustionCount(c, 0);
    ArrColl_setExhaustionReported(c, false);
    ArrColl_setData(c, data);
}

static fn formatWrite(utf8 *dest, bytes cap, bool *outTruncated, i32 needed)
{
    if(outTruncated)
        *outTruncated = needed < 0 || (bytes) needed >= cap;

    if(cap > 0 && needed < 0)
        dest[0] = '\0';
}

;;CONSTRUCTOR
any Array_allocRaw(ElementLayout layout, bytes count, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("arrayOf: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return nullptr;
    }

    if(count == 0)
        return nullptr;

    bytes totalBytes = 0;

    if(ckd_mul(&totalBytes, count, ElementLayout_stride(layout))) {
        (discard) Struct_reportConstructionExhaustion("arrayOf", SIZE_MAX);

        return nullptr;
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return nullptr;

    any block = MemoryArena_alloc(targetArena, TYPE_ARRAY, totalBytes);

    if(!block) {
        (discard) Struct_reportConstructionExhaustion("arrayOf", totalBytes);

        return nullptr;
    }

    memset(block, 0, totalBytes);

    return block;
}

any Array_resizeRaw(any ptr, bytes stride, bytes alignment, bytes newCount)
{
    if(stride == 0 || alignment == 0 || alignment > MEMORY_PAYLOAD_ALIGN || (stride % alignment) != 0) {
        THROW("arrayResize: invalid element layout (stride=%zu, align=%zu)", stride, alignment);

        return nullptr;
    }

    if(!ptr)
        return Array_allocRaw(ElementLayout_make(stride, alignment, "raw"), newCount, Re_arena());

    if(newCount == 0) {
        (discard) Memory_freeRaw(ptr);

        return nullptr;
    }

    bytes oldBytes = Memory_length(ptr);
    bytes newBytes = 0;

    if(ckd_mul(&newBytes, newCount, stride)) {
        (discard) Struct_reportConstructionExhaustion("arrayResize", SIZE_MAX);

        return nullptr;
    }

    any resized = Memory_realloc(ptr, newBytes);

    if(!resized)
        return nullptr;

    if(newBytes > oldBytes)
        memset(((u8*) resized) + oldBytes, 0, newBytes - oldBytes);

    return resized;
}

;;HOTCODE
bytes Array_rawLength(const_any ptr, bytes stride)
{
    if(!ptr || stride == 0)
        return 0;

    return Memory_length((any) ptr) / stride;
}

;;DECONSTRUCT
fn Array_freeRaw(any ptr)
{
    if(!ptr)
        return;

    (discard) Memory_freeRaw(ptr);
}

;;DECONSTRUCT
fn Array_freeRawIn(MemoryArena *arena, any ptr)
{
    if(!ptr)
        return;

    if(arena) {
        (discard) MemoryArena_free(arena, ptr);
    } else {
        (discard) Memory_freeRaw(ptr);
    }
}

;;CONSTRUCTOR
Array Array_newLayout(ElementLayout layout, bytes length, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("Array: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return Array_zero();
    }

    if(length > (bytes) UINT32_MAX || ElementLayout_stride(layout) > (bytes) UINT32_MAX) {
        (discard) Struct_reportConstructionExhaustion("Array", length);

        return Array_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Array_zero();

    ArrayData *array = (ArrayData*) Memory_alloc(TYPE_ARRAY, targetArena, sizeof(ArrayData));

    if(!array) {
        (discard) Struct_reportConstructionExhaustion("Array", sizeof(ArrayData));

        return Array_zero();
    }

    u8 *data = nullptr;
    bytes stride = ElementLayout_stride(layout);

    if(length > 0) {
        bytes byteCount = 0;

        if(ckd_mul(&byteCount, length, stride)) {
            (discard) Struct_reportConstructionExhaustion("Array", SIZE_MAX);
            (discard) MemoryArena_free(targetArena, array);

            return Array_zero();
        }

        data = (u8*) Memory_alloc(TYPE_ARRAY, targetArena, byteCount);

        if(!data) {
            (discard) Struct_reportConstructionExhaustion("Array", byteCount);
            (discard) MemoryArena_free(targetArena, array);

            return Array_zero();
        }

        memset(data, 0, byteCount);
    }

    initCollection((CollectionData*) array, TYPE_ARRAY, 0, stride, length, data);
    Array_setArena(array, targetArena);
    Array_setLayout(array, layout);

    Array out;
    out.id = TYPE_ARRAY;
    out.pointer = array;

    return out;
}

;;CONSTRUCTOR
Array Array_2(u32 elementClass, bytes length)
{
    bytes stride = Stride_get(elementClass);
    ElementLayout layout = ElementLayout_make(stride, 0, "ArrayElement");
    Array array = Array_newLayout(layout, length, Re_arena());

    if(array.pointer)
        ArrColl_setElementClass((CollectionData*) array.pointer, elementClass);

    return array;
}

;;DECONSTRUCT
fn Array_releaseBacking(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return;

    MemoryArena *arena = Arr_arena(x);
    u8 *data = ArrColl_data(Arr_base(x));

    if(data) {
        ArrColl_setData(Arr_base(x), nullptr);
        (discard) MemoryArena_free(arena, data);
    }
}

;;HOTCODE
any Array_get(Array array, bytes index)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return nullptr;

    const CollectionData *c = Arr_baseConst(x);

    if(index >= (bytes) ArrColl_activeCount(c))
        return nullptr;

    u8 *data = ArrColl_data(c);

    if(!data)
        return nullptr;

    bytes offset = 0;

    if(ckd_mul(&offset, index, ElementLayout_stride(Arr_layout(x))))
        return nullptr;

    return data + offset;
}

bool Array_copyOut(Array array, bytes index, any dest, bytes elemBytes, string typeName)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED || !dest)
        return false;

    bytes stride = ElementLayout_stride(Arr_layout(x));

    if(elemBytes != stride) {
        THROW("Array_getAs: size mismatch for '%s' (%zu bytes) on Array<%s> (%zu bytes)",
              typeName ? typeName : "unknown",
              elemBytes,
              ElementLayout_typeName(Arr_layout(x)),
              stride);

        return false;
    }

    any slot = Array_get(array, index);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

bool Array_setBytes(Array array, bytes index, const_any src, bytes elemBytes)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr_layout(x));

    if(elemBytes != stride) {
        THROW("Array_set: value width %zu does not match Array<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr_layout(x)),
              stride);

        return false;
    }

    any slot = Array_get(array, index);

    if(!slot)
        return false;

    memcpy(slot, src, elemBytes);

    return true;
}

bool Array_setPtr(Array array, bytes index, const_any src)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED || !src)
        return false;

    return Array_setBytes(array, index, src, ElementLayout_stride(Arr_layout(x)));
}

bool Array_fillBytes(Array array, const_any src, bytes elemBytes)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr_layout(x));

    if(elemBytes != stride) {
        THROW("Array_fill: value width %zu does not match Array<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr_layout(x)),
              stride);

        return false;
    }

    bytes count = (bytes) ArrColl_activeCount(Arr_base(x));
    u8 *data = ArrColl_data(Arr_base(x));

    if(!data)
        return count == 0;

    for(bytes i = 0; i < count; i++)
        memcpy(data + (i * stride), src, stride);

    return true;
}

;;CHECKER
TryValue Array_getTry(Array array, bytes index)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED) {
        THROW("array getTry: null array");

        return TryValue_error(TRY_NULL_ARG);
    }

    bytes activeCount = (bytes) ArrColl_activeCount(Arr_base(x));

    if(index >= activeCount) {
        THROW("array getTry: index %zu out of range (count %zu)", index, activeCount);

        return TryValue_error(TRY_BOUNDS);
    }

    return TryValue_ok(Collection_readSlot(Collection_of(array), index));
}

u8 *Array_slot(Array array, bytes index)
{
    return (u8*) Array_get(array, index);
}

bool Array_isEmpty(Array array)
{
    return Array_count(array) == 0;
}

bytes Array_count(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return 0;

    return (bytes) ArrColl_activeCount(Arr_base(x));
}

bytes Array_size(Array array)
{
    return Array_count(array);
}

bytes Array_length(Array array)
{
    return Array_count(array);
}

bytes Array_capacity(Array array)
{
    return Array_count(array);
}

u32 Array_elementClassId(Array array)
{
    return Collection_elementClassId(Collection_of(array));
}

bytes Array_stride(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_stride(Array_layoutField(x));
}

bytes Array_alignment(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_alignment(Array_layoutField(x));
}

string Array_typeName(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return "nullptr";

    return ElementLayout_typeName(Array_layoutField(x));
}

u8 *Array_data(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return nullptr;

    return ArrColl_data(Arr_base(x));
}

u8 *Array_dataBuffer(Array array)
{
    return Array_data(array);
}

;;GETTER
MemoryArena *Array_arena(Array array)
{
    ArrayData *x = array.pointer;
    if(!x || x == FREED)
        return nullptr;

    return Arr_arena(x);
}

fn Array_toString(Array self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    ArrayData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array(nullptr)"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array<%s>(length=%zu)", Array_typeName(self), Array_count(self)));
}

fn Array_toStringStruct(Array self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    ArrayData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array{nullptr}"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array{type=%s, stride=%zu, align=%zu, length=%zu}",
                         Array_typeName(self), Array_stride(self), Array_alignment(self), Array_count(self)));
}

;;CONSTRUCTOR
Array2D Array2D_newLayout(ElementLayout layout, bytes width, bytes height, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("Array2D: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return Array2D_zero();
    }

    if(width == 0 || height == 0)
        return Array2D_zero();

    bytes totalCells = 0;

    if(ckd_mul(&totalCells, width, height) || totalCells > (bytes) UINT32_MAX) {
        (discard) Struct_reportConstructionExhaustion("Array2D", SIZE_MAX);

        return Array2D_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Array2D_zero();

    Array2DData *self = (Array2DData*) Memory_alloc(TYPE_ARRAY_2D, targetArena, sizeof(Array2DData));

    if(!self) {
        (discard) Struct_reportConstructionExhaustion("Array2D", sizeof(Array2DData));

        return Array2D_zero();
    }

    u8 *data = nullptr;
    bytes stride = ElementLayout_stride(layout);

    if(totalCells > 0) {
        bytes byteCount = 0;

        if(ckd_mul(&byteCount, totalCells, stride)) {
            (discard) Struct_reportConstructionExhaustion("Array2D", SIZE_MAX);
            (discard) MemoryArena_free(targetArena, self);

            return Array2D_zero();
        }

        data = (u8*) Memory_alloc(TYPE_ARRAY_2D, targetArena, byteCount);

        if(!data) {
            (discard) Struct_reportConstructionExhaustion("Array2D", byteCount);
            (discard) MemoryArena_free(targetArena, self);

            return Array2D_zero();
        }

        memset(data, 0, byteCount);
    }

    initCollection((CollectionData*) self, TYPE_ARRAY_2D, 0, stride, totalCells, data);
    Array2D_setArena(self, targetArena);
    Array2D_setLayout(self, layout);
    Array2D_setWidth(self, width);
    Array2D_setHeight(self, height);

    Array2D out;
    out.id = TYPE_ARRAY_2D;
    out.pointer = self;

    return out;
}

;;DECONSTRUCT
fn Array2D_releaseBacking(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return;

    MemoryArena *arena = Arr2_arena(x);
    u8 *data = ArrColl_data(Arr2_base(x));

    if(data) {
        ArrColl_setData(Arr2_base(x), nullptr);
        (discard) MemoryArena_free(arena, data);
    }
}

;;HOTCODE
any Array2D_get(Array2D self, bytes x, bytes y)
{
    Array2DData *d = self.pointer;
    if(!d || d == FREED)
        return nullptr;

    bytes w = Arr2_width(d);
    bytes h = Arr2_height(d);

    if(x >= w || y >= h)
        return nullptr;

    u8 *data = ArrColl_data(Arr2_base(d));

    if(!data)
        return nullptr;

    bytes index = (y * w) + x;

    return data + (index * ElementLayout_stride(Arr2_layout(d)));
}

bool Array2D_copyOut(Array2D self, bytes x, bytes y, any dest, bytes elemBytes, string typeName)
{
    Array2DData *d = self.pointer;
    if(!d || d == FREED || !dest)
        return false;

    bytes stride = ElementLayout_stride(Arr2_layout(d));

    if(elemBytes != stride) {
        THROW("Array2D_getAs: size mismatch for '%s' (%zu bytes) on Array2D<%s> (%zu bytes)",
              typeName ? typeName : "unknown",
              elemBytes,
              ElementLayout_typeName(Arr2_layout(d)),
              stride);

        return false;
    }

    any slot = Array2D_get(self, x, y);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

bool Array2D_setBytes(Array2D self, bytes x, bytes y, const_any src, bytes elemBytes)
{
    Array2DData *d = self.pointer;
    if(!d || d == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr2_layout(d));

    if(elemBytes != stride) {
        THROW("Array2D_set: value width %zu does not match Array2D<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr2_layout(d)),
              stride);

        return false;
    }

    any slot = Array2D_get(self, x, y);

    if(!slot)
        return false;

    memcpy(slot, src, elemBytes);

    return true;
}

bool Array2D_fillBytes(Array2D self, const_any src, bytes elemBytes)
{
    Array2DData *d = self.pointer;
    if(!d || d == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr2_layout(d));

    if(elemBytes != stride) {
        THROW("Array2D_fill: value width %zu does not match Array2D<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr2_layout(d)),
              stride);

        return false;
    }

    bytes count = Arr2_width(d) * Arr2_height(d);
    u8 *data = ArrColl_data(Arr2_base(d));

    if(!data)
        return count == 0;

    for(bytes i = 0; i < count; i++)
        memcpy(data + (i * stride), src, stride);

    return true;
}

;;GETTER
bytes Array2D_width(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr2_width(x);
}

;;GETTER
bytes Array2D_height(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr2_height(x);
}

bytes Array2D_count(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr2_width(x) * Arr2_height(x);
}

bytes Array2D_stride(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_stride(Array2D_layoutField(x));
}

string Array2D_typeName(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return "nullptr";

    return ElementLayout_typeName(Array2D_layoutField(x));
}

u8 *Array2D_data(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return ArrColl_data(Arr2_base(x));
}

;;GETTER
MemoryArena *Array2D_arena(Array2D self)
{
    Array2DData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return Arr2_arena(x);
}

fn Array2D_toString(Array2D self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    Array2DData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array2D(nullptr)"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array2D<%s>(%zux%zu)",
                         Array2D_typeName(self), Array2D_width(self), Array2D_height(self)));
}

fn Array2D_toStringStruct(Array2D self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    Array2DData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array2D{nullptr}"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array2D{type=%s, stride=%zu, width=%zu, height=%zu}",
                         Array2D_typeName(self), Array2D_stride(self), Array2D_width(self), Array2D_height(self)));
}

;;CONSTRUCTOR
Array3D Array3D_newLayout(ElementLayout layout, bytes width, bytes height, bytes depth, MemoryArena *arena)
{
    if(!ElementLayout_isValid(layout)) {
        THROW("Array3D: invalid layout for '%s' (stride=%zu, align=%zu)",
              ElementLayout_typeName(layout),
              ElementLayout_stride(layout),
              ElementLayout_alignment(layout));

        return Array3D_zero();
    }

    if(width == 0 || height == 0 || depth == 0)
        return Array3D_zero();

    bytes sliceCells = 0;
    bytes totalCells = 0;

    if(ckd_mul(&sliceCells, width, height)
       || ckd_mul(&totalCells, sliceCells, depth)
       || totalCells > (bytes) UINT32_MAX) {
        (discard) Struct_reportConstructionExhaustion("Array3D", SIZE_MAX);

        return Array3D_zero();
    }

    MemoryArena *targetArena = arena ? arena : Re_arena();

    if(!targetArena)
        return Array3D_zero();

    Array3DData *self = (Array3DData*) Memory_alloc(TYPE_ARRAY_3D, targetArena, sizeof(Array3DData));

    if(!self) {
        (discard) Struct_reportConstructionExhaustion("Array3D", sizeof(Array3DData));

        return Array3D_zero();
    }

    u8 *data = nullptr;
    bytes stride = ElementLayout_stride(layout);

    if(totalCells > 0) {
        bytes byteCount = 0;

        if(ckd_mul(&byteCount, totalCells, stride)) {
            (discard) Struct_reportConstructionExhaustion("Array3D", SIZE_MAX);
            (discard) MemoryArena_free(targetArena, self);

            return Array3D_zero();
        }

        data = (u8*) Memory_alloc(TYPE_ARRAY_3D, targetArena, byteCount);

        if(!data) {
            (discard) Struct_reportConstructionExhaustion("Array3D", byteCount);
            (discard) MemoryArena_free(targetArena, self);

            return Array3D_zero();
        }

        memset(data, 0, byteCount);
    }

    initCollection((CollectionData*) self, TYPE_ARRAY_3D, 0, stride, totalCells, data);
    Array3D_setArena(self, targetArena);
    Array3D_setLayout(self, layout);
    Array3D_setWidth(self, width);
    Array3D_setHeight(self, height);
    Array3D_setDepth(self, depth);

    Array3D out;
    out.id = TYPE_ARRAY_3D;
    out.pointer = self;

    return out;
}

;;DECONSTRUCT
fn Array3D_releaseBacking(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return;

    MemoryArena *arena = Arr3_arena(x);
    u8 *data = ArrColl_data(Arr3_base(x));

    if(data) {
        ArrColl_setData(Arr3_base(x), nullptr);
        (discard) MemoryArena_free(arena, data);
    }
}

;;HOTCODE
any Array3D_get(Array3D self, bytes x, bytes y, bytes z)
{
    Array3DData *d3 = self.pointer;
    if(!d3 || d3 == FREED)
        return nullptr;

    bytes w = Arr3_width(d3);
    bytes h = Arr3_height(d3);
    bytes d = Arr3_depth(d3);

    if(x >= w || y >= h || z >= d)
        return nullptr;

    u8 *data = ArrColl_data(Arr3_base(d3));

    if(!data)
        return nullptr;

    bytes index = (((z * h) + y) * w) + x;

    return data + (index * ElementLayout_stride(Arr3_layout(d3)));
}

bool Array3D_copyOut(Array3D self, bytes x, bytes y, bytes z, any dest, bytes elemBytes, string typeName)
{
    Array3DData *d3 = self.pointer;
    if(!d3 || d3 == FREED || !dest)
        return false;

    bytes stride = ElementLayout_stride(Arr3_layout(d3));

    if(elemBytes != stride) {
        THROW("Array3D_getAs: size mismatch for '%s' (%zu bytes) on Array3D<%s> (%zu bytes)",
              typeName ? typeName : "unknown",
              elemBytes,
              ElementLayout_typeName(Arr3_layout(d3)),
              stride);

        return false;
    }

    any slot = Array3D_get(self, x, y, z);

    if(!slot)
        return false;

    memcpy(dest, slot, elemBytes);

    return true;
}

bool Array3D_setBytes(Array3D self, bytes x, bytes y, bytes z, const_any src, bytes elemBytes)
{
    Array3DData *d3 = self.pointer;
    if(!d3 || d3 == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr3_layout(d3));

    if(elemBytes != stride) {
        THROW("Array3D_set: value width %zu does not match Array3D<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr3_layout(d3)),
              stride);

        return false;
    }

    any slot = Array3D_get(self, x, y, z);

    if(!slot)
        return false;

    memcpy(slot, src, elemBytes);

    return true;
}

bool Array3D_fillBytes(Array3D self, const_any src, bytes elemBytes)
{
    Array3DData *d3 = self.pointer;
    if(!d3 || d3 == FREED || !src)
        return false;

    bytes stride = ElementLayout_stride(Arr3_layout(d3));

    if(elemBytes != stride) {
        THROW("Array3D_fill: value width %zu does not match Array3D<%s> stride %zu",
              elemBytes,
              ElementLayout_typeName(Arr3_layout(d3)),
              stride);

        return false;
    }

    bytes count = Arr3_width(d3) * Arr3_height(d3) * Arr3_depth(d3);
    u8 *data = ArrColl_data(Arr3_base(d3));

    if(!data)
        return count == 0;

    for(bytes i = 0; i < count; i++)
        memcpy(data + (i * stride), src, stride);

    return true;
}

;;GETTER
bytes Array3D_width(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr3_width(x);
}

;;GETTER
bytes Array3D_height(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr3_height(x);
}

;;GETTER
bytes Array3D_depth(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr3_depth(x);
}

bytes Array3D_count(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return Arr3_width(x) * Arr3_height(x) * Arr3_depth(x);
}

bytes Array3D_stride(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return 0;

    return ElementLayout_stride(Array3D_layoutField(x));
}

string Array3D_typeName(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return "nullptr";

    return ElementLayout_typeName(Array3D_layoutField(x));
}

u8 *Array3D_data(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return ArrColl_data(Arr3_base(x));
}

;;GETTER
MemoryArena *Array3D_arena(Array3D self)
{
    Array3DData *x = self.pointer;
    if(!x || x == FREED)
        return nullptr;

    return Arr3_arena(x);
}

fn Array3D_toString(Array3D self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    Array3DData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array3D(nullptr)"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array3D<%s>(%zux%zux%zu)",
                         Array3D_typeName(self), Array3D_width(self),
                         Array3D_height(self), Array3D_depth(self)));
}

fn Array3D_toStringStruct(Array3D self, utf8 *dest, bytes cap, bool *outTruncated)
{
    if(!dest || cap == 0) {
        if(outTruncated)
            *outTruncated = true;

        return;
    }

    Array3DData *x = self.pointer;
    if(!x || x == FREED) {
        formatWrite(dest, cap, outTruncated, snprintf(dest, cap, "Array3D{nullptr}"));

        return;
    }

    formatWrite(dest, cap, outTruncated,
                snprintf(dest, cap, "Array3D{type=%s, stride=%zu, width=%zu, height=%zu, depth=%zu}",
                         Array3D_typeName(self), Array3D_stride(self), Array3D_width(self),
                         Array3D_height(self), Array3D_depth(self)));
}
