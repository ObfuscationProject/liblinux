/* SPDX-License-Identifier: MIT */
/*
 * Execution inside the domain: one worker, one logical CPU. Interrupt handlers, soft
 * interrupts and timers run one after another from the worker's loop, never in the middle of
 * other code. Work and other threads change only where one sleeps. A spinlock therefore can
 * only be found taken by a mistake, and such a mistake ends the domain. A mutex may be held by
 * a thread that sleeps, and others wait for it.
 */
#ifndef LL_SYNC_H
#define LL_SYNC_H

#include "base.h"

struct list_head {
	struct list_head *next, *prev;
};

#define LIST_HEAD_INIT(name) { &(name), &(name) }
static inline void INIT_LIST_HEAD(struct list_head *list)
{
	list->next = list->prev = list;
}
static inline bool list_empty(const struct list_head *list)
{
	return list->next == list;
}
static inline void list_add(struct list_head *entry, struct list_head *list)
{
	entry->prev = list;
	entry->next = list->next;
	list->next->prev = entry;
	list->next = entry;
}
static inline void list_add_tail(struct list_head *entry, struct list_head *list)
{
	entry->prev = list->prev;
	entry->next = list;
	list->prev->next = entry;
	list->prev = entry;
}
static inline void list_del_init(struct list_head *entry)
{
	entry->prev->next = entry->next;
	entry->next->prev = entry->prev;
	INIT_LIST_HEAD(entry);
}
#define list_entry(pointer, type, member) container_of(pointer, type, member)
#define list_first_entry(list, type, member) list_entry((list)->next, type, member)

struct hlist_node {
	struct hlist_node *next, **pprev;
};
struct hlist_head {
	struct hlist_node *first;
};
#define hlist_entry_safe(pointer, type, member) \
	({ __auto_type node_ = (pointer); node_ ? container_of(node_, type, member) : NULL; })

typedef struct {
	int counter;
} atomic_t;
typedef struct {
	atomic_t refs;
} refcount_t;

static inline int atomic_read(const atomic_t *value)
{
	return READ_ONCE(value->counter);
}
static inline void atomic_set(atomic_t *value, int next)
{
	WRITE_ONCE(value->counter, next);
}
static inline int atomic_add_return(int change, atomic_t *value)
{
	return __atomic_add_fetch(&value->counter, change, __ATOMIC_SEQ_CST);
}
static inline void refcount_set(refcount_t *count, int value)
{
	atomic_set(&count->refs, value);
}
static inline void refcount_inc(refcount_t *count)
{
	BUG_ON(atomic_add_return(1, &count->refs) < 2);
}
static inline bool refcount_dec_and_test(refcount_t *count)
{
	const int left = atomic_add_return(-1, &count->refs);

	BUG_ON(left < 0);
	return left == 0;
}

static inline void set_bit(long bit, volatile unsigned long *bits)
{
	__atomic_or_fetch(&bits[bit / 64], 1ul << (bit % 64), __ATOMIC_RELAXED);
}
static inline void clear_bit(long bit, volatile unsigned long *bits)
{
	__atomic_and_fetch(&bits[bit / 64], ~(1ul << (bit % 64)), __ATOMIC_RELAXED);
}
static inline bool test_bit(long bit, const volatile unsigned long *bits)
{
	return (bits[bit / 64] >> (bit % 64)) & 1;
}

static inline bool test_and_set_bit(long bit, volatile unsigned long *bits)
{
	return (__atomic_fetch_or(&bits[bit / 64], 1ul << (bit % 64), __ATOMIC_SEQ_CST) >> (bit % 64)) & 1;
}
static inline unsigned long ll_next_bit(const unsigned long *bits, unsigned long count, unsigned long from)
{
	while (from < count && !test_bit((long)from, bits))
		++from;
	return from;
}
#define for_each_set_bit(bit, bits, count) \
	for ((bit) = ll_next_bit(bits, count, 0); (bit) < (count); (bit) = ll_next_bit(bits, count, (bit) + 1))
#define __set_bit(bit, bits) set_bit(bit, bits)
#define __clear_bit(bit, bits) clear_bit(bit, bits)
#define BITS_PER_LONG 64
#define BITS_TO_LONGS(count) DIV_ROUND_UP(count, BITS_PER_LONG)

typedef struct {
	bool taken;
} spinlock_t;
struct task_struct;
struct mutex {
	struct task_struct *owner;
	struct list_head waiters;
};

/* No sleep until the unlock. */
void ll_spin_lock(bool *taken);
void ll_spin_unlock(bool *taken);
/* Soft interrupts are held back while the count is not zero. */
void local_bh_disable(void);
void local_bh_enable(void);

#define spin_lock_init(lock) ((void)((lock)->taken = false))
#define spin_lock(lock) ll_spin_lock(&(lock)->taken)
#define spin_unlock(lock) ll_spin_unlock(&(lock)->taken)
#define spin_lock_bh(lock) do { local_bh_disable(); spin_lock(lock); } while (0)
#define spin_unlock_bh(lock) do { spin_unlock(lock); local_bh_enable(); } while (0)
static inline void mutex_init(struct mutex *lock)
{
	lock->owner = NULL;
	INIT_LIST_HEAD(&lock->waiters);
}
#define mutex_destroy(lock) BUG_ON((lock)->owner)
#define mutex_is_locked(lock) ((lock)->owner != NULL)
void mutex_lock(struct mutex *lock);
int mutex_lock_interruptible(struct mutex *lock);
bool mutex_trylock(struct mutex *lock);
void mutex_unlock(struct mutex *lock);

#define cpu_relax() barrier()
/* A driver may call this in a loop that waits for its device. The supervisor sees the call. */
void cond_resched(void);

/* Handlers run only from the worker's loop, so masking them changes nothing. */
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; spin_lock(lock); } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); spin_unlock(lock); } while (0)
#define spin_lock_irq(lock) spin_lock(lock)
#define spin_unlock_irq(lock) spin_unlock(lock)
#define DEFINE_MUTEX(name) struct mutex name = { NULL, LIST_HEAD_INIT((name).waiters) }
#define DEFINE_SPINLOCK(name) spinlock_t name = { false }
#define might_sleep() barrier()

/* Order of accesses to memory that a device shares. */
#if defined(__aarch64__)
#define mb() __asm__ volatile("dsb sy" ::: "memory")
#define rmb() __asm__ volatile("dsb ld" ::: "memory")
#define wmb() __asm__ volatile("dsb st" ::: "memory")
#define dma_rmb() __asm__ volatile("dmb oshld" ::: "memory")
#define dma_wmb() __asm__ volatile("dmb oshst" ::: "memory")
#define smp_mb() __asm__ volatile("dmb ish" ::: "memory")
#else
#define mb() __asm__ volatile("mfence" ::: "memory")
#define rmb() __asm__ volatile("lfence" ::: "memory")
#define wmb() __asm__ volatile("sfence" ::: "memory")
#define dma_rmb() barrier()
#define dma_wmb() barrier()
#define smp_mb() __asm__ volatile("lock; addl $0,-4(%%rsp)" ::: "memory", "cc")
#endif
#define smp_rmb() dma_rmb()
#define smp_wmb() dma_wmb()
#define prefetch(address) __builtin_prefetch(address)

/* No reader can be suspended while an update runs, so a grace period is always over. */
#define rcu_read_lock() barrier()
#define rcu_read_unlock() barrier()
#define rcu_dereference(pointer) READ_ONCE(pointer)
#define rcu_access_pointer(pointer) READ_ONCE(pointer)
#define rcu_dereference_protected(pointer, condition) (pointer)
#define rcu_assign_pointer(pointer, value) __atomic_store_n(&(pointer), value, __ATOMIC_RELEASE)
#define RCU_INIT_POINTER(pointer, value) WRITE_ONCE(pointer, value)
#define synchronize_rcu() barrier()
#define synchronize_net() synchronize_rcu()

/* Statistics that a 64-bit reader can never see half written. */
struct u64_stats_sync {
};
typedef struct {
	u64 value;
} u64_stats_t;
#define u64_stats_init(sync) ((void)(sync))
#define u64_stats_update_begin(sync) ((void)(sync))
#define u64_stats_update_end(sync) ((void)(sync))
#define u64_stats_update_begin_irqsave(sync) ({ (void)(sync); 0ul; })
#define u64_stats_update_end_irqrestore(sync, flags) ((void)(sync), (void)(flags))
#define u64_stats_fetch_begin(sync) ({ (void)(sync); 0u; })
#define u64_stats_fetch_retry(sync, start) ({ (void)(sync); (void)(start); false; })
static inline u64 u64_stats_read(const u64_stats_t *stat)
{
	return stat->value;
}
static inline void u64_stats_set(u64_stats_t *stat, u64 value)
{
	stat->value = value;
}
static inline void u64_stats_add(u64_stats_t *stat, u64 more)
{
	stat->value += more;
}
static inline void u64_stats_inc(u64_stats_t *stat)
{
	++stat->value;
}

#define NR_CPUS 1
#define nr_cpu_ids 1u
struct cpumask {
	unsigned long bits[1];
};
typedef struct cpumask *cpumask_var_t;
#define cpumask_bits(mask) ((mask)->bits)
static inline void cpumask_clear(struct cpumask *mask)
{
	mask->bits[0] = 0;
}
static inline void cpumask_set_cpu(unsigned int cpu, struct cpumask *mask)
{
	set_bit(cpu, mask->bits);
}
bool zalloc_cpumask_var(cpumask_var_t *mask, gfp_t flags);
void free_cpumask_var(cpumask_var_t mask);
#define num_online_cpus() 1u
#define smp_processor_id() 0
#define raw_smp_processor_id() 0
#define cpus_read_lock() barrier()
#define cpus_read_unlock() barrier()
#define cpu_online_mask ((const struct cpumask *)&(const struct cpumask){ { 1 } })
/* The only CPU, once, wherever the walk starts. */
#define for_each_online_cpu_wrap(cpu, start) for ((cpu) = 0 * (start); (cpu) < 1; ++(cpu))

enum cpuhp_state {
	CPUHP_VIRT_NET_DEAD = 1,
	CPUHP_AP_ONLINE_DYN,
};
/* CPUs never come or go in the domain, so the callbacks are checked and never called. */
typedef int (*ll_cpu_callback)(unsigned int cpu, struct hlist_node *node);
int cpuhp_setup_state_multi(enum cpuhp_state state, const char *name, ll_cpu_callback up, ll_cpu_callback down);
void cpuhp_remove_multi_state(enum cpuhp_state state);
int cpuhp_state_add_instance_nocalls(enum cpuhp_state state, struct hlist_node *node);
int cpuhp_state_remove_instance_nocalls(enum cpuhp_state state, struct hlist_node *node);

/* Ticks of 10 ms, as the supervisor counts them. */
#define HZ 100
extern volatile unsigned long jiffies;
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define time_after_eq(a, b) (!time_before(a, b))
#define msecs_to_jiffies(ms) DIV_ROUND_UP((unsigned long)(ms), 1000 / HZ)
/* The next whole second, so that slow timers meet. */
#define round_jiffies(ticks) (DIV_ROUND_UP(ticks, HZ) * HZ)
static inline unsigned int jiffies_to_usecs(unsigned long ticks)
{
	return (unsigned int)(ticks * (1000000 / HZ));
}

/* A soft interrupt at a time. Its function never sleeps. */
struct timer_list {
	struct list_head entry;
	void (*function)(struct timer_list *timer);
	unsigned long expires;
};
void ll_timer_setup(struct timer_list *timer, void (*function)(struct timer_list *timer));
#define timer_setup(timer, function, flags) ((void)(flags), ll_timer_setup(timer, function))
#define timer_container_of(variable, timer, field) container_of(timer, __typeof__(*(variable)), field)
int mod_timer(struct timer_list *timer, unsigned long expires);
int timer_delete_sync(struct timer_list *timer);
#define timer_pending(timer) (!list_empty(&(timer)->entry))

struct work_struct;
typedef void (*work_func_t)(struct work_struct *work);
struct work_struct {
	struct list_head entry;
	work_func_t func;
	/* How often the function was started. */
	unsigned int starts;
	u16 disabled;
	bool pending;
};
struct delayed_work {
	struct work_struct work;
	struct list_head timer;
	unsigned long expires;
	bool armed;
};
void ll_init_work(struct work_struct *work, work_func_t func);
#define INIT_WORK(item, func) ll_init_work(item, func)
#define INIT_DELAYED_WORK(item, func) \
	do { ll_init_work(&(item)->work, func); INIT_LIST_HEAD(&(item)->timer); (item)->armed = false; } while (0)
bool schedule_work(struct work_struct *work);
bool schedule_delayed_work(struct delayed_work *work, unsigned long delay);
bool flush_work(struct work_struct *work);
bool cancel_work_sync(struct work_struct *work);
bool cancel_delayed_work_sync(struct delayed_work *work);
bool disable_work(struct work_struct *work);
bool disable_work_sync(struct work_struct *work);
bool enable_work(struct work_struct *work);

#endif
