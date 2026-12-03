/** re/reactive/reactive.c -- arena constructors and decoupled atomic hook registry. */

#include "vex.h"
#include "re.h"

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ReReactive
 * ============================================================================
 * Arena-backed constructors for vex-c atomic typed reactive primitives plus a
 * decoupled spinlock-snapshotted hook registry. When rset mutates a reactive,
 * onChange hooks override onSet hooks; when rset writes an unchanged value
 * (or no onChange hook is registered), onSet hooks run instead.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ReReactive (re/reactive/reactive.c)
 * ============================================================================
 * --CONSTRUCTORS-------------------------
 * public   rbool, ru8..64, ri8..64, rf32, rd64, rstring, rpointer, rvec2..4
 * public   *_in(arena, ...)               explicit MemoryArena constructors
 *
 * --FUNCTIONS----------------------------
 * public   RCell_free(...)                unhooks and frees arena-owned reactive
 * public   RCell_addHookRaw(...)          registers typed onChange / onSet hook
 * public   RCell_removeHookRaw(...)       removes one hook
 * public   RCell_removeAllHooks(...)      detaches all hooks for a reactive
 * public   RCell_addWakeup(...)           registers frame wakeup callback
 * public   RCell_removeWakeup(...)        unregisters frame wakeup callback
 * private  reactiveDispatchSeam(...)      lock-free snapshot + typed invocation
 * ============================================================================
 */

static _Atomic u32 s_hookLock = 0u;
static ReactiveHookEntry *s_hooks = nullptr;
static u32 s_hookCount = 0u;
static u32 s_hookCap = 0u;

static _Atomic u32 s_wakeupLock = 0u;
static ReactiveWakeupFn s_wakeups[16];
static u32 s_wakeupCount = 0u;

static fn reactiveLock(_Atomic u32 *lock)
{
    u32 expected = 0u;
    while (!atomic_compare_exchange_weak_explicit(
               lock, &expected, 1u, memory_order_acquire, memory_order_relaxed)) {
        expected = 0u;
    }
}

static fn reactiveUnlock(_Atomic u32 *lock)
{
    atomic_store_explicit(lock, 0u, memory_order_release);
}

static fn reactiveInvokeTyped(ReactiveKind kind, any cb, const_any valuePtr)
{
    if (!cb || !valuePtr)
        return;

    switch (kind) {
        case REACTIVE_KIND_BOOL:
            ((rboolFn) cb)(*(const bool*) valuePtr);
            break;
        case REACTIVE_KIND_U8:
            ((ru8Fn) cb)(*(const u8*) valuePtr);
            break;
        case REACTIVE_KIND_U16:
            ((ru16Fn) cb)(*(const u16*) valuePtr);
            break;
        case REACTIVE_KIND_U32:
            ((ru32Fn) cb)(*(const u32*) valuePtr);
            break;
        case REACTIVE_KIND_U64:
            ((ru64Fn) cb)(*(const u64*) valuePtr);
            break;
        case REACTIVE_KIND_I8:
            ((ri8Fn) cb)(*(const i8*) valuePtr);
            break;
        case REACTIVE_KIND_I16:
            ((ri16Fn) cb)(*(const i16*) valuePtr);
            break;
        case REACTIVE_KIND_I32:
            ((ri32Fn) cb)(*(const i32*) valuePtr);
            break;
        case REACTIVE_KIND_I64:
            ((ri64Fn) cb)(*(const i64*) valuePtr);
            break;
        case REACTIVE_KIND_F32:
            ((rf32Fn) cb)(*(const f32*) valuePtr);
            break;
        case REACTIVE_KIND_D64:
            ((rd64Fn) cb)(*(const d64*) valuePtr);
            break;
        case REACTIVE_KIND_STRING:
            ((rstringFn) cb)(*(const string*) valuePtr);
            break;
        case REACTIVE_KIND_POINTER: {
            any ptrVal = nullptr;
            memcpy(&ptrVal, valuePtr, sizeof(ptrVal));
            ((rpointerFn) cb)(ptrVal);
            break;
        }
        case REACTIVE_KIND_VEC2F:
            ((rvec2fFn) cb)(*(const vec2f*) valuePtr);
            break;
        case REACTIVE_KIND_VEC2D:
            ((rvec2dFn) cb)(*(const vec2d*) valuePtr);
            break;
        case REACTIVE_KIND_VEC3F:
            ((rvec3fFn) cb)(*(const vec3f*) valuePtr);
            break;
        case REACTIVE_KIND_VEC3D:
            ((rvec3dFn) cb)(*(const vec3d*) valuePtr);
            break;
        case REACTIVE_KIND_VEC4F:
            ((rvec4fFn) cb)(*(const vec4f*) valuePtr);
            break;
        case REACTIVE_KIND_VEC4D:
            ((rvec4dFn) cb)(*(const vec4d*) valuePtr);
            break;
        default:
            break;
    }
}

static fn reactiveFireWakeups()
{
    ReactiveWakeupFn snap[16];
    u32 count = 0u;
    reactiveLock(&s_wakeupLock);
    count = s_wakeupCount;
    for (u32 i = 0u; i < count; i++)
        snap[i] = s_wakeups[i];
    reactiveUnlock(&s_wakeupLock);

    for (u32 i = 0u; i < count; i++) {
        if (snap[i])
            snap[i]();
    }
}

static fn reactiveDispatchSeam(RCell *r, bool changed, const_any valuePtr)
{
    if (!r)
        return;

    any changeSnap[REACTIVE_MAX_SNAPSHOT_HOOKS];
    any setSnap[REACTIVE_MAX_SNAPSHOT_HOOKS];
    u32 changeCount = 0u;
    u32 setCount = 0u;

    reactiveLock(&s_hookLock);
    for (u32 i = 0u; i < s_hookCount; i++) {
        if (s_hooks[i].target != r)
            continue;
        if (s_hooks[i].isOnChange) {
            if (changeCount < REACTIVE_MAX_SNAPSHOT_HOOKS) {
                changeSnap[changeCount] = s_hooks[i].callback;
                changeCount = changeCount + 1u;
            }
        } else {
            if (setCount < REACTIVE_MAX_SNAPSHOT_HOOKS) {
                setSnap[setCount] = s_hooks[i].callback;
                setCount = setCount + 1u;
            }
        }
    }
    reactiveUnlock(&s_hookLock);

    ReactiveKind kind = (ReactiveKind) RCell_kind(r);
    if (changed && changeCount > 0u) {
        for (u32 i = 0u; i < changeCount; i++)
            reactiveInvokeTyped(kind, changeSnap[i], valuePtr);
    } else if (setCount > 0u) {
        for (u32 i = 0u; i < setCount; i++)
            reactiveInvokeTyped(kind, setSnap[i], valuePtr);
    }

    if (changed)
        reactiveFireWakeups();
}

static fn reactiveEnsureSeam()
{
    RCell_setDispatchSeam(reactiveDispatchSeam);
}

bool RCell_addHookRaw(RCell *r, any callback, bool isOnChange)
{
    if (!r || !callback)
        return false;

    reactiveEnsureSeam();
    reactiveLock(&s_hookLock);
    for (u32 i = 0u; i < s_hookCount; i++) {
        if (s_hooks[i].target == r &&
            s_hooks[i].callback == callback &&
            s_hooks[i].isOnChange == isOnChange) {
            reactiveUnlock(&s_hookLock);
            return true;
        }
    }
    if (s_hookCount == s_hookCap) {
        u32 nextCap = s_hookCap > 0u ? s_hookCap * 2u : 32u;
        ReactiveHookEntry *next = (ReactiveHookEntry*) MemoryArena_realloc(
            Re_arena(), s_hooks, (bytes) nextCap * sizeof(ReactiveHookEntry));
        if (!next) {
            reactiveUnlock(&s_hookLock);
            return false;
        }
        s_hooks = next;
        s_hookCap = nextCap;
    }
    s_hooks[s_hookCount].target = r;
    s_hooks[s_hookCount].callback = callback;
    s_hooks[s_hookCount].isOnChange = isOnChange;
    s_hookCount = s_hookCount + 1u;
    reactiveUnlock(&s_hookLock);

    RCell_setFlag(r, REACTIVE_FLAG_HAS_HOOKS);
    return true;
}

fn RCell_removeHookRaw(RCell *r, any callback)
{
    if (!r || !callback)
        return;

    bool stillHas = false;
    reactiveLock(&s_hookLock);
    u32 write = 0u;
    for (u32 i = 0u; i < s_hookCount; i++) {
        if (s_hooks[i].target == r && s_hooks[i].callback == callback)
            continue;
        if (s_hooks[i].target == r)
            stillHas = true;
        if (write != i)
            s_hooks[write] = s_hooks[i];
        write = write + 1u;
    }
    s_hookCount = write;
    reactiveUnlock(&s_hookLock);

    if (!stillHas)
        RCell_clearFlag(r, REACTIVE_FLAG_HAS_HOOKS);
}

fn RCell_removeAllHooks(RCell *r)
{
    if (!r)
        return;

    reactiveLock(&s_hookLock);
    u32 write = 0u;
    for (u32 i = 0u; i < s_hookCount; i++) {
        if (s_hooks[i].target == r)
            continue;
        if (write != i)
            s_hooks[write] = s_hooks[i];
        write = write + 1u;
    }
    s_hookCount = write;
    reactiveUnlock(&s_hookLock);

    RCell_clearFlag(r, REACTIVE_FLAG_HAS_HOOKS);
}

bool RCell_addWakeup(ReactiveWakeupFn cb)
{
    if (!cb)
        return false;

    reactiveEnsureSeam();
    reactiveLock(&s_wakeupLock);
    for (u32 i = 0u; i < s_wakeupCount; i++) {
        if (s_wakeups[i] == cb) {
            reactiveUnlock(&s_wakeupLock);
            return true;
        }
    }
    if (s_wakeupCount >= 16u) {
        reactiveUnlock(&s_wakeupLock);
        return false;
    }
    s_wakeups[s_wakeupCount] = cb;
    s_wakeupCount = s_wakeupCount + 1u;
    reactiveUnlock(&s_wakeupLock);
    return true;
}

fn RCell_removeWakeup(ReactiveWakeupFn cb)
{
    if (!cb)
        return;

    reactiveLock(&s_wakeupLock);
    u32 write = 0u;
    for (u32 i = 0u; i < s_wakeupCount; i++) {
        if (s_wakeups[i] == cb)
            continue;
        if (write != i)
            s_wakeups[write] = s_wakeups[i];
        write = write + 1u;
    }
    s_wakeupCount = write;
    reactiveUnlock(&s_wakeupLock);
}

;;DECONSTRUCT
fn RCell_free(RCell *r)
{
    if (!r)
        return;

    RCell_removeAllHooks(r);
    RCell_setFlag(r, REACTIVE_FLAG_FREED);
    RCell_bumpEpoch();
    if ((RCell_flags(r) & REACTIVE_FLAG_ARENA_OWNED) == 0u)
        return;

    if (Memory_safeHeader(r))
        Memory_freeRaw((any) r);
}

static any reactiveAlloc(MemoryArena *arena, bytes sz)
{
    if (!arena)
        return nullptr;

    return MemoryArena_alloc(arena, 0, sz);
}

;;CONSTRUCTOR
rbool *rbool_in(MemoryArena *arena, bool value)
{
    rbool *r = (rbool*) reactiveAlloc(arena, sizeof(rbool));
    if (!r)
        return nullptr;

    rbool_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rbool *rbool_0()
{
    return rbool_in(Re_arena(), false);
}
;;CONSTRUCTOR
rbool *rbool_1(bool value)
{
    return rbool_in(Re_arena(), value);
}

;;CONSTRUCTOR
ru8 *ru8_in(MemoryArena *arena, u8 value)
{
    ru8 *r = (ru8*) reactiveAlloc(arena, sizeof(ru8));
    if (!r)
        return nullptr;

    ru8_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ru8 *ru8_0()
{
    return ru8_in(Re_arena(), 0u);
}
;;CONSTRUCTOR
ru8 *ru8_1(u8 value)
{
    return ru8_in(Re_arena(), value);
}

;;CONSTRUCTOR
ru16 *ru16_in(MemoryArena *arena, u16 value)
{
    ru16 *r = (ru16*) reactiveAlloc(arena, sizeof(ru16));
    if (!r)
        return nullptr;

    ru16_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ru16 *ru16_0()
{
    return ru16_in(Re_arena(), 0u);
}
;;CONSTRUCTOR
ru16 *ru16_1(u16 value)
{
    return ru16_in(Re_arena(), value);
}

;;CONSTRUCTOR
ru32 *ru32_in(MemoryArena *arena, u32 value)
{
    ru32 *r = (ru32*) reactiveAlloc(arena, sizeof(ru32));
    if (!r)
        return nullptr;

    ru32_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ru32 *ru32_0()
{
    return ru32_in(Re_arena(), 0u);
}
;;CONSTRUCTOR
ru32 *ru32_1(u32 value)
{
    return ru32_in(Re_arena(), value);
}

;;CONSTRUCTOR
ru64 *ru64_in(MemoryArena *arena, u64 value)
{
    ru64 *r = (ru64*) reactiveAlloc(arena, sizeof(ru64));
    if (!r)
        return nullptr;

    ru64_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ru64 *ru64_0()
{
    return ru64_in(Re_arena(), 0u);
}
;;CONSTRUCTOR
ru64 *ru64_1(u64 value)
{
    return ru64_in(Re_arena(), value);
}

;;CONSTRUCTOR
ri8 *ri8_in(MemoryArena *arena, i8 value)
{
    ri8 *r = (ri8*) reactiveAlloc(arena, sizeof(ri8));
    if (!r)
        return nullptr;

    ri8_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ri8 *ri8_0()
{
    return ri8_in(Re_arena(), 0);
}
;;CONSTRUCTOR
ri8 *ri8_1(i8 value)
{
    return ri8_in(Re_arena(), value);
}

;;CONSTRUCTOR
ri16 *ri16_in(MemoryArena *arena, i16 value)
{
    ri16 *r = (ri16*) reactiveAlloc(arena, sizeof(ri16));
    if (!r)
        return nullptr;

    ri16_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ri16 *ri16_0()
{
    return ri16_in(Re_arena(), 0);
}
;;CONSTRUCTOR
ri16 *ri16_1(i16 value)
{
    return ri16_in(Re_arena(), value);
}

;;CONSTRUCTOR
ri32 *ri32_in(MemoryArena *arena, i32 value)
{
    ri32 *r = (ri32*) reactiveAlloc(arena, sizeof(ri32));
    if (!r)
        return nullptr;

    ri32_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ri32 *ri32_0()
{
    return ri32_in(Re_arena(), 0);
}
;;CONSTRUCTOR
ri32 *ri32_1(i32 value)
{
    return ri32_in(Re_arena(), value);
}

;;CONSTRUCTOR
ri64 *ri64_in(MemoryArena *arena, i64 value)
{
    ri64 *r = (ri64*) reactiveAlloc(arena, sizeof(ri64));
    if (!r)
        return nullptr;

    ri64_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
ri64 *ri64_0()
{
    return ri64_in(Re_arena(), 0);
}
;;CONSTRUCTOR
ri64 *ri64_1(i64 value)
{
    return ri64_in(Re_arena(), value);
}

;;CONSTRUCTOR
rf32 *rf32_in(MemoryArena *arena, f32 value)
{
    rf32 *r = (rf32*) reactiveAlloc(arena, sizeof(rf32));
    if (!r)
        return nullptr;

    rf32_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rf32 *rf32_0()
{
    return rf32_in(Re_arena(), 0.0f);
}
;;CONSTRUCTOR
rf32 *rf32_1(f32 value)
{
    return rf32_in(Re_arena(), value);
}

;;CONSTRUCTOR
rd64 *rd64_in(MemoryArena *arena, d64 value)
{
    rd64 *r = (rd64*) reactiveAlloc(arena, sizeof(rd64));
    if (!r)
        return nullptr;

    rd64_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rd64 *rd64_0()
{
    return rd64_in(Re_arena(), 0.0);
}
;;CONSTRUCTOR
rd64 *rd64_1(d64 value)
{
    return rd64_in(Re_arena(), value);
}

;;CONSTRUCTOR
rstring *rstring_in(MemoryArena *arena, string value)
{
    rstring *r = (rstring*) reactiveAlloc(arena, sizeof(rstring));
    if (!r)
        return nullptr;

    rstring_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rstring *rstring_0()
{
    return rstring_in(Re_arena(), "");
}
;;CONSTRUCTOR
rstring *rstring_1(string value)
{
    return rstring_in(Re_arena(), value);
}

;;CONSTRUCTOR
rpointer *rpointer_in(MemoryArena *arena, any value)
{
    rpointer *r = (rpointer*) reactiveAlloc(arena, sizeof(rpointer));
    if (!r)
        return nullptr;

    rpointer_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rpointer *rpointer_0()
{
    return rpointer_in(Re_arena(), nullptr);
}
;;CONSTRUCTOR
rpointer *rpointer_1(any value)
{
    return rpointer_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec2f *rvec2f_in(MemoryArena *arena, vec2f value)
{
    rvec2f *r = (rvec2f*) reactiveAlloc(arena, sizeof(rvec2f));
    if (!r)
        return nullptr;

    rvec2f_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec2f *rvec2f_0()
{
    return rvec2f_in(Re_arena(), vec2f_0());
}
;;CONSTRUCTOR
rvec2f *rvec2f_1(vec2f value)
{
    return rvec2f_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec2d *rvec2d_in(MemoryArena *arena, vec2d value)
{
    rvec2d *r = (rvec2d*) reactiveAlloc(arena, sizeof(rvec2d));
    if (!r)
        return nullptr;

    rvec2d_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec2d *rvec2d_0()
{
    return rvec2d_in(Re_arena(), vec2d_0());
}
;;CONSTRUCTOR
rvec2d *rvec2d_1(vec2d value)
{
    return rvec2d_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec3f *rvec3f_in(MemoryArena *arena, vec3f value)
{
    rvec3f *r = (rvec3f*) reactiveAlloc(arena, sizeof(rvec3f));
    if (!r)
        return nullptr;

    rvec3f_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec3f *rvec3f_0()
{
    return rvec3f_in(Re_arena(), vec3f_0());
}
;;CONSTRUCTOR
rvec3f *rvec3f_1(vec3f value)
{
    return rvec3f_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec3d *rvec3d_in(MemoryArena *arena, vec3d value)
{
    rvec3d *r = (rvec3d*) reactiveAlloc(arena, sizeof(rvec3d));
    if (!r)
        return nullptr;

    rvec3d_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec3d *rvec3d_0()
{
    return rvec3d_in(Re_arena(), vec3d_0());
}
;;CONSTRUCTOR
rvec3d *rvec3d_1(vec3d value)
{
    return rvec3d_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec4f *rvec4f_in(MemoryArena *arena, vec4f value)
{
    rvec4f *r = (rvec4f*) reactiveAlloc(arena, sizeof(rvec4f));
    if (!r)
        return nullptr;

    rvec4f_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec4f *rvec4f_0()
{
    return rvec4f_in(Re_arena(), vec4f_0());
}
;;CONSTRUCTOR
rvec4f *rvec4f_1(vec4f value)
{
    return rvec4f_in(Re_arena(), value);
}

;;CONSTRUCTOR
rvec4d *rvec4d_in(MemoryArena *arena, vec4d value)
{
    rvec4d *r = (rvec4d*) reactiveAlloc(arena, sizeof(rvec4d));
    if (!r)
        return nullptr;

    rvec4d_init(r, value);
    RCell_setFlag(RCell_as(r), REACTIVE_FLAG_ARENA_OWNED);
    return r;
}
;;CONSTRUCTOR
rvec4d *rvec4d_0()
{
    return rvec4d_in(Re_arena(), vec4d_0());
}
;;CONSTRUCTOR
rvec4d *rvec4d_1(vec4d value)
{
    return rvec4d_in(Re_arena(), value);
}
