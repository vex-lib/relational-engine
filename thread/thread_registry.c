#include "vex.h"
#include "re_thread.h"

#include <pthread.h>

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ThreadRegistry
 * ============================================================================
 * Process-wide thread identity table and unbounded thread-local tag storage.
 * Each thread stores its own u32 tag in _Thread_local storage with zero slot
 * ceiling. Dense slot indices use 4096 atomic slots keyed by OS thread id with
 * bounded linear probing (never spins infinitely) and slot reclamation via
 * ThreadRegistry_unregister() when a worker thread exits.
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ThreadRegistry (thread/thread_registry.c)
 * ============================================================================
 * Thread identity, bounded slot registration, reclamation, and TLS role tags.
 *
 * --CONSTANTS----------------------------
 * public   THREAD_REGISTRY_DEFAULT_SIZE  4096 power-of-two slot capacity
 *
 * --FUNCTIONS----------------------------
 * public   ThreadRegistry_index          returns or claims dense slot index
 * public   ThreadRegistry_unregister     reclaims calling thread slot
 * public   ThreadRegistry_setTag         writes tag at slot index
 * public   ThreadRegistry_tag            reads tag at slot index
 * public   ThreadRegistry_setTagSelf     writes calling thread TLS tag
 * public   ThreadRegistry_tagSelf        reads calling thread TLS tag
 * ============================================================================
 */

static _Atomic u64 s_table[THREAD_REGISTRY_DEFAULT_SIZE];
static _Atomic u32 s_tags[THREAD_REGISTRY_DEFAULT_SIZE];
static _Thread_local i32 s_tlsIndex = -1;
static _Thread_local u32 s_tlsTag = THREAD_TAG_NONE;

/**
 * Returns or claims a dense slot index for the calling thread.
 * @return slot index in [0, THREAD_REGISTRY_DEFAULT_SIZE), or -1 if full
 */
i32 ThreadRegistry_index()
{
    if (s_tlsIndex >= 0)
        return s_tlsIndex;

    u64 tid = (u64) pthread_self();
    if (tid == 0u)
        tid = 1u;

    i32 start = (i32) (tid & (THREAD_REGISTRY_DEFAULT_SIZE - 1));
    for (i32 step = 0; step < THREAD_REGISTRY_DEFAULT_SIZE; step++) {
        i32 index = (start + step) & (THREAD_REGISTRY_DEFAULT_SIZE - 1);
        u64 registered = atomic_load_explicit(&s_table[index], memory_order_acquire);

        if (registered == tid) {
            s_tlsIndex = index;
            return index;
        }

        if (registered == 0u) {
            u64 expected = 0u;
            if (atomic_compare_exchange_strong(&s_table[index], &expected, tid)) {
                atomic_store_explicit(&s_tags[index], s_tlsTag, memory_order_release);
                s_tlsIndex = index;
                return index;
            }
        }
    }

    return -1;
}

/**
 * Releases the calling thread's dense slot back to the pool on thread exit.
 */
fn ThreadRegistry_unregister()
{
    i32 index = s_tlsIndex;
    if (index >= 0 && index < THREAD_REGISTRY_DEFAULT_SIZE) {
        atomic_store_explicit(&s_tags[index], THREAD_TAG_NONE, memory_order_release);
        atomic_store_explicit(&s_table[index], 0u, memory_order_release);
    }

    s_tlsIndex = -1;
    s_tlsTag = THREAD_TAG_NONE;
}

/**
 * Writes an opaque role tag at the given slot index.
 * @param index dense slot index from ThreadRegistry_index
 * @param tag   opaque role tag
 */
fn ThreadRegistry_setTag(i32 index, u32 tag)
{
    if (index < 0 || index >= THREAD_REGISTRY_DEFAULT_SIZE)
        return;

    atomic_store_explicit(&s_tags[index], tag, memory_order_release);
    if (index == s_tlsIndex)
        s_tlsTag = tag;
}

/**
 * Reads the opaque role tag stored at the given slot index.
 * @param index dense slot index
 * @return stored tag, or THREAD_TAG_NONE if out of bounds
 */
u32 ThreadRegistry_tag(i32 index)
{
    if (index < 0 || index >= THREAD_REGISTRY_DEFAULT_SIZE)
        return THREAD_TAG_NONE;

    return atomic_load_explicit(&s_tags[index], memory_order_acquire);
}

/**
 * Sets the calling thread's unbounded thread-local tag without requiring a slot.
 * @param tag opaque role tag
 */
fn ThreadRegistry_setTagSelf(u32 tag)
{
    s_tlsTag = tag;
    if (s_tlsIndex >= 0 && s_tlsIndex < THREAD_REGISTRY_DEFAULT_SIZE)
        atomic_store_explicit(&s_tags[s_tlsIndex], tag, memory_order_release);
}

/**
 * Reads the calling thread's thread-local tag.
 * @return stored tag, or THREAD_TAG_NONE if unset
 */
u32 ThreadRegistry_tagSelf()
{
    return s_tlsTag;
}
