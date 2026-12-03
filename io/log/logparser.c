#include "vex.h"
#include "io/log/log.h"
/** Production R2 I/O owner: Relational Engine; existing LogParser ABI preserved. */

#include <stdio.h>
#include <string.h>


;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: Logparser
 * ============================================================================
 * Read-only parser for the engine's binary log format: a 7-byte magic header
 * plus version and fixed LOGPARSER_RECORD_BYTES record size, followed by
 * fixed-size records of big-endian kind/timestamp/value fields. It streams
 * records through a caller-supplied LogRecordFn callback, counts records,
 * and formats one record into a caller buffer as "<ms> <name> <v0..v4>".
 * The parser owns no state beyond a stack header/record buffer and never
 * allocates on the parse path.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: Logparser (io/logparser.c)
 * ============================================================================
 * the LogParser class, ported from io/LogParser.java.
 *
 * STRUCT FIELDS: none, procedural (operates on binary log files on disk (read-only))
 *
 * FUNCTION REGISTRY:
 * ----------------------------------------------------------------------------
 * Core Functions:
 *   - LogParser_count(path)
 *   - LogParser_parse(path, handler, userdata)
 *   - LogParser_formatRecord(out, out_cap, kind, ts, base_ts, name, v0, v1, v2, v3, v4)
 *   - LogParser_kindName(kind)
 *
 * Getters:
 *   - LogParser_isLogFile(path)
 * ============================================================================
 */


/** logparser.c, LogParser port (Legacy: io/LogParser.java). */

static const u8 LOGPARSER_MAGIC[7] = { 0x41, 0x4E, 0x54, 0x49, 0x4C, 0x4F, 0x47 };

/** Decode a 32-bit big-endian integer from four input bytes. */
static u32 read_be32(const u8 *b) {
    return ((u32)b[0] << 24) | ((u32)b[1] << 16)
        | ((u32)b[2] << 8) | (u32)b[3];
}

/** Decode a 64-bit big-endian integer from eight input bytes. */
static i64 read_be64(const u8 *b) {
    u64 v = 0;

    for (i32 i = 0; i < 8; i++) 
        v = (v << 8) | (u64)b[i];

    return (i64)v;
}

/** Validate the format magic, version, and expected fixed record size. */
static bool is_log_header(const u8 *h) {
    for (i32 i = 0; i < 7; i++) 
        if (h[i] != LOGPARSER_MAGIC[i]) 
            return false;
    return h[7] == 0x01 && read_be32(h + 8) == LOGPARSER_RECORD_BYTES;
}

/** Open a path and determine whether its leading bytes form a supported log header. */
bool LogParser_isLogFile(string path) {
    File f = File_open(path, FILE_MODE_READ);

    if (!f.pointer) 
        return false;

    u8 h[LOGPARSER_HEADER_BYTES];

    i64 n = File_read(f, h, LOGPARSER_HEADER_BYTES);

    bool ok = n == LOGPARSER_HEADER_BYTES && is_log_header(h);

    File_close(f);

    return ok;
}

/** Return the number of complete records in a valid log, or -1 when its header cannot be read. */
i64 LogParser_count(string path) {
    File f = File_open(path, FILE_MODE_READ);

    if (!f.pointer) 
        return -1;

    i64 size = File_size(f);

    if (size < LOGPARSER_HEADER_BYTES) {
        File_close(f);

        return -1;
    }

    u8 h[LOGPARSER_HEADER_BYTES];

    if (File_read(f, h, LOGPARSER_HEADER_BYTES) != LOGPARSER_HEADER_BYTES
        || !is_log_header(h)) {
        File_close(f);

        return -1;
    }

    File_close(f);

    return (size - LOGPARSER_HEADER_BYTES) / LOGPARSER_RECORD_BYTES;
}

/** Stream complete decoded records to the callback and return the number delivered. */
i64 LogParser_parse(string path, LogRecordFn handler, any userdata) {
    if (!handler) 
        return -1;

    File f = File_open(path, FILE_MODE_READ);

    if (!f.pointer) 
        return -1;

    u8 h[LOGPARSER_HEADER_BYTES];

    if (File_read(f, h, LOGPARSER_HEADER_BYTES) != LOGPARSER_HEADER_BYTES
        || !is_log_header(h)) {
        File_close(f);

        return -1;
    }

    u8 rec[LOGPARSER_RECORD_BYTES];

    i64 count = 0;

    while (File_read(f, rec, LOGPARSER_RECORD_BYTES) == LOGPARSER_RECORD_BYTES) {
        handler(userdata,
                (i32)read_be32(rec),
                read_be64(rec + 4),
                read_be64(rec + 12),
                read_be64(rec + 20),
                read_be64(rec + 28),
                read_be64(rec + 36),
                read_be64(rec + 44));
        count++;
    }

    File_close(f);

    return count;
}

/** Format a record's relative timestamp, event name, and five values into the caller buffer. */
i32 LogParser_formatRecord(utf8 *out, bytes out_cap, i32 kind, i64 ts,
                           i64 base_ts, string name,
                           i64 v0, i64 v1, i64 v2,
                           i64 v3, i64 v4) {
    d64 ms = base_ts <= 0 ? 0.0 : (d64)(ts - base_ts) / 1000000.0;

    i64 rounded = (i64)(ms * 1000.0 + (ms >= 0 ? 0.5 : -0.5));

    i64 whole = rounded / 1000;

    i64 frac = rounded % 1000;

    if (frac < 0) 
        frac = -frac;

    i32 n = snprintf(out, out_cap, "%lld.%03lld ms  %s  %lld  %lld  %lld  %lld  %lld",
                     (i64)whole, (i64)frac,
                     name ? name : LogParser_kindName(kind),
                     (i64)v0, (i64)v1, (i64)v2,
                     (i64)v3, (i64)v4);
    if (n < 0 || (bytes)n >= out_cap) 
        return -1;

    return n;
}

/** Return the registered event name or a static kind#N fallback string. */
string LogParser_kindName(i32 kind) {
    switch (kind) {
        case 1:  return "produce";
        case 2:  return "present";
        case 3:  return "drop";
        case 10: return "keyDown";
        case 11: return "keyRepeat";
        case 12: return "keyUp";
        case 20: return "mouseDown";
        case 21: return "mouseUp";
        case 22: return "mouseMove";
        case 30: return "touchDown";
        case 31: return "touchUp";
        case 32: return "touchMove";
        case 33: return "touchCancel";
        default: {
            static utf8 fallback[32];
            snprintf(fallback, sizeof(fallback), "kind#%d", kind);
            return fallback;
        }
    }
}
