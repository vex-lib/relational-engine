#ifndef THREAD_REGISTRY_H
#define THREAD_REGISTRY_H

#include "vex.h"
#include "lang/primitive.h"

/**
 * thread/re_thread.h -- process-wide thread identity, thread-local role tag,
 * and reclaimed slot table.
 *
 * Every thread carries an unbounded _Thread_local u32 tag via
 * ThreadRegistry_setTagSelf / ThreadRegistry_tagSelf with zero global table
 * pressure. For callers that still need a dense process-wide slot index, the
 * table holds THREAD_REGISTRY_DEFAULT_SIZE (4096) atomic slots with bounded
 * probing and explicit ThreadRegistry_unregister() reclamation on thread exit.
 */
;;INTENTION("4096-slot power-of-two table with bounded probe and thread-exit reclamation; thread-local tags have no slot cap")
#define THREAD_REGISTRY_DEFAULT_SIZE 4096
#define THREAD_TAG_NONE 0u

i32 ThreadRegistry_index();
fn ThreadRegistry_unregister();

fn ThreadRegistry_setTag(i32 index, u32 tag);
u32 ThreadRegistry_tag(i32 index);

fn ThreadRegistry_setTagSelf(u32 tag);
u32 ThreadRegistry_tagSelf();

#endif
