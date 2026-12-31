/* SPDX-License-Identifier: MIT */
/*
 * Locks of which a thread takes many in any order, counters for readers, references, and the
 * scopes that release a lock at their end.
 */
#ifndef LL_LOCK_H
#define LL_LOCK_H

#include "thread.h"

struct ww_class {
	/* The age of the next request. A smaller one is older. */
	unsigned long next;
};
#define DEFINE_WW_CLASS(name) struct ww_class name = { 0 }
#define DEFINE_WD_CLASS(name) struct ww_class name = { 0 }
struct ww_acquire_ctx {
	struct ww_class *class;
	unsigned long stamp;
	unsigned int acquired;
};
struct ww_mutex {
	struct task_struct *owner;
	struct ww_acquire_ctx *ctx;
	struct list_head waiters;
};
static inline void ww_acquire_init(struct ww_acquire_ctx *ctx, struct ww_class *class)
{
	*ctx = (struct ww_acquire_ctx){ .class = class, .stamp = class->next++ };
}
#define ww_acquire_done(ctx) ((void)(ctx))
static inline void ww_acquire_fini(struct ww_acquire_ctx *ctx)
{
	BUG_ON(ctx->acquired);
}
static inline void ww_mutex_init(struct ww_mutex *lock, struct ww_class *class)
{
	(void)class;
	lock->owner = NULL;
	lock->ctx = NULL;
	INIT_LIST_HEAD(&lock->waiters);
}
#define ww_mutex_destroy(lock) BUG_ON((lock)->owner)
#define ww_mutex_is_locked(lock) ((lock)->owner != NULL)
/*
 * With a request, a lock that it already has gives -EALREADY. -EDEADLK means that an older
 * request has the lock: the caller gives up all others and then takes this one with lock_slow.
 */
int ll_ww_lock(struct ww_mutex *lock, struct ww_acquire_ctx *ctx, unsigned int state);
#define ww_mutex_lock(lock, ctx) ll_ww_lock(lock, ctx, TASK_UNINTERRUPTIBLE)
#define ww_mutex_lock_interruptible(lock, ctx) ll_ww_lock(lock, ctx, TASK_INTERRUPTIBLE)
static inline void ww_mutex_lock_slow(struct ww_mutex *lock, struct ww_acquire_ctx *ctx)
{
	BUG_ON(ctx->acquired);
	BUG_ON(ww_mutex_lock(lock, ctx));
}
static inline int ww_mutex_lock_slow_interruptible(struct ww_mutex *lock, struct ww_acquire_ctx *ctx)
{
	BUG_ON(ctx->acquired);
	return ww_mutex_lock_interruptible(lock, ctx);
}
bool ww_mutex_trylock(struct ww_mutex *lock, struct ww_acquire_ctx *ctx);
void ww_mutex_unlock(struct ww_mutex *lock);

/* Many readers or one writer. A waiting writer keeps new readers out. */
struct rw_semaphore {
	unsigned int readers, writers;
	struct mutex write;
	wait_queue_head_t wait;
};
#define DECLARE_RWSEM(name) \
	struct rw_semaphore name = { 0, 0, { NULL, LIST_HEAD_INIT((name).write.waiters) }, \
				     __WAIT_QUEUE_HEAD_INITIALIZER((name).wait) }
void init_rwsem(struct rw_semaphore *lock);
void down_read(struct rw_semaphore *lock);
void up_read(struct rw_semaphore *lock);
void down_write(struct rw_semaphore *lock);
void up_write(struct rw_semaphore *lock);

/* A writer never stops in the middle, so a reader always sees a whole state. */
typedef struct {
	unsigned int sequence;
	spinlock_t lock;
} seqlock_t;
#define seqlock_init(at) ((void)(*(at) = (seqlock_t){ 0 }))
static inline void write_seqlock(seqlock_t *at)
{
	spin_lock(&at->lock);
	++at->sequence;
}
static inline void write_sequnlock(seqlock_t *at)
{
	++at->sequence;
	spin_unlock(&at->lock);
}
static inline unsigned int read_seqbegin(const seqlock_t *at)
{
	return READ_ONCE(at->sequence);
}
static inline bool read_seqretry(const seqlock_t *at, unsigned int begin)
{
	return READ_ONCE(at->sequence) != begin;
}

/* Readers that may sleep, and a wait for all that have begun. */
struct srcu_struct {
	unsigned int readers[2], now;
	struct mutex update;
	wait_queue_head_t wait;
};
#define DEFINE_SRCU(name) \
	struct srcu_struct name = { { 0, 0 }, 0, { NULL, LIST_HEAD_INIT((name).update.waiters) }, \
				    __WAIT_QUEUE_HEAD_INITIALIZER((name).wait) }
#define DEFINE_STATIC_SRCU(name) static DEFINE_SRCU(name)
static inline int srcu_read_lock(struct srcu_struct *section)
{
	++section->readers[section->now];
	return (int)section->now;
}
void srcu_read_unlock(struct srcu_struct *section, int index);
void synchronize_srcu(struct srcu_struct *section);

struct kref {
	refcount_t refcount;
};
#define KREF_INIT(count) { { { count } } }
static inline void kref_init(struct kref *ref)
{
	refcount_set(&ref->refcount, 1);
}
static inline unsigned int kref_read(const struct kref *ref)
{
	return (unsigned int)atomic_read(&ref->refcount.refs);
}
static inline void kref_get(struct kref *ref)
{
	refcount_inc(&ref->refcount);
}
static inline bool kref_get_unless_zero(struct kref *ref)
{
	return refcount_inc_not_zero(&ref->refcount);
}
static inline int kref_put(struct kref *ref, void (*release)(struct kref *ref))
{
	if (!refcount_dec_and_test(&ref->refcount))
		return 0;
	release(ref);
	return 1;
}
/* The release function gets the lock and gives it back. */
static inline int kref_put_mutex(struct kref *ref, void (*release)(struct kref *ref), struct mutex *lock)
{
	if (kref_read(ref) > 1)
		return kref_put(ref, release);
	mutex_lock(lock);
	if (kref_put(ref, release))
		return 1;
	mutex_unlock(lock);
	return 0;
}
static inline int kref_put_lock(struct kref *ref, void (*release)(struct kref *ref), spinlock_t *lock)
{
	spin_lock(lock);
	if (kref_put(ref, release))
		return 1;
	spin_unlock(lock);
	return 0;
}

/* A function for __free(name). In its text _T is the variable. */
#define DEFINE_FREE(name, type, text) \
	static inline void ll_free_##name(void *variable) \
	{ \
		type _T = *(type *)variable; \
		text; \
	}

/* guard(name)(lock) holds the lock until the end of the scope. */
#define LL_GUARD(name, type, take, give) \
	typedef type *class_##name##_t; \
	static inline type *class_##name##_constructor(type *lock) \
	{ \
		take(lock); \
		return lock; \
	} \
	static inline void class_##name##_destructor(type *const *lock) \
	{ \
		give(*lock); \
	}
LL_GUARD(mutex, struct mutex, mutex_lock, mutex_unlock)
LL_GUARD(spinlock, spinlock_t, spin_lock, spin_unlock)
LL_GUARD(spinlock_irqsave, spinlock_t, spin_lock, spin_unlock)
LL_GUARD(spinlock_irq, spinlock_t, spin_lock, spin_unlock)
LL_GUARD(spinlock_bh, spinlock_t, spin_lock_bh, spin_unlock_bh)
#define LL_JOIN_2(a, b) a##b
#define LL_JOIN(a, b) LL_JOIN_2(a, b)
#define ll_guard_named(name, variable) \
	const class_##name##_t variable __attribute__((cleanup(class_##name##_destructor), unused)) = \
		class_##name##_constructor
#define guard(name) ll_guard_named(name, LL_JOIN(guard_, __COUNTER__))
#define scoped_guard(name, lock) \
	for (bool once_ = true; once_;) \
		for (ll_guard_named(name, held_)(lock); once_; once_ = false)

#endif
