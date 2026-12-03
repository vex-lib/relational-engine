#include "vex.h"
#include "io/io_thread_internal.h"
#include "nio/mem.h"
#include "thread/re_thread.h"
#include "type/re_type.h"

#include <string.h>

#define TYPE_RE_IO_THREAD Type_make(PROJ_RELATIONAL_ENGINE, FORM_SINGLETON, 3u)

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: IoThread (re/io/io_thread.c)
 * ============================================================================
 * Dedicated background IO worker thread owned by Relational Engine. Executes
 * queued blocking IO tasks (including cross-platform OS file dialogs) off
 * Thread 0, parking on a condition variable at 0% CPU when idle.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * CLASS: IoThread (io/io_thread.c)
 * ============================================================================
 * Ring-buffered single background IO worker with lazy process-wide singleton.
 *
 * --CONSTRUCTORS-------------------------
 * public   IoThread_0                spawns a dedicated background IO thread
 *
 * --FUNCTIONS----------------------------
 * public   IoThread_destroy          stops, joins, and frees an IoThread
 * public   IoThread_default          returns lazy process-wide IoThread
 * public   IoThread_shutdownDefault  stops and destroys the default IoThread
 * public   IoThread_submit           enqueues one IO task onto io
 * public   IoThread_submitDefault    enqueues one IO task onto default thread
 * private  ioWorkerMain              worker loop draining queued IO tasks
 *
 * --GETTERS------------------------------
 * public   IoThread_isRunning        reports whether worker is live
 * public   IoThread_pendingCount     returns queued task count
 * ============================================================================
 */

static IoThread s_defaultIo = { 0 };
static pthread_mutex_t s_defaultLock = PTHREAD_MUTEX_INITIALIZER;

;;GETTER
static thread *ioWorkerPtr(IoThreadData *io)
{
    return &(*io).worker;
}

;;GETTER
static pthread_mutex_t *ioMutexPtr(IoThreadData *io)
{
    return &(*io).mutex;
}

;;GETTER
static pthread_cond_t *ioCondPtr(IoThreadData *io)
{
    return &(*io).wakeCond;
}

;;GETTER
static bool ioStopRequested(const IoThreadData *io)
{
    return (*io).stopRequested;
}

;;SETTER
static fn ioSetStopRequested(IoThreadData *io, bool stop)
{
    (*io).stopRequested = stop;
}

;;GETTER
static bool ioRunningRaw(const IoThreadData *io)
{
    return (*io).running;
}

;;SETTER
static fn ioSetRunning(IoThreadData *io, bool running)
{
    (*io).running = running;
}

;;GETTER
static u32 ioCountRaw(const IoThreadData *io)
{
    return (*io).count;
}

;;SETTER
static fn ioSetCount(IoThreadData *io, u32 count)
{
    (*io).count = count;
}

;;GETTER
static u32 ioHeadRaw(const IoThreadData *io)
{
    return (*io).head;
}

;;SETTER
static fn ioSetHead(IoThreadData *io, u32 head)
{
    (*io).head = head;
}

;;GETTER
static u32 ioTailRaw(const IoThreadData *io)
{
    return (*io).tail;
}

;;SETTER
static fn ioSetTail(IoThreadData *io, u32 tail)
{
    (*io).tail = tail;
}

;;GETTER
static IoTaskItem *ioQueueMut(IoThreadData *io)
{
    return (*io).queue;
}

;;SETTER
static fn ioItemSet(IoTaskItem *item, IoTaskFn taskFn, any userdata)
{
    (*item).taskFn = taskFn;
    (*item).userdata = userdata;
}

static fn ioWriteSlot(IoThreadData *io, u32 idx, IoTaskFn taskFn, any userdata)
{
    IoTaskItem *q = ioQueueMut(io);
    ioItemSet(&q[idx], taskFn, userdata);
}

;;GETTER
static IoTaskItem ioReadSlot(const IoThreadData *io, u32 idx)
{
    return (*io).queue[idx];
}

;;GETTER
static IoTaskFn ioItemFn(const IoTaskItem *item)
{
    return (*item).taskFn;
}

;;GETTER
static any ioItemUserdata(const IoTaskItem *item)
{
    return (*item).userdata;
}

static any ioWorkerMain(any arg)
{
    IoThreadData *io = (IoThreadData*) arg;
    if (!io)
        return nullptr;

    for (;;) {
        pthread_mutex_lock(ioMutexPtr(io));
        while (ioCountRaw(io) == 0u && !ioStopRequested(io))
            pthread_cond_wait(ioCondPtr(io), ioMutexPtr(io));

        if (ioCountRaw(io) == 0u && ioStopRequested(io)) {
            pthread_mutex_unlock(ioMutexPtr(io));
            break;
        }

        u32 head = ioHeadRaw(io);
        IoTaskItem item = ioReadSlot(io, head);
        ioSetHead(io, (head + 1u) % IO_THREAD_QUEUE_CAP);
        ioSetCount(io, ioCountRaw(io) - 1u);
        pthread_mutex_unlock(ioMutexPtr(io));

        IoTaskFn fnPtr = ioItemFn(&item);
        if (fnPtr)
            fnPtr(ioItemUserdata(&item));
    }

    ThreadRegistry_unregister();
    return nullptr;
}

;;CONSTRUCTOR
IoThread IoThread_0()
{
    IoThreadData *io = (IoThreadData*) Memory_alloc(TYPE_RE_IO_THREAD, Re_arena(), sizeof(IoThreadData));
    if (!io)
        return IoThread_zero();

    memset(io, 0, sizeof(IoThreadData));
    pthread_mutex_init(ioMutexPtr(io), nullptr);
    pthread_cond_init(ioCondPtr(io), nullptr);
    ioSetRunning(io, true);

    if (pthread_create(ioWorkerPtr(io), nullptr, ioWorkerMain, io) != 0) {
        ioSetRunning(io, false);
        pthread_cond_destroy(ioCondPtr(io));
        pthread_mutex_destroy(ioMutexPtr(io));
        (discard) MemoryArena_free(Re_arena(), io);
        return IoThread_zero();
    }

    IoThread out;
    out.id = TYPE_RE_IO_THREAD;
    out.pointer = io;
    return out;
}

;;DECONSTRUCT
fn IoThread_releaseBacking(IoThread ioHandle)
{
    IoThreadData *io = ioHandle.pointer;
    if (!io || io == FREED)
        return;

    pthread_mutex_lock(ioMutexPtr(io));
    bool wasRunning = ioRunningRaw(io);
    ioSetStopRequested(io, true);
    pthread_cond_broadcast(ioCondPtr(io));
    pthread_mutex_unlock(ioMutexPtr(io));

    if (wasRunning)
        pthread_join(*ioWorkerPtr(io), nullptr);

    ioSetRunning(io, false);
    pthread_cond_destroy(ioCondPtr(io));
    pthread_mutex_destroy(ioMutexPtr(io));
}

IoThread IoThread_default()
{
    pthread_mutex_lock(&s_defaultLock);
    if (!s_defaultIo.pointer || s_defaultIo.pointer == FREED)
        s_defaultIo = IoThread_0();

    IoThread io = s_defaultIo;
    pthread_mutex_unlock(&s_defaultLock);
    return io;
}

fn IoThread_shutdownDefault()
{
    pthread_mutex_lock(&s_defaultLock);
    IoThread io = s_defaultIo;
    s_defaultIo = IoThread_zero();
    pthread_mutex_unlock(&s_defaultLock);

    if (io.pointer && io.pointer != FREED)
        IoThread_destroy(io);
}

bool IoThread_submit(IoThread ioHandle, IoTaskFn taskFn, any userdata)
{
    IoThreadData *io = ioHandle.pointer;
    if (!io || io == FREED || !taskFn)
        return false;

    pthread_mutex_lock(ioMutexPtr(io));
    if (!ioRunningRaw(io) || ioStopRequested(io) || ioCountRaw(io) >= IO_THREAD_QUEUE_CAP) {
        pthread_mutex_unlock(ioMutexPtr(io));
        return false;
    }

    u32 tail = ioTailRaw(io);
    ioWriteSlot(io, tail, taskFn, userdata);
    ioSetTail(io, (tail + 1u) % IO_THREAD_QUEUE_CAP);
    ioSetCount(io, ioCountRaw(io) + 1u);
    pthread_cond_signal(ioCondPtr(io));
    pthread_mutex_unlock(ioMutexPtr(io));
    return true;
}

bool IoThread_submitDefault(IoTaskFn taskFn, any userdata)
{
    IoThread io = IoThread_default();
    if (!io.pointer || io.pointer == FREED)
        return false;

    return IoThread_submit(io, taskFn, userdata);
}

;;GETTER
bool IoThread_isRunning(IoThread ioHandle)
{
    IoThreadData *io = ioHandle.pointer;
    if (!io || io == FREED)
        return false;

    return (*io).running;
}

;;GETTER
u32 IoThread_pendingCount(IoThread ioHandle)
{
    IoThreadData *io = ioHandle.pointer;
    if (!io || io == FREED)
        return 0u;

    pthread_mutex_t *mtx = ioMutexPtr(io);
    pthread_mutex_lock(mtx);
    u32 count = ioCountRaw(io);
    pthread_mutex_unlock(mtx);
    return count;
}
