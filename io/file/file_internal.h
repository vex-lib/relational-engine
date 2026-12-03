#ifndef IO_FILE_FILE_INTERNAL_H
#define IO_FILE_FILE_INTERNAL_H

#include "io/file/file.h"
#include <pthread.h>

#if defined(VEX_PLATFORM_APPLE)
#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>
#endif

/**
 * Internal state layout for FileEventWatcherData.
 *
 * MemoryArena *arena          - backing arena for filters and event queue
 * utf8 *path                  - watched directory path
 * bytes pathLen               - byte length of path
 * FileEventType mask          - subscribed event mask
 * FileEventCallback legacyCallback - legacy callback
 * FileWatchCallback watchCallback  - rich watch callback
 * any userdata                - opaque user context
 * u32 latencyMs               - OS watch latency
 * u32 debounceMs              - coalescing window
 * bool recursive              - watch subdirectories
 * bool emitDirs               - emit directory events
 * bool ignoreHidden           - skip dot-prefixed paths
 * utf8 **ignorePatterns       - ignore pattern list
 * bytes ignoreCount           - ignore pattern count
 * utf8 **includeExtensions    - extension allowlist
 * bytes includeCount          - extension count
 * pthread_mutex_t mutex       - queue guard
 * QueuedEvent *queue          - pending event buffer
 * bytes queueCount            - queued event count
 * bytes queueCapacity         - queued event capacity
 * FSEventStreamRef stream     - macOS FSEvents stream
 * dispatch_queue_t dispatchQueue - macOS GCD queue
 * bool running                - active watch flag
 */
struct FileEventWatcherData {
    MemoryArena *arena;
    utf8 *path;
    bytes pathLen;
    FileEventType mask;
    FileEventCallback legacyCallback;
    FileWatchCallback watchCallback;
    any userdata;

    u32 latencyMs;
    u32 debounceMs;
    bool recursive;
    bool emitDirs;
    bool ignoreHidden;
    utf8 **ignorePatterns;
    bytes ignoreCount;
    utf8 **includeExtensions;
    bytes includeCount;

    pthread_mutex_t mutex;
    QueuedEvent *queue;
    bytes queueCount;
    bytes queueCapacity;

#if defined(VEX_PLATFORM_APPLE)
    FSEventStreamRef stream;
    dispatch_queue_t dispatchQueue;
#endif

    bool running;
};

#endif
