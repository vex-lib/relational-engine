#ifndef RE_IO_THREAD_H
#define RE_IO_THREAD_H

/**
 * io/io_thread.h -- dedicated background IO worker thread owned by re.
 * Keeps blocking filesystem operations and out-of-process OS file dialogs
 * completely off Thread 0, parking at 0% CPU when the queue is empty.
 */

#include "vex.h"

;;CLASSNAME("IoThread")

typedef struct IoThread IoThread;
typedef fn (*IoTaskFn)(any userdata);

IoThread *IoThread_0();
#define IoThread(...) CONSTRUCTOR_DISPATCH(IoThread, __VA_ARGS__)
fn IoThread_destroy(IoThread *io);

IoThread *IoThread_default();
fn IoThread_shutdownDefault();

bool IoThread_submit(IoThread *io, IoTaskFn taskFn, any userdata);
bool IoThread_submitDefault(IoTaskFn taskFn, any userdata);
bool IoThread_isRunning(const IoThread *io);
u32 IoThread_pendingCount(const IoThread *io);

#endif
