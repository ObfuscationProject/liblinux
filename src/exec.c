/* SPDX-License-Identifier: MIT */
/* Spinlocks, timers, work and polls on the domain's only worker. */
#include "runtime.h"

volatile unsigned long jiffies;
DEFINE_MUTEX(ll_rtnl);

static struct list_head works = LIST_HEAD_INIT(works);
static struct list_head timers = LIST_HEAD_INIT(timers);
static struct list_head polls = LIST_HEAD_INIT(polls);
static struct list_head soft = LIST_HEAD_INIT(soft);
static unsigned int bh_off, spinning;

/*
 * A thread that works through the queue. The first one always stays. Another starts when all are
 * asleep in the middle of some work and more is queued, and it ends when nothing is left.
 */
struct worker {
	struct list_head entry;
	struct work_struct *work;
	struct workqueue_struct *queue;
	struct task_struct *task;
	bool idle;
};
#define WORKERS 16u
static struct worker keeper;
static struct list_head workers = LIST_HEAD_INIT(workers);
static unsigned int worker_count;
static DECLARE_WAIT_QUEUE_HEAD(finished);
static struct rcu_head *given_away;

struct workqueue_struct ll_system_queue;

void ll_exec_init(void)
{
	jiffies = 0;
	ll_system_queue = (struct workqueue_struct){ .name = "events" };
	INIT_LIST_HEAD(&works);
	INIT_LIST_HEAD(&timers);
	INIT_LIST_HEAD(&polls);
	INIT_LIST_HEAD(&soft);
	INIT_LIST_HEAD(&workers);
	init_waitqueue_head(&finished);
	mutex_init(&ll_rtnl);
	keeper = (struct worker){ 0 };
	given_away = NULL;
	worker_count = 0;
	bh_off = spinning = 0;
	ll_thread_init();
}

void ll_spin_lock(bool *taken)
{
	BUG_ON(*taken);
	*taken = true;
	++spinning;
}

void ll_spin_unlock(bool *taken)
{
	BUG_ON(!*taken);
	*taken = false;
	--spinning;
}

bool ll_exec_atomic(void)
{
	return bh_off || spinning;
}

void ll_exec_may_sleep(void)
{
	BUG_ON(ll_exec_atomic());
}

void local_bh_disable(void)
{
	++bh_off;
}

void local_bh_enable(void)
{
	BUG_ON(!bh_off);
	--bh_off;
}

void ll_init_work(struct work_struct *work, work_func_t func)
{
	*work = (struct work_struct){ .func = func };
	INIT_LIST_HEAD(&work->entry);
}

static struct worker *runner(const struct work_struct *work)
{
	for (struct list_head *at = workers.next; at != &workers; at = at->next) {
		struct worker *const worker = list_entry(at, struct worker, entry);

		if (worker->work == work)
			return worker;
	}
	return NULL;
}

/* One item never runs twice at the same time, and an ordered queue has one at work. */
static struct work_struct *next_work(void)
{
	for (struct list_head *at = works.next; at != &works; at = at->next) {
		struct work_struct *const work = list_entry(at, struct work_struct, entry);

		if (!runner(work) && !(work->queue && work->queue->ordered && work->queue->busy))
			return work;
	}
	return NULL;
}

static bool withdraw(struct work_struct *work)
{
	const bool was = work->pending;

	list_del_init(&work->entry);
	work->pending = false;
	if (was && work->queue && !--work->queue->waiting)
		wake_up_all(&finished);
	return was;
}

static void serve(void *data)
{
	struct worker *const self = data;

	self->task = current;
	for (;;) {
		struct work_struct *const work = next_work();

		if (work) {
			withdraw(work);
			++work->starts;
			self->work = work;
			self->queue = work->queue;
			if (self->queue)
				self->queue->busy = true;
			work->func(work);
			/* The function may have freed its item. */
			self->work = NULL;
			if (self->queue)
				self->queue->busy = false;
			self->queue = NULL;
			BUG_ON(ll_exec_atomic() || ll_rtnl.owner == current);
			wake_up_all(&finished);
			schedule();
		} else if (self == &keeper) {
			self->idle = true;
			__set_current_state(TASK_UNINTERRUPTIBLE);
			schedule();
			self->idle = false;
		} else {
			break;
		}
	}
	list_del_init(&self->entry);
	--worker_count;
	kfree(self);
}

static void hire(void)
{
	struct worker *const worker = worker_count ? kzalloc(sizeof(*worker), GFP_KERNEL) : &keeper;

	if (!worker || worker_count == WORKERS || !ll_thread_create(serve, worker, "worker")) {
		/* The queue moves on when one of the others wakes up. */
		if (worker != &keeper)
			kfree(worker);
		return;
	}
	list_add_tail(&worker->entry, &workers);
	++worker_count;
}

bool queue_work(struct workqueue_struct *queue, struct work_struct *work)
{
	if (work->disabled || work->pending)
		return false;
	work->pending = true;
	work->queue = queue;
	if (queue)
		++queue->waiting;
	list_add_tail(&work->entry, &works);
	if (keeper.idle)
		wake_up_process(keeper.task);
	return true;
}

struct work_struct *current_work(void)
{
	const struct worker *worker;

	list_for_each_entry(worker, &workers, entry)
		if (worker->task == current)
			return worker->work;
	return NULL;
}

/* A thread that waits for the end of its own work never wakes up. */
static void check_waiter(const struct work_struct *work)
{
	const struct worker *const worker = runner(work);

	BUG_ON(worker && worker->task == current);
}

bool flush_work(struct work_struct *work)
{
	/* Waits for the run that was asked for last, not for later ones. */
	const unsigned int last = work->starts + work->pending;

	check_waiter(work);
	if (!work->pending && !runner(work))
		return false;
	wait_event(finished, (int)(work->starts - last) > 0 || (!runner(work) && (work->starts == last || !work->pending)));
	return true;
}

bool cancel_work_sync(struct work_struct *work)
{
	const bool was = withdraw(work);

	check_waiter(work);
	/* Meanwhile the function cannot queue its item again. */
	++work->disabled;
	wait_event(finished, !runner(work));
	--work->disabled;
	return was;
}

bool disable_work(struct work_struct *work)
{
	BUG_ON(!++work->disabled);
	return withdraw(work);
}

bool disable_work_sync(struct work_struct *work)
{
	const bool was = disable_work(work);

	check_waiter(work);
	wait_event(finished, !runner(work));
	return was;
}

bool enable_work(struct work_struct *work)
{
	BUG_ON(!work->disabled);
	return !--work->disabled;
}

struct workqueue_struct *ll_alloc_queue(const char *name, bool ordered)
{
	struct workqueue_struct *const queue = kzalloc(sizeof(*queue), GFP_KERNEL);

	if (queue) {
		queue->name = name;
		queue->ordered = ordered;
	}
	return queue;
}

static bool in_use(const struct workqueue_struct *queue)
{
	const struct worker *worker;

	if (queue->waiting)
		return true;
	list_for_each_entry(worker, &workers, entry)
		if (worker->queue == queue)
			return true;
	return false;
}

void flush_workqueue(struct workqueue_struct *queue)
{
	const struct worker *worker;

	BUG_ON(!queue);
	list_for_each_entry(worker, &workers, entry)
		BUG_ON(worker->queue == queue && worker->task == current);
	wait_event(finished, !in_use(queue));
}

void destroy_workqueue(struct workqueue_struct *queue)
{
	flush_workqueue(queue);
	kfree(queue);
}

bool queue_delayed_work(struct workqueue_struct *queue, struct delayed_work *work, unsigned long delay)
{
	if (!delay)
		return !work->armed && queue_work(queue, &work->work);
	if (work->work.disabled || work->work.pending || work->armed)
		return false;
	work->armed = true;
	work->work.queue = queue;
	work->expires = jiffies + delay;
	list_add_tail(&work->timer, &timers);
	return true;
}

static bool disarm(struct delayed_work *work)
{
	const bool was = work->armed;

	list_del_init(&work->timer);
	work->armed = false;
	return was;
}

bool mod_delayed_work(struct workqueue_struct *queue, struct delayed_work *work, unsigned long delay)
{
	const bool armed = disarm(work), was = withdraw(&work->work) || armed;

	queue_delayed_work(queue, work, delay);
	return was;
}

bool flush_delayed_work(struct delayed_work *work)
{
	if (disarm(work))
		queue_work(work->work.queue, &work->work);
	return flush_work(&work->work);
}

bool cancel_delayed_work_sync(struct delayed_work *work)
{
	const bool was = disarm(work);

	return cancel_work_sync(&work->work) || was;
}

void ll_timer_setup(struct timer_list *timer, void (*function)(struct timer_list *timer))
{
	*timer = (struct timer_list){ .function = function };
	INIT_LIST_HEAD(&timer->entry);
}

int mod_timer(struct timer_list *timer, unsigned long expires)
{
	const bool was = timer_pending(timer);

	timer->expires = expires;
	if (!was)
		list_add_tail(&timer->entry, &soft);
	return was;
}

int timer_delete_sync(struct timer_list *timer)
{
	const bool was = timer_pending(timer);

	list_del_init(&timer->entry);
	return was;
}

/* One due timer. Its function may arm or delete any other one, so the walk starts again. */
static bool run_timer(void)
{
	for (struct list_head *at = soft.next; at != &soft; at = at->next) {
		struct timer_list *timer = list_entry(at, struct timer_list, entry);

		if ((long)(jiffies - timer->expires) < 0)
			continue;
		list_del_init(at);
		local_bh_disable();
		timer->function(timer);
		local_bh_enable();
		return true;
	}
	return false;
}

static u32 until(unsigned long expires, u32 limit)
{
	const long left = (long)(expires - jiffies);

	return left < 1 ? 1 : min_t(u32, limit, left);
}

u32 ll_exec_next(u32 limit)
{
	if (!list_empty(&polls) || given_away || ll_thread_ready() || next_work())
		return 1;
	for (struct list_head *at = timers.next; at != &timers; at = at->next)
		limit = until(list_entry(at, struct delayed_work, timer)->expires, limit);
	for (struct list_head *at = soft.next; at != &soft; at = at->next)
		limit = until(list_entry(at, struct timer_list, entry)->expires, limit);
	return limit;
}

void ll_napi_add(struct net_device *dev, struct napi_struct *napi, int (*poll)(struct napi_struct *, int), int weight,
		 bool sends)
{
	static unsigned int last_id;

	*napi = (struct napi_struct){ .dev = dev, .poll = poll, .weight = weight, .napi_id = ++last_id, .added = true,
				       .sends = sends };
	INIT_LIST_HEAD(&napi->entry);
}

void __netif_napi_del(struct napi_struct *napi)
{
	BUG_ON(napi->enabled);
	napi->added = false;
}

void napi_enable(struct napi_struct *napi)
{
	BUG_ON(!napi->added || napi->enabled);
	napi->enabled = true;
	napi->scheduled = napi->missed = false;
}

void napi_disable(struct napi_struct *napi)
{
	/* Linux would wait here for ever. */
	BUG_ON(!napi->enabled);
	list_del_init(&napi->entry);
	napi->enabled = napi->scheduled = napi->missed = false;
}

bool napi_schedule_prep(struct napi_struct *napi)
{
	if (!napi->enabled)
		return false;
	if (napi->scheduled) {
		napi->missed = true;
		return false;
	}
	napi->scheduled = true;
	return true;
}

void __napi_schedule(struct napi_struct *napi)
{
	BUG_ON(!napi->scheduled || !list_empty(&napi->entry));
	list_add_tail(&napi->entry, &polls);
}

bool napi_complete_done(struct napi_struct *napi, int work)
{
	(void)work;
	BUG_ON(!napi->scheduled);
	if (napi->missed) {
		napi->missed = false;
		if (list_empty(&napi->entry))
			list_add_tail(&napi->entry, &polls);
		return false;
	}
	napi->scheduled = false;
	return true;
}

bool napi_if_scheduled_mark_missed(struct napi_struct *napi)
{
	if (!napi->enabled)
		return true;
	if (napi->scheduled)
		napi->missed = true;
	return napi->scheduled;
}

static void run_poll(struct napi_struct *napi, int budget)
{
	int work;

	list_del_init(&napi->entry);
	local_bh_disable();
	work = napi->poll(napi, budget);
	local_bh_enable();
	BUG_ON(work > budget);
	/* A full budget asks for another turn. The poll itself completed otherwise. */
	if (work == budget && napi->scheduled && list_empty(&napi->entry))
		list_add_tail(&napi->entry, &polls);
}

void napi_synchronize(const struct napi_struct *napi)
{
	ll_exec_may_sleep();
	while (napi->scheduled) {
		/* Another part of the driver owns the poll and would never let go. */
		BUG_ON(list_empty(&napi->entry));
		run_poll((struct napi_struct *)napi, napi->weight);
	}
}

/* The next poll. False when none is left but those whose frames the native side has no room for. */
static bool run_next_poll(void)
{
	for (struct list_head *at = polls.next; at != &polls; at = at->next) {
		struct napi_struct *napi = list_entry(at, struct napi_struct, entry);
		/* One that only collects sent frames needs no room. */
		const int budget = napi->sends ? napi->weight : ll_service_budget(napi->weight);

		if (budget) {
			run_poll(napi, budget);
			return true;
		}
	}
	return false;
}

void call_rcu(struct rcu_head *head, void (*func)(struct rcu_head *head))
{
	head->func = func;
	head->next = given_away;
	given_away = head;
}

static void free_memory(struct rcu_head *head)
{
	kfree(head->memory);
}

void ll_kfree_rcu(struct rcu_head *head, void *memory)
{
	head->memory = memory;
	call_rcu(head, free_memory);
}

/* The caller may sleep, so it is no reader. */
void rcu_barrier(void)
{
	while (given_away) {
		struct rcu_head *const head = given_away;

		given_away = head->next;
		local_bh_disable();
		head->func(head);
		local_bh_enable();
	}
}

bool ll_exec_run(void)
{
	unsigned int turns = 64;

	for (struct list_head *at = timers.next, *next; at != &timers; at = next) {
		struct delayed_work *work = list_entry(at, struct delayed_work, timer);

		next = at->next;
		if ((long)(jiffies - work->expires) < 0)
			continue;
		list_del_init(at);
		work->armed = false;
		queue_work(work->work.queue, &work->work);
	}
	BUG_ON(ll_exec_atomic());
	rcu_barrier();
	while (turns && run_timer())
		--turns;
	for (; turns; --turns) {
		const bool polled = run_next_poll();

		/* In turns, because a driver without memory asks for a poll again and again. */
		if (!ll_thread_ready() && next_work())
			hire();
		if (!ll_thread_run() && !polled)
			break;
	}
	return turns != 0;
}

bool zalloc_cpumask_var(cpumask_var_t *mask, gfp_t flags)
{
	*mask = kzalloc(sizeof(struct cpumask), flags);
	return *mask != NULL;
}

void free_cpumask_var(cpumask_var_t mask)
{
	kfree(mask);
}

int cpuhp_setup_state_multi(enum cpuhp_state state, const char *name, ll_cpu_callback up, ll_cpu_callback down)
{
	(void)name, (void)up, (void)down;
	/* A dynamic state is answered with its number. */
	return state == CPUHP_AP_ONLINE_DYN ? (int)state : 0;
}

void cpuhp_remove_multi_state(enum cpuhp_state state)
{
	(void)state;
}

int cpuhp_state_add_instance_nocalls(enum cpuhp_state state, struct hlist_node *node)
{
	(void)state, (void)node;
	return 0;
}

int cpuhp_state_remove_instance_nocalls(enum cpuhp_state state, struct hlist_node *node)
{
	(void)state, (void)node;
	return 0;
}
