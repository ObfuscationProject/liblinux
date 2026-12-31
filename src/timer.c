/* SPDX-License-Identifier: MIT */
/* Timers in nanoseconds, functions that run soon, and threads with a queue. */
#include <ll/misc.h>
#include <ll/thread.h>

/* Ticks until a time has passed for certain. */
static unsigned long ticks_until(ktime_t time)
{
	const s64 left = time - ktime_get();

	return left <= 0 ? 0 : (unsigned long)DIV_ROUND_UP((u64)left, NSEC_PER_SEC / HZ);
}

static void expire(struct timer_list *item)
{
	struct hrtimer *const timer = container_of(item, struct hrtimer, timer);

	if (ktime_before(ktime_get(), timer->node.expires)) {
		mod_timer(item, jiffies + max(ticks_until(timer->node.expires), 1ul));
		return;
	}
	if (timer->function(timer) == HRTIMER_RESTART)
		mod_timer(item, jiffies + max(ticks_until(timer->node.expires), 1ul));
}

void hrtimer_setup(struct hrtimer *timer, enum hrtimer_restart (*function)(struct hrtimer *timer), int clock,
		   enum hrtimer_mode mode)
{
	(void)clock, (void)mode;
	timer->function = function;
	timer->node.expires = 0;
	ll_timer_setup(&timer->timer, expire);
}

void hrtimer_start(struct hrtimer *timer, ktime_t time, enum hrtimer_mode mode)
{
	timer->node.expires = mode == HRTIMER_MODE_REL ? ktime_add(ktime_get(), time) : time;
	mod_timer(&timer->timer, jiffies + ticks_until(timer->node.expires));
}

int hrtimer_cancel(struct hrtimer *timer)
{
	return timer_delete_sync(&timer->timer);
}

u64 hrtimer_forward(struct hrtimer *timer, ktime_t now, ktime_t interval)
{
	const s64 late = now - timer->node.expires;
	u64 times;

	if (late < 0 || interval <= 0)
		return 0;
	times = (u64)late / (u64)interval + 1;
	timer->node.expires += (s64)times * interval;
	return times;
}

static void run_soon(struct timer_list *item)
{
	struct irq_work *const work = container_of(item, struct irq_work, timer);

	work->func(work);
}

void init_irq_work(struct irq_work *work, void (*func)(struct irq_work *work))
{
	work->func = func;
	ll_timer_setup(&work->timer, run_soon);
}

bool irq_work_queue(struct irq_work *work)
{
	return !mod_timer(&work->timer, jiffies);
}

static void run_item(struct work_struct *item)
{
	struct kthread_work *const work = container_of(item, struct kthread_work, item);

	work->func(work);
}

void kthread_init_work(struct kthread_work *work, void (*func)(struct kthread_work *work))
{
	INIT_WORK(&work->item, run_item);
	work->func = func;
}

struct kthread_worker *kthread_run_worker(unsigned int flags, const char *name, ...)
{
	struct kthread_worker *const worker = kzalloc(sizeof(*worker), GFP_KERNEL);

	(void)flags;
	if (worker)
		worker->queue = alloc_ordered_workqueue(name, 0);
	if (worker && worker->queue)
		return worker;
	kfree(worker);
	return ERR_PTR(-ENOMEM);
}

void kthread_destroy_worker(struct kthread_worker *worker)
{
	destroy_workqueue(worker->queue);
	kfree(worker);
}
