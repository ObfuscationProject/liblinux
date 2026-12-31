/* SPDX-License-Identifier: MIT */
/*
 * Threads, and what they wait for. Each has a stack of its own and runs until it sleeps, so
 * two never run at the same time and one never stops another in the middle of something.
 */
#ifndef LL_THREAD_H
#define LL_THREAD_H

#include "sync.h"

#define TASK_RUNNING 0u
#define TASK_INTERRUPTIBLE 1u
#define TASK_UNINTERRUPTIBLE 2u
#define TASK_NORMAL (TASK_INTERRUPTIBLE | TASK_UNINTERRUPTIBLE)

#define TASK_COMM_LEN 16
struct task_struct {
	/* In the queue of those that may run, or empty. */
	struct list_head ready;
	void *sp, *stack;
	unsigned int __state;
	bool signalled, done;
	void (*function)(void *data);
	void *data;
	const char *comm;
	int pid;
	/* The program whose request this thread works on, or NULL. */
	struct ll_caller *caller;
};

extern struct task_struct *ll_current;
#define current ll_current
#define __set_current_state(state) ((void)(current->__state = (state)))
#define set_current_state(state) __set_current_state(state)

/* Lets others run. Returns when the state is TASK_RUNNING, which it stays unless the caller changed it. */
void schedule(void);
#define MAX_SCHEDULE_TIMEOUT ((long)(~0ul >> 1))
/* The ticks that were left when the caller was woken, or zero. */
long schedule_timeout(long ticks);
static inline long schedule_timeout_interruptible(long ticks)
{
	__set_current_state(TASK_INTERRUPTIBLE);
	return schedule_timeout(ticks);
}
static inline long schedule_timeout_uninterruptible(long ticks)
{
	__set_current_state(TASK_UNINTERRUPTIBLE);
	return schedule_timeout(ticks);
}
int wake_up_process(struct task_struct *task);
#define wake_up_state(task, state) ((task)->__state & (state) ? wake_up_process(task) : 0)
#define get_task_comm(to, task) ((void)strscpy(to, (task)->comm))
/* The program behind the request that this thread works on wants it to end early. */
static inline int signal_pending(const struct task_struct *task)
{
	return task->signalled;
}

struct wait_queue_entry;
typedef int (*wait_queue_func_t)(struct wait_queue_entry *entry, unsigned int mode, int flags, void *key);
typedef struct wait_queue_entry {
	unsigned int flags;
	void *private;
	wait_queue_func_t func;
	struct list_head entry;
} wait_queue_entry_t;
#define WQ_FLAG_EXCLUSIVE 1u

typedef struct wait_queue_head {
	spinlock_t lock;
	struct list_head head;
} wait_queue_head_t;

#define __WAIT_QUEUE_HEAD_INITIALIZER(name) { { false }, LIST_HEAD_INIT((name).head) }
#define DECLARE_WAIT_QUEUE_HEAD(name) wait_queue_head_t name = __WAIT_QUEUE_HEAD_INITIALIZER(name)
static inline void init_waitqueue_head(wait_queue_head_t *queue)
{
	spin_lock_init(&queue->lock);
	INIT_LIST_HEAD(&queue->head);
}
static inline bool waitqueue_active(const wait_queue_head_t *queue)
{
	return !list_empty(&queue->head);
}

int default_wake_function(wait_queue_entry_t *entry, unsigned int mode, int flags, void *key);
/* The same, and takes a woken entry out of its queue. */
int autoremove_wake_function(wait_queue_entry_t *entry, unsigned int mode, int flags, void *key);
#define DEFINE_WAIT_FUNC(name, function) \
	wait_queue_entry_t name = { .private = current, .func = (function), .entry = LIST_HEAD_INIT((name).entry) }
#define DEFINE_WAIT(name) DEFINE_WAIT_FUNC(name, autoremove_wake_function)
#define DECLARE_WAITQUEUE(name, task) \
	wait_queue_entry_t name = { .private = (task), .func = default_wake_function, .entry = LIST_HEAD_INIT((name).entry) }
void add_wait_queue(wait_queue_head_t *queue, wait_queue_entry_t *entry);
void remove_wait_queue(wait_queue_head_t *queue, wait_queue_entry_t *entry);
void prepare_to_wait(wait_queue_head_t *queue, wait_queue_entry_t *entry, unsigned int state);
void prepare_to_wait_exclusive(wait_queue_head_t *queue, wait_queue_entry_t *entry, unsigned int state);
void finish_wait(wait_queue_head_t *queue, wait_queue_entry_t *entry);

/* Wakes everyone who is not exclusive and so many exclusive ones, or all of them for zero. */
void __wake_up(wait_queue_head_t *queue, unsigned int mode, int exclusive, void *key);
#define wake_up(queue) __wake_up(queue, TASK_INTERRUPTIBLE | TASK_UNINTERRUPTIBLE, 1, NULL)
#define wake_up_all(queue) __wake_up(queue, TASK_INTERRUPTIBLE | TASK_UNINTERRUPTIBLE, 0, NULL)
#define wake_up_interruptible(queue) __wake_up(queue, TASK_INTERRUPTIBLE, 1, NULL)
#define wake_up_interruptible_all(queue) __wake_up(queue, TASK_INTERRUPTIBLE, 0, NULL)

/*
 * Sleeps until the condition holds. The value is the ticks that are left and at least 1, 0 when
 * the time went by without it, or -ERESTARTSYS.
 */
#define ll_wait_event(queue, condition, state, ticks) \
	({ \
		long left_ = (ticks); \
		bool holds_ = (condition); \
		if (!holds_) { \
			DEFINE_WAIT(entry_); \
			for (;;) { \
				prepare_to_wait(&(queue), &entry_, state); \
				holds_ = (condition); \
				if (holds_ || !left_) \
					break; \
				if ((state) == TASK_INTERRUPTIBLE && signal_pending(current)) { \
					left_ = -ERESTARTSYS; \
					break; \
				} \
				left_ = schedule_timeout(left_); \
			} \
			finish_wait(&(queue), &entry_); \
		} \
		holds_ && !left_ ? 1 : left_; \
	})
#define wait_event(queue, condition) \
	((void)ll_wait_event(queue, condition, TASK_UNINTERRUPTIBLE, MAX_SCHEDULE_TIMEOUT))
/* The caller holds the lock whenever the condition is looked at. */
#define wait_event_lock_irq(queue, condition, lock) \
	do { \
		while (!(condition)) { \
			DEFINE_WAIT(entry_); \
			prepare_to_wait(&(queue), &entry_, TASK_UNINTERRUPTIBLE); \
			spin_unlock_irq(&(lock)); \
			schedule(); \
			finish_wait(&(queue), &entry_); \
			spin_lock_irq(&(lock)); \
		} \
	} while (0)
#define wait_event_timeout(queue, condition, ticks) ll_wait_event(queue, condition, TASK_UNINTERRUPTIBLE, ticks)
#define wait_event_interruptible(queue, condition) \
	(ll_wait_event(queue, condition, TASK_INTERRUPTIBLE, MAX_SCHEDULE_TIMEOUT) < 0 ? -ERESTARTSYS : 0)
#define wait_event_interruptible_timeout(queue, condition, ticks) \
	ll_wait_event(queue, condition, TASK_INTERRUPTIBLE, ticks)

struct completion {
	unsigned int done;
	wait_queue_head_t wait;
};
#define COMPLETION_INITIALIZER(name) { 0, __WAIT_QUEUE_HEAD_INITIALIZER((name).wait) }
#define DECLARE_COMPLETION(name) struct completion name = COMPLETION_INITIALIZER(name)
#define DECLARE_COMPLETION_ONSTACK(name) DECLARE_COMPLETION(name)
static inline void init_completion(struct completion *event)
{
	event->done = 0;
	init_waitqueue_head(&event->wait);
}
static inline void reinit_completion(struct completion *event)
{
	event->done = 0;
}
void complete(struct completion *event);
/* From now on nobody waits for it. */
void complete_all(struct completion *event);
bool try_wait_for_completion(struct completion *event);
void wait_for_completion(struct completion *event);
unsigned long wait_for_completion_timeout(struct completion *event, unsigned long ticks);
int wait_for_completion_interruptible(struct completion *event);
long wait_for_completion_interruptible_timeout(struct completion *event, unsigned long ticks);

#endif
