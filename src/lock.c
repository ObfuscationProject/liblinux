/* SPDX-License-Identifier: MIT */
/*
 * Locks that belong to a request, with the older request first. A request that has some of them
 * may wait only for a younger one or for one without an age. No circle of waiting requests can
 * come from that, because it would need an older request to be younger as well.
 */
#include <ll/lock.h>

#include "runtime.h"

struct ww_waiter {
	struct list_head entry;
	struct task_struct *task;
	struct ww_acquire_ctx *ctx;
	/* The lock went to an older request. */
	bool lost;
};

static bool younger(const struct ww_acquire_ctx *a, const struct ww_acquire_ctx *b)
{
	return (long)(a->stamp - b->stamp) > 0;
}

/* May this request not wait for that one? */
static bool must_give_up(const struct ww_acquire_ctx *ctx, const struct ww_acquire_ctx *holder)
{
	return ctx && holder && ctx->acquired && younger(ctx, holder);
}

static void take(struct ww_mutex *lock, struct task_struct *task, struct ww_acquire_ctx *ctx)
{
	lock->owner = task;
	lock->ctx = ctx;
	if (ctx)
		++ctx->acquired;
}

bool ww_mutex_trylock(struct ww_mutex *lock, struct ww_acquire_ctx *ctx)
{
	if (lock->owner)
		return false;
	take(lock, current, ctx);
	return true;
}

/* Requests stand in the order of their age. The others keep the order in which they came. */
static void queue_up(struct ww_mutex *lock, struct ww_waiter *waiter)
{
	struct list_head *before = &lock->waiters;

	for (struct list_head *at = lock->waiters.prev; waiter->ctx && at != &lock->waiters; at = at->prev) {
		const struct ww_waiter *const other = list_entry(at, struct ww_waiter, entry);

		if (!other->ctx)
			continue;
		if (!younger(other->ctx, waiter->ctx))
			break;
		before = at;
	}
	list_add_tail(&waiter->entry, before);
}

int ll_ww_lock(struct ww_mutex *lock, struct ww_acquire_ctx *ctx, unsigned int state)
{
	struct ww_waiter waiter = { .task = current, .ctx = ctx };

	ll_exec_may_sleep();
	if (ctx && lock->ctx == ctx)
		return -EALREADY;
	if (ww_mutex_trylock(lock, ctx))
		return 0;
	if (lock->owner == current)
		ll_panic("a thread waits for a lock that it holds");
	if (must_give_up(ctx, lock->ctx))
		return -EDEADLK;
	queue_up(lock, &waiter);
	/* The owner hands the lock over, as with a mutex. */
	while (lock->owner != current && !waiter.lost && !(state == TASK_INTERRUPTIBLE && signal_pending(current))) {
		__set_current_state(state);
		schedule();
	}
	list_del_init(&waiter.entry);
	return lock->owner == current ? 0 : waiter.lost ? -EDEADLK : -EINTR;
}

void ww_mutex_unlock(struct ww_mutex *lock)
{
	struct ww_waiter *next, *other;

	BUG_ON(lock->owner != current);
	if (lock->ctx) {
		BUG_ON(!lock->ctx->acquired);
		--lock->ctx->acquired;
	}
	lock->owner = NULL;
	lock->ctx = NULL;
	if (list_empty(&lock->waiters))
		return;
	next = list_first_entry(&lock->waiters, struct ww_waiter, entry);
	list_del_init(&next->entry);
	take(lock, next->task, next->ctx);
	wake_up_process(next->task);
	list_for_each_entry(other, &lock->waiters, entry)
		if (must_give_up(other->ctx, next->ctx)) {
			other->lost = true;
			wake_up_process(other->task);
		}
}

void init_rwsem(struct rw_semaphore *lock)
{
	lock->readers = lock->writers = 0;
	mutex_init(&lock->write);
	init_waitqueue_head(&lock->wait);
}

void down_read(struct rw_semaphore *lock)
{
	ll_exec_may_sleep();
	wait_event(lock->wait, !lock->writers);
	++lock->readers;
}

void up_read(struct rw_semaphore *lock)
{
	BUG_ON(!lock->readers);
	if (!--lock->readers)
		wake_up_all(&lock->wait);
}

void down_write(struct rw_semaphore *lock)
{
	++lock->writers;
	mutex_lock(&lock->write);
	wait_event(lock->wait, !lock->readers);
}

void up_write(struct rw_semaphore *lock)
{
	mutex_unlock(&lock->write);
	if (!--lock->writers)
		wake_up_all(&lock->wait);
}

void srcu_read_unlock(struct srcu_struct *section, int index)
{
	BUG_ON(!section->readers[index]);
	if (!--section->readers[index])
		wake_up_all(&section->wait);
}

void synchronize_srcu(struct srcu_struct *section)
{
	unsigned int before;

	/* One at a time, so the other counter is zero when readers move over to it. */
	mutex_lock(&section->update);
	before = section->now;
	section->now = !before;
	wait_event(section->wait, !section->readers[before]);
	mutex_unlock(&section->update);
}
