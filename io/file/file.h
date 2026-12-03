#ifndef IO_FILE_FILE_H
#define IO_FILE_FILE_H

#include "vex.h"
#include "lang/annotation.h"
#include "lang/primitive.h"
#include "nio/mem.h"
#include "type/re_type.h"

#define TYPE_FILE_SINGLETON       Type_make(PROJ_RELATIONAL_ENGINE, FORM_SINGLETON, 3u)
#define TYPE_FILEPTR_SINGLETON    Type_make(PROJ_RELATIONAL_ENGINE, FORM_SINGLETON, 10u)
#define TYPE_FINDEX_SINGLETON     Type_make(PROJ_RELATIONAL_ENGINE, FORM_SINGLETON, 11u)

/**
 * io/file/file.h, the File class and file-view / file-index types, ported from io/File.java.
 *
 * A self-describing memory block wrapping a stdio stream: name, handle, cached
 * size, read/write cursor, and mode. Reads and writes move Bytes straight
 * between the file and caller-owned memory. Mode flags mirror the legacy
 * ForeignMemory FILE_MODE_* set. Creates parent directories when CREATE is set.
 *
 * FilePtr is a non-owning view into file bytes (base + offset + length). It
 * borrows its base from a mapped region and never allocates or frees.
 * FIndex maps a 64-bit key hash to a (offset, length) record in a file over
 * arena-backed engine memory. Both live under the Relational Memory Law.
 */

#define FILE_MODE_READ     0x01u
#define FILE_MODE_WRITE    0x02u
#define FILE_MODE_APPEND   0x04u
#define FILE_MODE_CREATE   0x08u
#define FILE_MODE_TRUNCATE 0x10u

#define FILE_PATH_MAX 1024

;;CLASSNAME("File")
CLASS(File) {
    utf8 name[FILE_PATH_MAX];
    FILE *handle;
    i64 size;
    i64 position;
    u32 mode;
};

private inline File File_zero()
{
    File out;
    out.id = 0;
    out.pointer = nullptr;
    return out;
}

File File_open(string path, u32 mode);

bool File_releaseHandle(File f);
#define File_close(obj) ({ bool _ok = File_releaseHandle(obj); Object_free(obj); _ok; })

i64 File_read(File f, any dest, i64 max_len);

i64 File_write(File f, const_any src, i64 len);

bool File_seek(File f, i64 position);

i64 File_refreshSize(File f);

bool File_flush(File f);

FILE *File_handle(File f);
string File_name(File f);
i64 File_size(File f);
i64 File_pos(File f);
u32 File_mode(File f);
bool File_eof(File f);

bool File_exists(string path);
bool File_isDirectory(string path);
bool File_mkdirs(string path);
bool File_delete(string path);

/** --- FilePtr: non-owning view into file bytes ------------------------------- */

;;CLASSNAME("FilePtr")
typedef struct FilePtr {
    u8  *base;
    u64 offset;
    u64 length;
} FilePtr;

FilePtr FilePtr_from(any base, u64 offset, u64 length);
u8      *FilePtr_data(FilePtr self);
u64      FilePtr_length(FilePtr self);
u64      FilePtr_offset(FilePtr self);
bool     FilePtr_isEmpty(FilePtr self);

/** --- FIndex: key hash >> (offset, length) file index ------------------------- */

typedef struct FIndexSlot FIndexSlot;

;;CLASSNAME("FIndex")
typedef struct FIndex {
    FIndexSlot *slots;
    bytes capacity;
    bytes count;
    bytes used;
    MemoryArena *arena;
} FIndex;

FIndex FIndex_1(bytes initialCapacity);
FIndex FIndex_2(bytes initialCapacity, MemoryArena *arena);
#define FIndex(...) CONSTRUCTOR_DISPATCH(FIndex, __VA_ARGS__)
fn     FIndex_shutdown(FIndex *self);
bool     FIndex_find(FIndex *self, u64 keyHash, u64 *outOffset, u64 *outLength);
bool     FIndex_insert(FIndex *self, u64 keyHash, u64 offset, u64 length);
fn     FIndex_remove(FIndex *self, u64 keyHash);
u64      FIndex_count(const FIndex *self);
bool     FIndex_live(const FIndex *self);

/** --- FileWriter: buffered binary writer ------------------------------------- */

/**
 * io/file/file.h, the FileWriter class, ported from io/FileWriter.java.
 *
 * Buffered binary file writer used by Log on the writer thread. A 64 KB
 * stdio buffer coalesces records into large writes.
 */

#define FILEWRITER_BUFFER_SIZE (1 << 16)

;;CLASSNAME("FileWriter")
typedef struct FileWriter {
    FILE *out;
    bool open;
    u64 bytes_written;
    utf8 buffer[FILEWRITER_BUFFER_SIZE];
} FileWriter;

bool FileWriter_open(FileWriter *w, string path);

fn FileWriter_write(FileWriter *w, const u8 *data, bytes len);

fn FileWriter_flush(FileWriter *w);
fn FileWriter_close(FileWriter *w);

u64 FileWriter_bytesWritten(const FileWriter *w);

/** --- FileEventWatcher: cross-platform file event watcher --------------------- */

/**
 * io/file/file.h, cross-platform file event watcher.
 *
 * Watches a directory tree and delivers creation/modification/deletion/rename
 * events to a caller-supplied callback. macOS uses FSEvents (GCD-backed);
 * other platforms are stubs that report unsupported until implemented. The
 * watcher queues events and delivers them on the caller's thread via pump(),
 * so callbacks never run on the OS watcher thread, lock-safe for hotcwap.
 */

typedef enum FileEventType {
    FILE_EVENT_NONE     = 0,
    FILE_EVENT_CREATED  = 1 << 0,
    FILE_EVENT_MODIFIED = 1 << 1,
    FILE_EVENT_DELETED  = 1 << 2,
    FILE_EVENT_RENAMED  = 1 << 3,
    FILE_EVENT_ALL      = 15
} FileEventType;

typedef struct FileWatchProps {
    u32 latencyMs;
    u32 debounceMs;
    bool recursive;
    bool emitDirs;
    bool ignoreHidden;
    string const *ignorePatterns;
    bytes ignoreCount;
    string const *includeExtensions;
    bytes includeCount;
} FileWatchProps;

typedef struct FileWatchEvent {
    string path;
    string relativePath;
    FileEventType type;
    bool isDir;
    u64 timestampNs;
    i64 epochSeconds;
    i64 fileSize;
} FileWatchEvent;

typedef fn (*FileEventCallback)(string path, FileEventType type, any userdata);
typedef fn (*FileWatchCallback)(const FileWatchEvent *event, any userdata);

/**
 * Internal queued event record stored inside FileEventWatcher.
 */
typedef struct QueuedEvent {
    utf8 *path;
    FileEventType type;
    bool isDir;
    u64 timestampNs;
    i64 epochSeconds;
    i64 fileSize;
} QueuedEvent;

;;CLASSNAME("FileEventWatcher")
CLASS(FileEventWatcher);

private inline FileEventWatcher FileEventWatcher_zero()
{
    FileEventWatcher out;
    out.id = 0;
    out.pointer = nullptr;
    return out;
}

FileWatchProps FileWatchProps_defaults();

FileEventWatcher FileEventWatcher_4(string path, FileEventType mask,
                                    FileEventCallback callback, any userdata);
FileEventWatcher FileEventWatcher_5(string path, FileEventType mask,
                                    const FileWatchProps *props,
                                    FileWatchCallback callback, any userdata);
#define FileEventWatcher(...) CONSTRUCTOR_DISPATCH(FileEventWatcher, __VA_ARGS__)

bool FileEventWatcher_setProps(FileEventWatcher watcher, const FileWatchProps *props);
FileWatchProps FileEventWatcher_getProps(FileEventWatcher watcher);
string FileEventWatcher_getPath(FileEventWatcher watcher);
FileEventType FileEventWatcher_getMask(FileEventWatcher watcher);
bool FileEventWatcher_isRunning(FileEventWatcher watcher);
bytes FileEventWatcher_pendingCount(FileEventWatcher watcher);
bool FileEventWatcher_matchesPath(FileEventWatcher watcher, string path, bool isDir);
bool FileEventWatcher_pushSynthetic(FileEventWatcher watcher, string path,
                                    FileEventType type, bool isDir);

bool FileEventWatcher_start(FileEventWatcher watcher);

fn FileEventWatcher_stop(FileEventWatcher watcher);

fn FileEventWatcher_pump(FileEventWatcher watcher);

fn FileEventWatcher_releaseBacking(FileEventWatcher watcher);
#define FileEventWatcher_destroy(obj) ({ FileEventWatcher_releaseBacking(obj); Object_free(obj); })


fn HotFileSys_init();
fn HotFileSys_shutdown();
fn HotFileSys_pumpEvents();

#endif
