/* SPDX-License-Identifier: MIT */
/*
 * Threads on the domain's only worker. The main one runs on the stack that the supervisor gave
 * and is the scheduler: every switch goes from it or to it. While it sleeps itself, it serves
 * the device and the other threads.
 */
#include "runtime.h"

#define STACK_ORDER 2u
#define STACK_BYTES (PAGE_SIZE << STACK_ORDER)
/* The lowest word of a stack. A thread that needs more room overwrites it. */
#define STACK_END 0x57ac6e9d6b1f0e57ull

static struct task_struct main_task, first;
static _Alignas(16) u8 first_stack[STACK_BYTES];
static struct list_head ready = LIST_HEAD_INIT(ready);
struct task_struct *ll_current = &main_task;

/*
 * Keeps the registers that a function must preserve on the old stack, and continues on the new
 * one. A new thread begins with zeros in them and the address of ll_thread_start.
 */
void ll_switch(void **save, void *next);
void ll_thread_start(void) __noreturn;
#if defined(__aarch64__)
#define SAVED 12
#define START 11
__asm__(".pushsection .text.ll_switch,\"ax\",%progbits\n"
	".global ll_switch\n"
	".type ll_switch,%function\n"
	"ll_switch:\n"
	"	stp x19, x20, [sp, #-96]!\n"
	"	stp x21, x22, [sp, #16]\n"
	"	stp x23, x24, [sp, #32]\n"
	"	stp x25, x26, [sp, #48]\n"
	"	stp x27, x28, [sp, #64]\n"
	"	stp x29, x30, [sp, #80]\n"
	"	mov x9, sp\n"
	"	str x9, [x0]\n"
	"	mov sp, x1\n"
	"	ldp x21, x22, [sp, #16]\n"
	"	ldp x23, x24, [sp, #32]\n"
	"	ldp x25, x26, [sp, #48]\n"
	"	ldp x27, x28, [sp, #64]\n"
	"	ldp x29, x30, [sp, #80]\n"
	"	ldp x19, x20, [sp], #96\n"
	"	ret\n"
	".size ll_switch, . - ll_switch\n"
	".popsection\n");
#else
#define SAVED 8
#define START 6
__asm__(".pushsection .text.ll_switch,\"ax\",@progbits\n"
	".global ll_switch\n"
	".type ll_switch,@function\n"
	"ll_switch:\n"
	"	push %rbp\n"
	"	push %rbx\n"
	"	push %r12\n"
	"	push %r13\n"
	"	push %r14\n"
	"	push %r15\n"
	"	mov %rsp, (%rdi)\n"
	"	mov %rsi, %rsp\n"
	"	pop %r15\n"
	"	pop %r14\n"
	"	pop %r13\n"
	"	pop %r12\n"
	"	pop %rbx\n"
	"	pop %rbp\n"
	"	ret\n"
	".size ll_switch, . - ll_switch\n"
	".popsection\n");
#endif

void ll_thread_init(void)
{
	INIT_LIST_HEAD(&ready);
	main_task = (struct task_struct){ .comm = "main" };
	INIT_LIST_HEAD(&main_task.ready);
	ll_current = &main_task;
	first.stack = NULL;
}

void *ll_thread_main_stack(void)
{
	return ll_current == &main_task ? NULL : main_task.sp;
}

static void prepare(struct task_struct *task, void *stack, void (*function)(void *data), void *data, const char *name)
{
	u64 *const frame = (u64 *)((char *)stack + STACK_BYTES) - SAVED;

	*task = (struct task_struct){ .stack = stack, .sp = frame, .function = function, .data = data, .comm = name };
	INIT_LIST_HEAD(&task->ready);
	*(u64 *)stack = STACK_END;
	memset(frame, 0, SAVED * sizeof(*frame));
	frame[START] = (uintptr_t)ll_thread_start;
	list_add_tail(&task->ready, &ready);
}

struct task_struct *ll_thread_create(void (*function)(void *data), void *data, const char *name)
{
	struct task_struct *task = &first;
	struct page *stack = NULL;

	/* One thread always exists for the work queue, so it needs no memory from the heap. */
	if (!first.stack) {
		prepare(task, first_stack, function, data, name);
		return task;
	}
	task = kmalloc(sizeof(*task), GFP_KERNEL);
	stack = task ? ll_alloc_pages(GFP_KERNEL, STACK_ORDER) : NULL;
	if (!stack) {
		kfree(task);
		return NULL;
	}
	prepare(task, page_address(stack), function, data, name);
	return task;
}

#ifdef __SANITIZE_ADDRESS__
__attribute__((no_sanitize("address")))
#endif
void ll_thread_start(void)
{
	void *unused;

	current->function(current->data);
	current->done = true;
	ll_switch(&unused, main_task.sp);
	__builtin_unreachable();
}

bool ll_thread_ready(void)
{
	return !list_empty(&ready);
}

bool ll_thread_run(void)
{
	struct task_struct *task;

	if (list_empty(&ready))
		return false;
	BUG_ON(current != &main_task);
	task = list_first_entry(&ready, struct task_struct, ready);
	list_del_init(&task->ready);
	ll_current = task;
	ll_switch(&main_task.sp, task->sp);
	ll_current = &main_task;
	if (*(u64 *)task->stack != STACK_END || (!task->done && task->sp < task->stack))
		ll_panic("a thread needs a larger stack");
	if (task->done && task != &first) {
		__free_pages(virt_to_page(task->stack), STACK_ORDER);
		kfree(task);
	}
	return true;
}

void schedule(void)
{
	struct task_struct *const self = current;

	ll_exec_may_sleep();
	if (self == &main_task) {
		while (self->__state != TASK_RUNNING) {
			(void)ll_exec_run();
			if (self->__state == TASK_RUNNING)
				break;
			ll_wait(ll_exec_next(25));
			ll_bus_slice();
		}
		return;
	}
	if (self->__state == TASK_RUNNING)
		list_add_tail(&self->ready, &ready);
	ll_switch(&self->sp, main_task.sp);
}

/* A thread that calculates for long lets the others and the supervisor have a turn. */
void cond_resched(void)
{
	barrier();
	if (current != &main_task && !ll_exec_atomic() && current->__state == TASK_RUNNING && ll_busy())
		schedule();
}

int wake_up_process(struct task_struct *task)
{
	if (task->__state == TASK_RUNNING)
		return 0;
	task->__state = TASK_RUNNING;
	if (task != &main_task && task != current && list_empty(&task->ready))
		list_add_tail(&task->ready, &ready);
	return 1;
}

struct alarm {
	struct timer_list timer;
	struct task_struct *task;
};

static void ring(struct timer_list *timer)
{
	wake_up_process(container_of(timer, struct alarm, timer)->task);
}

void ll_thread_pause(unsigned long ticks)
{
	struct alarm alarm = { .task = current };

	ll_timer_setup(&alarm.timer, ring);
	mod_timer(&alarm.timer, jiffies + ticks);
	schedule();
	timer_delete_sync(&alarm.timer);
}

long schedule_timeout(long ticks)
{
	const unsigned long begin = jiffies;
	long left;

	if (ticks == MAX_SCHEDULE_TIMEOUT) {
		schedule();
		return ticks;
	}
	if (ticks <= 0) {
		__set_current_state(TASK_RUNNING);
		return 0;
	}
	/* The tick that the domain knows may be a while old. */
	ll_thread_pause((unsigned long)ticks + 1);
	left = ticks - (long)(jiffies - begin);
	return left < 0 ? 0 : left;
}

int default_wake_function(wait_queue_entry_t *entry, unsigned int mode, int flags, void *key)
{
	struct task_struct *const task = entry->private;

	(void)flags, (void)key;
	return task->__state & mode ? wake_up_process(task) : 0;
}

int autoremove_wake_function(wait_queue_entry_t *entry, unsigned int mode, int flags, void *key)
{
	const int woken = default_wake_function(entry, mode, flags, key);

	if (woken)
		list_del_init(&entry->entry);
	return woken;
}

void add_wait_queue(wait_queue_head_t *queue, wait_queue_entry_t *entry)
{
	entry->flags &= ~WQ_FLAG_EXCLUSIVE;
	list_add(&entry->entry, &queue->head);
}

void remove_wait_queue(wait_queue_head_t *queue, wait_queue_entry_t *entry)
{
	(void)queue;
	list_del_init(&entry->entry);
}

void prepare_to_wait(wait_queue_head_t *queue, wait_queue_entry_t *entry, unsigned int state)
{
	entry->flags &= ~WQ_FLAG_EXCLUSIVE;
	if (list_empty(&entry->entry))
		list_add(&entry->entry, &queue->head);
	set_current_state(state);
}

void prepare_to_wait_exclusive(wait_queue_head_t *queue, wait_queue_entry_t *entry, unsigned int state)
{
	entry->flags |= WQ_FLAG_EXCLUSIVE;
	if (list_empty(&entry->entry))
		list_add_tail(&entry->entry, &queue->head);
	set_current_state(state);
}

void finish_wait(wait_queue_head_t *queue, wait_queue_entry_t *entry)
{
	(void)queue;
	__set_current_state(TASK_RUNNING);
	list_del_init(&entry->entry);
}

void __wake_up(wait_queue_head_t *queue, unsigned int mode, int exclusive, void *key)
{
	for (struct list_head *at = queue->head.next, *next; at != &queue->head; at = next) {
		wait_queue_entry_t *const entry = list_entry(at, wait_queue_entry_t, entry);
		const bool alone = entry->flags & WQ_FLAG_EXCLUSIVE;

		next = at->next;
		if (entry->func(entry, mode, 0, key) && alone && exclusive && !--exclusive)
			return;
	}
}

#define FOR_EVERYONE (~0u / 2)

void complete(struct completion *event)
{
	if (event->done != FOR_EVERYONE)
		++event->done;
	wake_up(&event->wait);
}

void complete_all(struct completion *event)
{
	event->done = FOR_EVERYONE;
	wake_up_all(&event->wait);
}

bool try_wait_for_completion(struct completion *event)
{
	if (!event->done)
		return false;
	if (event->done != FOR_EVERYONE)
		--event->done;
	return true;
}

static long await(struct completion *event, unsigned int state, long ticks)
{
	DEFINE_WAIT(entry);

	while (!event->done && ticks) {
		if (state == TASK_INTERRUPTIBLE && signal_pending(current)) {
			ticks = -ERESTARTSYS;
			break;
		}
		prepare_to_wait_exclusive(&event->wait, &entry, state);
		ticks = schedule_timeout(ticks);
	}
	finish_wait(&event->wait, &entry);
	if (ticks < 0 || !try_wait_for_completion(event))
		return ticks;
	return ticks ? ticks : 1;
}

void wait_for_completion(struct completion *event)
{
	(void)await(event, TASK_UNINTERRUPTIBLE, MAX_SCHEDULE_TIMEOUT);
}

unsigned long wait_for_completion_timeout(struct completion *event, unsigned long ticks)
{
	return (unsigned long)await(event, TASK_UNINTERRUPTIBLE, (long)ticks);
}

int wait_for_completion_interruptible(struct completion *event)
{
	return await(event, TASK_INTERRUPTIBLE, MAX_SCHEDULE_TIMEOUT) < 0 ? -ERESTARTSYS : 0;
}

long wait_for_completion_interruptible_timeout(struct completion *event, unsigned long ticks)
{
	return await(event, TASK_INTERRUPTIBLE, (long)ticks);
}

struct lock_waiter {
	struct list_head entry;
	struct task_struct *task;
};

bool mutex_trylock(struct mutex *lock)
{
	if (lock->owner)
		return false;
	lock->owner = current;
	return true;
}

static int acquire(struct mutex *lock, unsigned int state)
{
	struct lock_waiter waiter = { .task = current };

	ll_exec_may_sleep();
	if (mutex_trylock(lock))
		return 0;
	if (lock->owner == current)
		ll_panic("a thread waits for a lock that it holds");
	list_add_tail(&waiter.entry, &lock->waiters);
	/* The owner hands the lock over, so nobody can come in between. */
	while (lock->owner != current && !(state == TASK_INTERRUPTIBLE && signal_pending(current))) {
		__set_current_state(state);
		schedule();
	}
	list_del_init(&waiter.entry);
	return lock->owner == current ? 0 : -EINTR;
}

void mutex_lock(struct mutex *lock)
{
	(void)acquire(lock, TASK_UNINTERRUPTIBLE);
}

int mutex_lock_interruptible(struct mutex *lock)
{
	return acquire(lock, TASK_INTERRUPTIBLE);
}

void mutex_unlock(struct mutex *lock)
{
	struct lock_waiter *next;

	BUG_ON(lock->owner != current);
	lock->owner = NULL;
	if (list_empty(&lock->waiters))
		return;
	next = list_first_entry(&lock->waiters, struct lock_waiter, entry);
	list_del_init(&next->entry);
	lock->owner = next->task;
	wake_up_process(next->task);
}
