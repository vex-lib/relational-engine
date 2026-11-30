#ifndef RE_TEST_EDGE_MATRIX_VECTORS_H
#define RE_TEST_EDGE_MATRIX_VECTORS_H

#include "vex.h"

#define EDGE_RE_PAIRWISE_COUNT 48u

/**
 * Generated t=2 pairwise covering array for preset 're'.
 * Full (2+e)^k space: 15000 | 2^k core: 64 | pairwise vectors: 48.
 *
 * u8 allocKindMode    - 0=off_slab_small, 1=on_span_large, 2=zero_bytes, 3=oversize_overflow, 4=budget_oom
 * u8 freeOpMode       - 0=off_live, 1=on_single_free, 2=double_free, 3=freed_sentinel, 4=interior_ptr, 5=wrong_arena
 * u8 reactiveOpMode   - 0=off_none, 1=on_rset_hook, 2=same_val_noop, 3=unhook_then_set, 4=tombstone_free
 * u8 stringValMode    - 0=off_empty, 1=on_ascii, 2=nullptr, 3=invalid_utf8, 4=huge_4k
 * u8 varcharLimitMode - 0=off_0, 1=on_exact, 2=limit_plus_1, 3=format_convert
 * u8 ioModeMode       - 0=off_none, 1=on_read_write, 2=null_path, 3=neg_seek, 4=missing_file
 */
typedef struct ReEdgeVector {
    u8 allocKindMode;
    u8 freeOpMode;
    u8 reactiveOpMode;
    u8 stringValMode;
    u8 varcharLimitMode;
    u8 ioModeMode;
} ReEdgeVector;

/**
 * Covering array of 48 t=2 pairwise vectors for preset 're'.
 */
static const ReEdgeVector g_reEdgePairwise[EDGE_RE_PAIRWISE_COUNT] = {
    { 3, 3, 0, 4, 0, 2 },
    { 2, 1, 4, 2, 1, 4 },
    { 1, 2, 1, 3, 3, 4 },
    { 4, 3, 2, 3, 2, 3 },
    { 0, 0, 1, 0, 0, 1 },
    { 1, 4, 3, 1, 1, 3 },
    { 3, 5, 3, 2, 3, 0 },
    { 4, 2, 4, 0, 2, 2 },
    { 4, 1, 3, 4, 0, 1 },
    { 0, 0, 4, 3, 3, 3 },
    { 2, 0, 1, 1, 2, 0 },
    { 0, 4, 0, 1, 2, 4 },
    { 1, 3, 2, 2, 0, 0 },
    { 0, 3, 4, 4, 1, 0 },
    { 2, 5, 3, 3, 2, 2 },
    { 4, 4, 2, 1, 3, 2 },
    { 3, 2, 0, 2, 1, 1 },
    { 1, 1, 2, 4, 2, 4 },
    { 3, 3, 3, 0, 3, 4 },
    { 2, 4, 0, 4, 3, 3 },
    { 1, 5, 0, 3, 2, 1 },
    { 4, 5, 2, 3, 1, 4 },
    { 2, 5, 4, 1, 0, 1 },
    { 3, 1, 1, 3, 1, 0 },
    { 3, 5, 4, 2, 2, 3 },
    { 0, 4, 1, 2, 3, 2 },
    { 2, 2, 3, 0, 0, 4 },
    { 4, 4, 1, 4, 0, 0 },
    { 0, 1, 0, 0, 0, 3 },
    { 3, 0, 2, 2, 1, 2 },
    { 1, 0, 4, 4, 0, 4 },
    { 2, 2, 2, 0, 1, 4 },
    { 4, 2, 1, 2, 2, 3 },
    { 3, 4, 4, 3, 0, 1 },
    { 2, 3, 1, 3, 3, 1 },
    { 0, 5, 2, 4, 2, 0 },
    { 0, 2, 0, 3, 1, 0 },
    { 4, 1, 0, 3, 0, 2 },
    { 2, 5, 1, 0, 0, 2 },
    { 4, 0, 3, 1, 2, 1 },
    { 3, 3, 1, 1, 0, 1 },
    { 1, 0, 0, 1, 2, 2 },
    { 0, 1, 3, 1, 0, 2 },
    { 1, 2, 4, 1, 2, 1 },
    { 1, 4, 4, 0, 3, 0 },
    { 0, 4, 2, 4, 1, 1 },
    { 3, 1, 4, 0, 3, 0 },
    { 1, 2, 1, 4, 1, 3 }
};

#endif
