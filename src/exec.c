/* SPDX-License-Identifier: MIT */
/* Locks, timers, work and polls on the domain's only worker. */
#include "runtime.h"

volatile unsigned long jiffies;
struct mutex ll_rtnl;

static struct list_head works = LIST_HEAD_INIT(works);
static struct list_head timers = LIST_HEAD_INIT(timers);
static struct list_head polls = LIST_HEAD_INIT(polls);
static unsigned int bh_off;

void ll_exec_init(void)
{
	INIT_LIST_HEAD(&works);
	INIT_LIST_HEAD(&timers);
	INIT_LIST_HEAD(&polls);
	bh_off = 0;
}

void ll_lock(bool *taken)
{
	BUG_ON(*taken);
	*taken = true;
}

void ll_unlock(bool *taken)
{
	BUG_ON(!*taken);
	*taken = false;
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

void cond_resched(void)
{
	barrier();
}

void ll_init_work(struct work_struct *work, work_func_t func)
{
	*work = (struct work_struct){ .func = func };
	INIT_LIST_HEAD(&work->entry);
}

static void run_work(struct work_struct *work)
{
	list_del_init(&work->entry);
	work->pending = false;
	work->running = true;
	work->func(work);
	/* The handler may have queued its item again, but it may not have freed it. */
	work->running = false;
}

bool schedule_work(struct work_struct *work)
{
	if (work->disabled || work->pending)
		return false;
	work->pending = true;
	list_add_tail(&work->entry, &works);
	return true;
}

bool flush_work(struct work_struct *work)
{
	/* Waiting for the handler from inside the handler never ends. */
	BUG_ON(work->running);
	if (!work->pending)
		return false;
	run_work(work);
	return true;
}

bool cancel_work_sync(struct work_struct *work)
{
	const bool was = work->pending;

	BUG_ON(work->running);
	list_del_init(&work->entry);
	work->pending = false;
	return was;
}

bool disable_work(struct work_struct *work)
{
	const bool was = work->pending;

	BUG_ON(!++work->disabled);
	list_del_init(&work->entry);
	work->pending = false;
	return was;
}

bool disable_work_sync(struct work_struct *work)
{
	BUG_ON(work->running);
	return disable_work(work);
}

bool enable_work(struct work_struct *work)
{
	BUG_ON(!work->disabled);
	return !--work->disabled;
}

bool schedule_delayed_work(struct delayed_work *work, unsigned long delay)
{
	if (!delay)
		return !work->armed && schedule_work(&work->work);
	if (work->work.disabled || work->work.pending || work->armed)
		return false;
	work->armed = true;
	work->expires = jiffies + delay;
	list_add_tail(&work->timer, &timers);
	return true;
}

bool cancel_delayed_work_sync(struct delayed_work *work)
{
	const bool was = work->armed;

	list_del_init(&work->timer);
	work->armed = false;
	return cancel_work_sync(&work->work) || was;
}

u32 ll_exec_next(u32 limit)
{
	if (!list_empty(&polls) || !list_empty(&works))
		return 1;
	for (struct list_head *at = timers.next; at != &timers; at = at->next) {
		const long left = (long)(list_entry(at, struct delayed_work, timer)->expires - jiffies);

		limit = left < 1 ? 1 : min_t(u32, limit, left);
	}
	return limit;
}

void ll_napi_add(struct net_device *dev, struct napi_struct *napi, int (*poll)(struct napi_struct *, int), int weight)
{
	static unsigned int last_id;

	*napi = (struct napi_struct){ .dev = dev, .poll = poll, .weight = weight, .napi_id = ++last_id, .added = true };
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

static void run_poll(struct napi_struct *napi)
{
	int work;

	list_del_init(&napi->entry);
	local_bh_disable();
	work = napi->poll(napi, napi->weight);
	local_bh_enable();
	BUG_ON(work > napi->weight);
	/* A full budget asks for another turn. The poll itself completed otherwise. */
	if (work == napi->weight && napi->scheduled && list_empty(&napi->entry))
		list_add_tail(&napi->entry, &polls);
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
		schedule_work(&work->work);
	}
	BUG_ON(bh_off);
	while (turns && (!list_empty(&polls) || !list_empty(&works))) {
		--turns;
		if (!list_empty(&polls))
			run_poll(list_first_entry(&polls, struct napi_struct, entry));
		else
			run_work(list_first_entry(&works, struct work_struct, entry));
		BUG_ON(bh_off || ll_rtnl.taken);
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
