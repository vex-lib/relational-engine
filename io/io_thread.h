#ifndef RE_IO_THREAD_H
#define RE_IO_THREAD_H

/**
 * io/io_thread.h -- dedicated background IO worker thread owned by re.
 * Keeps blocking filesystem operations and out-of-process OS file dialogs
 * completely off Thread 0, parking at 0% CPU when the queue is empty.
 */

#include "vex.h"
#include "nio/mem.h"

;;CLASSNAME("IoThread")
CLASS(IoThread);

typedef fn (*IoTaskFn)(any userdata);

static inline IoThread IoThread_zero()
{
    IoThread io;
    io.id = 0;
    io.pointer = nullptr;
    return io;
}

IoThread IoThread_0();
#define IoThread(...) CONSTRUCTOR_DISPATCH(IoThread, __VA_ARGS__)
fn IoThread_releaseBacking(IoThread io);
#define IoThread_destroy(obj) ({ \
    IoThread_releaseBacking(obj); \
    Object_free(obj); \
})

IoThread IoThread_default();
fn IoThread_shutdownDefault();

bool IoThread_submit(IoThread io, IoTaskFn taskFn, any userdata);
bool IoThread_submitDefault(IoTaskFn taskFn, any userdata);
bool IoThread_isRunning(IoThread io);
u32 IoThread_pendingCount(IoThread io);

#endif
