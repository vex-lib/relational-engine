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

static IoThread *s_defaultIo = nullptr;
static pthread_mutex_t s_defaultLock = PTHREAD_MUTEX_INITIALIZER;

;;GETTER
static thread *ioWorkerPtr(IoThread *io)
{
    return &(*io).worker;
}

;;GETTER
static pthread_mutex_t *ioMutexPtr(IoThread *io)
{
    return &(*io).mutex;
}

;;GETTER
static pthread_cond_t *ioCondPtr(IoThread *io)
{
    return &(*io).wakeCond;
}

;;GETTER
static bool ioStopRequested(const IoThread *io)
{
    return (*io).stopRequested;
}

;;SETTER
static fn ioSetStopRequested(IoThread *io, bool stop)
{
    (*io).stopRequested = stop;
}

;;GETTER
static bool ioRunningRaw(const IoThread *io)
{
    return (*io).running;
}

;;SETTER
static fn ioSetRunning(IoThread *io, bool running)
{
    (*io).running = running;
}

;;GETTER
static u32 ioCountRaw(const IoThread *io)
{
    return (*io).count;
}

;;SETTER
static fn ioSetCount(IoThread *io, u32 count)
{
    (*io).count = count;
}

;;GETTER
static u32 ioHeadRaw(const IoThread *io)
{
    return (*io).head;
}

;;SETTER
static fn ioSetHead(IoThread *io, u32 head)
{
    (*io).head = head;
}

;;GETTER
static u32 ioTailRaw(const IoThread *io)
{
    return (*io).tail;
}

;;SETTER
static fn ioSetTail(IoThread *io, u32 tail)
{
    (*io).tail = tail;
}

;;GETTER
static IoTaskItem *ioQueueMut(IoThread *io)
{
    return (*io).queue;
}

;;SETTER
static fn ioItemSet(IoTaskItem *item, IoTaskFn taskFn, any userdata)
{
    (*item).taskFn = taskFn;
    (*item).userdata = userdata;
}

static fn ioWriteSlot(IoThread *io, u32 idx, IoTaskFn taskFn, any userdata)
{
    IoTaskItem *q = ioQueueMut(io);
    ioItemSet(&q[idx], taskFn, userdata);
}

;;GETTER
static IoTaskItem ioReadSlot(const IoThread *io, u32 idx)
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
    IoThread *io = (IoThread*) arg;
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
IoThread *IoThread_0()
{
    IoThread *io = (IoThread*) Memory_alloc(TYPE_RE_IO_THREAD, Re_arena(), sizeof(IoThread));
    if (!io)
        return nullptr;

    memset(io, 0, sizeof(IoThread));
    pthread_mutex_init(ioMutexPtr(io), nullptr);
    pthread_cond_init(ioCondPtr(io), nullptr);
    ioSetRunning(io, true);

    if (pthread_create(ioWorkerPtr(io), nullptr, ioWorkerMain, io) != 0) {
        ioSetRunning(io, false);
        pthread_cond_destroy(ioCondPtr(io));
        pthread_mutex_destroy(ioMutexPtr(io));
        Memory_free(io);
        return nullptr;
    }

    return io;
}

;;DECONSTRUCT
fn IoThread_destroy(IoThread *io)
{
    if (!io)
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
    Memory_free(io);
}

IoThread *IoThread_default()
{
    pthread_mutex_lock(&s_defaultLock);
    if (!s_defaultIo)
        s_defaultIo = IoThread_0();

    IoThread *io = s_defaultIo;
    pthread_mutex_unlock(&s_defaultLock);
    return io;
}

fn IoThread_shutdownDefault()
{
    pthread_mutex_lock(&s_defaultLock);
    IoThread *io = s_defaultIo;
    s_defaultIo = nullptr;
    pthread_mutex_unlock(&s_defaultLock);

    if (io)
        IoThread_destroy(io);
}

bool IoThread_submit(IoThread *io, IoTaskFn taskFn, any userdata)
{
    if (!io || !taskFn)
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
    IoThread *io = IoThread_default();
    if (!io)
        return false;

    return IoThread_submit(io, taskFn, userdata);
}

;;GETTER
bool IoThread_isRunning(const IoThread *io)
{
    if (!io)
        return false;

    return ioRunningRaw(io);
}

;;GETTER
u32 IoThread_pendingCount(const IoThread *io)
{
    if (!io)
        return 0u;

    pthread_mutex_t *mtx = ioMutexPtr((IoThread*) io);
    pthread_mutex_lock(mtx);
    u32 count = ioCountRaw(io);
    pthread_mutex_unlock(mtx);
    return count;
}
