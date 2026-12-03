#ifndef RE_IO_THREAD_INTERNAL_H
#define RE_IO_THREAD_INTERNAL_H

#include "io/io_thread.h"
#include <pthread.h>

enum {
    IO_THREAD_QUEUE_CAP = 256u
};

/**
 * Single queued IO work item.
 *
 * IoTaskFn taskFn - callback executed on the background IO thread
 * any userdata    - caller-owned context passed to taskFn
 */
typedef struct IoTaskItem {
    IoTaskFn taskFn;
    any userdata;
} IoTaskItem;

/**
 * Internal state for re's dedicated background IoThread.
 *
 * thread worker             - OS worker thread handle
 * pthread_mutex_t mutex     - guards queue and stop flag
 * pthread_cond_t wakeCond   - wakes worker from 0% CPU idle park
 * IoTaskItem queue[]        - bounded ring buffer of pending IO tasks
 * u32 head                  - ring consumer index
 * u32 tail                  - ring producer index
 * u32 count                 - pending task count
 * bool running              - true while worker thread is alive
 * bool stopRequested        - true when teardown has been requested
 */
struct IoThreadData {
    thread worker;
    pthread_mutex_t mutex;
    pthread_cond_t wakeCond;
    IoTaskItem queue[IO_THREAD_QUEUE_CAP];
    u32 head;
    u32 tail;
    u32 count;
    bool running;
    bool stopRequested;
};

#endif
