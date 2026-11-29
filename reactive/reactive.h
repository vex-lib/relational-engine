#ifndef RE_REACTIVE_H
#define RE_REACTIVE_H

/**
 * re/reactive/reactive.h -- arena-backed constructors and decoupled atomic
 * hook registry for vex-c typed reactive primitives.
 *
 * Constructors default to Re_arena() and provide *_in(arena, ...) variants:
 *   ru32 *gold = ru32(0);
 *   ru32 *local = ru32_in(Darling_arena(), 10);
 *   rfree(gold);
 *
 * Hook registration enforces strict typed (*fn)(T value) signatures:
 *   ronChange(gold, onGoldChanged);   // fires when value changes (overrides onSet)
 *   ronSet(gold, onGoldSet);          // fires on set when not overridden by onChange
 *   runhook(gold, onGoldChanged);
 *   runhookAll(gold);
 */

#include "vex.h"
#include "nio/mem.h"

#define REACTIVE_MAX_SNAPSHOT_HOOKS 64u

typedef fn (*ReactiveWakeupFn)();

/**
 * Decoupled hook registry slot mapping an atomic RCell to one typed callback.
 *
 * RCell *target   - reactive cell being observed
 * any callback    - typed (*fn)(T value) function pointer
 * bool isOnChange - true for onChange (overrides onSet when changed), false for onSet
 */
typedef struct ReactiveHookEntry {
    RCell *target;
    any callback;
    bool isOnChange;
} ReactiveHookEntry;

/** Arena constructors (Re_arena default + explicit MemoryArena *_in). */
rbool *rbool_0();
rbool *rbool_1(bool value);
rbool *rbool_in(MemoryArena *arena, bool value);
#define rbool(...) CONSTRUCTOR_DISPATCH(rbool, __VA_ARGS__)

ru8 *ru8_0();
ru8 *ru8_1(u8 value);
ru8 *ru8_in(MemoryArena *arena, u8 value);
#define ru8(...) CONSTRUCTOR_DISPATCH(ru8, __VA_ARGS__)

ru16 *ru16_0();
ru16 *ru16_1(u16 value);
ru16 *ru16_in(MemoryArena *arena, u16 value);
#define ru16(...) CONSTRUCTOR_DISPATCH(ru16, __VA_ARGS__)

ru32 *ru32_0();
ru32 *ru32_1(u32 value);
ru32 *ru32_in(MemoryArena *arena, u32 value);
#define ru32(...) CONSTRUCTOR_DISPATCH(ru32, __VA_ARGS__)

ru64 *ru64_0();
ru64 *ru64_1(u64 value);
ru64 *ru64_in(MemoryArena *arena, u64 value);
#define ru64(...) CONSTRUCTOR_DISPATCH(ru64, __VA_ARGS__)

ri8 *ri8_0();
ri8 *ri8_1(i8 value);
ri8 *ri8_in(MemoryArena *arena, i8 value);
#define ri8(...) CONSTRUCTOR_DISPATCH(ri8, __VA_ARGS__)

ri16 *ri16_0();
ri16 *ri16_1(i16 value);
ri16 *ri16_in(MemoryArena *arena, i16 value);
#define ri16(...) CONSTRUCTOR_DISPATCH(ri16, __VA_ARGS__)

ri32 *ri32_0();
ri32 *ri32_1(i32 value);
ri32 *ri32_in(MemoryArena *arena, i32 value);
#define ri32(...) CONSTRUCTOR_DISPATCH(ri32, __VA_ARGS__)

ri64 *ri64_0();
ri64 *ri64_1(i64 value);
ri64 *ri64_in(MemoryArena *arena, i64 value);
#define ri64(...) CONSTRUCTOR_DISPATCH(ri64, __VA_ARGS__)

rf32 *rf32_0();
rf32 *rf32_1(f32 value);
rf32 *rf32_in(MemoryArena *arena, f32 value);
#define rf32(...) CONSTRUCTOR_DISPATCH(rf32, __VA_ARGS__)

rd64 *rd64_0();
rd64 *rd64_1(d64 value);
rd64 *rd64_in(MemoryArena *arena, d64 value);
#define rd64(...) CONSTRUCTOR_DISPATCH(rd64, __VA_ARGS__)

rstring *rstring_0();
rstring *rstring_1(string value);
rstring *rstring_in(MemoryArena *arena, string value);
#define rstring(...) CONSTRUCTOR_DISPATCH(rstring, __VA_ARGS__)

rpointer *rpointer_0();
rpointer *rpointer_1(any value);
rpointer *rpointer_in(MemoryArena *arena, any value);
#define rpointer(...) CONSTRUCTOR_DISPATCH(rpointer, __VA_ARGS__)

rvec2f *rvec2f_0();
rvec2f *rvec2f_1(vec2f value);
rvec2f *rvec2f_in(MemoryArena *arena, vec2f value);
#define rvec2f(...) CONSTRUCTOR_DISPATCH(rvec2f, __VA_ARGS__)

rvec2d *rvec2d_0();
rvec2d *rvec2d_1(vec2d value);
rvec2d *rvec2d_in(MemoryArena *arena, vec2d value);
#define rvec2d(...) CONSTRUCTOR_DISPATCH(rvec2d, __VA_ARGS__)

rvec3f *rvec3f_0();
rvec3f *rvec3f_1(vec3f value);
rvec3f *rvec3f_in(MemoryArena *arena, vec3f value);
#define rvec3f(...) CONSTRUCTOR_DISPATCH(rvec3f, __VA_ARGS__)

rvec3d *rvec3d_0();
rvec3d *rvec3d_1(vec3d value);
rvec3d *rvec3d_in(MemoryArena *arena, vec3d value);
#define rvec3d(...) CONSTRUCTOR_DISPATCH(rvec3d, __VA_ARGS__)

rvec4f *rvec4f_0();
rvec4f *rvec4f_1(vec4f value);
rvec4f *rvec4f_in(MemoryArena *arena, vec4f value);
#define rvec4f(...) CONSTRUCTOR_DISPATCH(rvec4f, __VA_ARGS__)

rvec4d *rvec4d_0();
rvec4d *rvec4d_1(vec4d value);
rvec4d *rvec4d_in(MemoryArena *arena, vec4d value);
#define rvec4d(...) CONSTRUCTOR_DISPATCH(rvec4d, __VA_ARGS__)

/** Unhooks all callbacks and releases arena-owned reactive cells. */
fn RCell_free(RCell *r);
#define rfree(target) RCell_free(RCell_as(target))

/** Raw hook registration (invoked through compile-time typed wrappers below). */
bool RCell_addHookRaw(RCell *r, any callback, bool isOnChange);
fn RCell_removeHookRaw(RCell *r, any callback);
fn RCell_removeAllHooks(RCell *r);

/** Global wakeup registration (used by UI frames to wake on cross-thread rset). */
bool RCell_addWakeup(ReactiveWakeupFn cb);
fn RCell_removeWakeup(ReactiveWakeupFn cb);

/** Strict typed onChange registration: callback must be (*fn)(T value). */
static inline bool rbool_onChange(rbool *r, rboolFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ru8_onChange(ru8 *r, ru8Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ru16_onChange(ru16 *r, ru16Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ru32_onChange(ru32 *r, ru32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ru64_onChange(ru64 *r, ru64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ri8_onChange(ri8 *r, ri8Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ri16_onChange(ri16 *r, ri16Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ri32_onChange(ri32 *r, ri32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool ri64_onChange(ri64 *r, ri64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rf32_onChange(rf32 *r, rf32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rd64_onChange(rd64 *r, rd64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rstring_onChange(rstring *r, rstringFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rpointer_onChange(rpointer *r, rpointerFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec2f_onChange(rvec2f *r, rvec2fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec2d_onChange(rvec2d *r, rvec2dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec3f_onChange(rvec3f *r, rvec3fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec3d_onChange(rvec3d *r, rvec3dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec4f_onChange(rvec4f *r, rvec4fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}
static inline bool rvec4d_onChange(rvec4d *r, rvec4dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, true);
}

/** Strict typed onSet registration: callback must be (*fn)(T value). */
static inline bool rbool_onSet(rbool *r, rboolFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ru8_onSet(ru8 *r, ru8Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ru16_onSet(ru16 *r, ru16Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ru32_onSet(ru32 *r, ru32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ru64_onSet(ru64 *r, ru64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ri8_onSet(ri8 *r, ri8Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ri16_onSet(ri16 *r, ri16Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ri32_onSet(ri32 *r, ri32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool ri64_onSet(ri64 *r, ri64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rf32_onSet(rf32 *r, rf32Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rd64_onSet(rd64 *r, rd64Fn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rstring_onSet(rstring *r, rstringFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rpointer_onSet(rpointer *r, rpointerFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec2f_onSet(rvec2f *r, rvec2fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec2d_onSet(rvec2d *r, rvec2dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec3f_onSet(rvec3f *r, rvec3fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec3d_onSet(rvec3d *r, rvec3dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec4f_onSet(rvec4f *r, rvec4fFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}
static inline bool rvec4d_onSet(rvec4d *r, rvec4dFn cb)
{
    return RCell_addHookRaw(RCell_as(r), (any) cb, false);
}

#define ronChange(target, cb) _Generic((target), \
    rbool *:    rbool_onChange, \
    ru8 *:      ru8_onChange, \
    ru16 *:     ru16_onChange, \
    ru32 *:     ru32_onChange, \
    ru64 *:     ru64_onChange, \
    ri8 *:      ri8_onChange, \
    ri16 *:     ri16_onChange, \
    ri32 *:     ri32_onChange, \
    ri64 *:     ri64_onChange, \
    rf32 *:     rf32_onChange, \
    rd64 *:     rd64_onChange, \
    rstring *:  rstring_onChange, \
    rpointer *: rpointer_onChange, \
    rvec2f *:   rvec2f_onChange, \
    rvec2d *:   rvec2d_onChange, \
    rvec3f *:   rvec3f_onChange, \
    rvec3d *:   rvec3d_onChange, \
    rvec4f *:   rvec4f_onChange, \
    rvec4d *:   rvec4d_onChange \
)((target), (cb))

#define ronSet(target, cb) _Generic((target), \
    rbool *:    rbool_onSet, \
    ru8 *:      ru8_onSet, \
    ru16 *:     ru16_onSet, \
    ru32 *:     ru32_onSet, \
    ru64 *:     ru64_onSet, \
    ri8 *:      ri8_onSet, \
    ri16 *:     ri16_onSet, \
    ri32 *:     ri32_onSet, \
    ri64 *:     ri64_onSet, \
    rf32 *:     rf32_onSet, \
    rd64 *:     rd64_onSet, \
    rstring *:  rstring_onSet, \
    rpointer *: rpointer_onSet, \
    rvec2f *:   rvec2f_onSet, \
    rvec2d *:   rvec2d_onSet, \
    rvec3f *:   rvec3f_onSet, \
    rvec3d *:   rvec3d_onSet, \
    rvec4f *:   rvec4f_onSet, \
    rvec4d *:   rvec4d_onSet \
)((target), (cb))

#define runhook(target, cb) RCell_removeHookRaw(RCell_as(target), (any) (cb))
#define runhookAll(target)  RCell_removeAllHooks(RCell_as(target))

#endif
