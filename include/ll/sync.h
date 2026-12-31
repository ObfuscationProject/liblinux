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
#include "list.h"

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
static inline int atomic_fetch_add(int change, atomic_t *value)
{
	return __atomic_fetch_add(&value->counter, change, __ATOMIC_SEQ_CST);
}
static inline int atomic_cmpxchg(atomic_t *value, int old, int next)
{
	__atomic_compare_exchange_n(&value->counter, &old, next, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	return old;
}
#define ATOMIC_INIT(value) { value }
#define atomic_read_acquire(value) __atomic_load_n(&(value)->counter, __ATOMIC_ACQUIRE)
#define atomic_set_release(value, next) __atomic_store_n(&(value)->counter, next, __ATOMIC_RELEASE)
#define atomic_add(change, value) ((void)atomic_add_return(change, value))
#define atomic_sub(change, value) ((void)atomic_add_return(-(change), value))
#define atomic_inc_return(value) atomic_add_return(1, value)
#define atomic_dec_return(value) atomic_add_return(-1, value)
#define atomic_fetch_inc(value) atomic_fetch_add(1, value)
#define atomic_inc(value) ((void)atomic_add_return(1, value))
#define atomic_dec(value) ((void)atomic_add_return(-1, value))
#define atomic_dec_and_test(value) (atomic_add_return(-1, value) == 0)
static inline bool atomic_inc_not_zero(atomic_t *value)
{
	int now = atomic_read(value);

	while (now) {
		const int seen = atomic_cmpxchg(value, now, now + 1);

		if (seen == now)
			return true;
		now = seen;
	}
	return false;
}

typedef struct {
	s64 counter;
} atomic64_t;
#define ATOMIC64_INIT(value) { value }
#define atomic64_read(value) READ_ONCE((value)->counter)
#define atomic64_set(value, next) WRITE_ONCE((value)->counter, next)
#define atomic64_add_return(change, value) __atomic_add_fetch(&(value)->counter, change, __ATOMIC_SEQ_CST)
#define atomic64_fetch_add(change, value) __atomic_fetch_add(&(value)->counter, change, __ATOMIC_SEQ_CST)
#define atomic64_add(change, value) ((void)atomic64_add_return(change, value))
#define atomic64_inc(value) ((void)atomic64_add_return(1, value))
#define atomic64_inc_return(value) atomic64_add_return(1, value)
typedef atomic64_t atomic_long_t;
#define atomic_long_read(value) ((long)atomic64_read(value))
#define atomic_long_set(value, next) atomic64_set(value, next)
#define atomic_long_inc(value) atomic64_inc(value)

#define refcount_read(count) atomic_read(&(count)->refs)
#define refcount_inc_not_zero(count) atomic_inc_not_zero(&(count)->refs)
#define REFCOUNT_INIT(value) { { value } }
static inline void refcount_set(refcount_t *count, int value)
{
	atomic_set(&count->refs, value);
}
static inline void refcount_inc(refcount_t *count)
{
	BUG_ON(atomic_add_return(1, &count->refs) < 2);
}
/* Not the last one. That stays, and the answer is false. */
static inline bool refcount_dec_not_one(refcount_t *count)
{
	const int now = atomic_read(&count->refs);

	BUG_ON(now < 1);
	return now > 1 && (atomic_set(&count->refs, now - 1), true);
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

#define clear_bit_unlock(bit, bits) \
	((void)__atomic_and_fetch(&(bits)[(bit) / 64], ~(1ul << ((bit) % 64)), __ATOMIC_RELEASE))
static inline bool test_and_set_bit(long bit, volatile unsigned long *bits)
{
	return (__atomic_fetch_or(&bits[bit / 64], 1ul << (bit % 64), __ATOMIC_SEQ_CST) >> (bit % 64)) & 1;
}
static inline bool test_and_clear_bit(long bit, volatile unsigned long *bits)
{
	return (__atomic_fetch_and(&bits[bit / 64], ~(1ul << (bit % 64)), __ATOMIC_SEQ_CST) >> (bit % 64)) & 1;
}
static inline unsigned long ll_next_bit(const unsigned long *bits, unsigned long count, unsigned long from)
{
	while (from < count && !test_bit((long)from, bits))
		++from;
	return from;
}
#define test_and_set_bit_lock test_and_set_bit
#define for_each_set_bit_from(bit, bits, count) \
	for ((bit) = ll_next_bit(bits, count, bit); (bit) < (count); (bit) = ll_next_bit(bits, count, (bit) + 1))
#define for_each_set_bit(bit, bits, count) \
	for ((bit) = ll_next_bit(bits, count, 0); (bit) < (count); (bit) = ll_next_bit(bits, count, (bit) + 1))
#define __set_bit(bit, bits) set_bit(bit, bits)
#define __clear_bit(bit, bits) clear_bit(bit, bits)
#define BITS_PER_LONG 64
#define BITS_TO_LONGS(count) DIV_ROUND_UP(count, BITS_PER_LONG)

typedef struct raw_spinlock {
	bool taken;
} spinlock_t;
typedef spinlock_t raw_spinlock_t;
struct task_struct;
struct mutex {
	struct task_struct *owner;
	struct list_head waiters;
};

bool ll_exec_atomic(void);
#define in_atomic() ll_exec_atomic()
#define in_interrupt() false
#define in_task() true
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

/* Readers come and go without a sleep, so they are never there when a writer comes. */
typedef struct {
	spinlock_t lock;
} rwlock_t;
#define rwlock_init(at) spin_lock_init(&(at)->lock)
#define read_lock(at) spin_lock(&(at)->lock)
#define read_unlock(at) spin_unlock(&(at)->lock)
#define write_lock(at) spin_lock(&(at)->lock)
#define write_unlock(at) spin_unlock(&(at)->lock)
#define read_lock_irqsave(at, flags) spin_lock_irqsave(&(at)->lock, flags)
#define read_unlock_irqrestore(at, flags) spin_unlock_irqrestore(&(at)->lock, flags)
#define write_lock_irqsave(at, flags) spin_lock_irqsave(&(at)->lock, flags)
#define write_unlock_irqrestore(at, flags) spin_unlock_irqrestore(&(at)->lock, flags)

/* Who holds what is not recorded, so these say nothing about it. The locks check themselves. */
struct lockdep_map {
};
struct lock_class_key {
};
#define STATIC_LOCKDEP_MAP_INIT(name, key) { }
#define lock_acquire_shared_recursive(...) do { } while (0)
#define lock_release(...) do { } while (0)
#define RCU_LOCKDEP_WARN(condition, text) do { } while (0)
#define lockdep_assert(condition) do { } while (0)
#define lockdep_assert_once(condition) do { } while (0)
#define lockdep_assert_held(lock) do { } while (0)
#define lockdep_assert_held_once(lock) do { } while (0)
#define lockdep_assert_none_held_once() do { } while (0)
#define lockdep_is_held(lock) true
#define might_lock(lock) do { } while (0)
#define might_fault() barrier()
#define might_alloc(flags) ((void)(flags))
#define assert_spin_locked(lock) BUG_ON(!(lock)->taken)

#define cpu_relax() barrier()
/* A driver may call this in a loop that waits for its device. The supervisor sees the call. */
void cond_resched(void);

/* Handlers run only from the worker's loop, so masking them changes nothing. */
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; spin_lock(lock); } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); spin_unlock(lock); } while (0)
#define spin_lock_irq(lock) spin_lock(lock)
#define spin_unlock_irq(lock) spin_unlock(lock)
/* True with the lock held when the count reached zero. */
static inline bool atomic_dec_and_mutex_lock(atomic_t *count, struct mutex *lock)
{
	mutex_lock(lock);
	if (atomic_dec_and_test(count))
		return true;
	mutex_unlock(lock);
	return false;
}
#define DEFINE_MUTEX(name) struct mutex name = { NULL, LIST_HEAD_INIT((name).waiters) }
#define raw_spin_lock_init(lock) spin_lock_init(lock)
#define raw_spin_lock_irqsave(lock, flags) spin_lock_irqsave(lock, flags)
#define raw_spin_unlock_irqrestore(lock, flags) spin_unlock_irqrestore(lock, flags)
#define raw_spin_trylock_irqsave(lock, flags) \
	({ const bool free_ = !(lock)->taken; if (free_) raw_spin_lock_irqsave(lock, flags); free_; })
#define local_irq_disable() barrier()
#define local_irq_enable() barrier()
#define DEFINE_SPINLOCK(name) spinlock_t name = { false }
#define might_sleep() barrier()

/* Order of accesses to memory that a device shares. */
#if defined(__aarch64__)
#define mb() ({ __asm__ volatile("dsb sy" ::: "memory"); })
#define rmb() ({ __asm__ volatile("dsb ld" ::: "memory"); })
#define wmb() ({ __asm__ volatile("dsb st" ::: "memory"); })
#define dma_rmb() ({ __asm__ volatile("dmb oshld" ::: "memory"); })
#define dma_wmb() ({ __asm__ volatile("dmb oshst" ::: "memory"); })
#define smp_mb() ({ __asm__ volatile("dmb ish" ::: "memory"); })
#else
#define mb() ({ __asm__ volatile("mfence" ::: "memory"); })
#define rmb() ({ __asm__ volatile("lfence" ::: "memory"); })
#define wmb() ({ __asm__ volatile("sfence" ::: "memory"); })
#define dma_rmb() barrier()
#define dma_wmb() barrier()
#define smp_mb() ({ __asm__ volatile("lock; addl $0,-4(%%rsp)" ::: "memory", "cc"); })
#endif
#define smp_rmb() dma_rmb()
#define smp_wmb() dma_wmb()
#define smp_load_acquire(pointer) __atomic_load_n(pointer, __ATOMIC_ACQUIRE)
#define smp_store_release(pointer, value) __atomic_store_n(pointer, value, __ATOMIC_RELEASE)
#define smp_store_mb(place, value) __atomic_store_n(&(place), value, __ATOMIC_SEQ_CST)
#define smp_mb__before_atomic() smp_mb()
#define smp_mb__after_atomic() smp_mb()
#define cmpxchg(pointer, old, next) \
	({ __typeof__(*(pointer)) seen_ = (old); \
	   __atomic_compare_exchange_n(pointer, &seen_, next, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); seen_; })
#define xchg(pointer, next) __atomic_exchange_n(pointer, next, __ATOMIC_SEQ_CST)
#define prefetchw(address) __builtin_prefetch(address, 1)
#define prefetch(address) __builtin_prefetch(address)

/* No reader can be suspended while an update runs, so a grace period is always over. */
#define rcu_read_lock() barrier()
#define rcu_read_unlock() barrier()
#define rcu_dereference(pointer) READ_ONCE(pointer)
#define rcu_access_pointer(pointer) READ_ONCE(pointer)
#define rcu_dereference_protected(pointer, condition) (pointer)
#define rcu_assign_pointer(pointer, value) __atomic_store_n(&(pointer), value, __ATOMIC_RELEASE)
#define RCU_INIT_POINTER(pointer, value) WRITE_ONCE(pointer, value)
#define rcu_dereference_check(pointer, condition) READ_ONCE(pointer)
#define rcu_dereference_raw(pointer) READ_ONCE(pointer)
#define rcu_pointer_handoff(pointer) (pointer)
#define rcu_read_lock_held() true
#define RCU_INITIALIZER(value) (value)
#define unrcu_pointer(pointer) (pointer)
#define rcu_replace_pointer(pointer, value, condition) \
	({ __auto_type before_ = (pointer); (void)(condition); rcu_assign_pointer(pointer, value); before_; })
#define synchronize_rcu() barrier()
/*
 * The caller itself may be a reader and go on with what it gives away. The function therefore
 * runs from the loop, between two threads.
 */
struct rcu_head {
	struct rcu_head *next;
	void (*func)(struct rcu_head *head);
	void *memory;
};
void call_rcu(struct rcu_head *head, void (*func)(struct rcu_head *head));
void ll_kfree_rcu(struct rcu_head *head, void *memory);
#define kfree_rcu(pointer, field) ({ __auto_type gone_ = (pointer); if (gone_) ll_kfree_rcu(&gone_->field, gone_); })
void rcu_barrier(void);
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
#define time_is_before_jiffies(t) time_after(jiffies, t)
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
/* A queue whose items run in their order, one at a time. NULL stands for the common one. */
struct workqueue_struct {
	const char *name;
	bool ordered, busy;
	unsigned int waiting;
};
typedef void (*work_func_t)(struct work_struct *work);
struct work_struct {
	struct list_head entry;
	work_func_t func;
	struct workqueue_struct *queue;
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
#define INIT_WORK_ONSTACK(item, func) INIT_WORK(item, func)
#define destroy_work_on_stack(item) ((void)(item))
/* The item that the caller's thread works on, or NULL. */
struct work_struct *current_work(void);
#define INIT_DELAYED_WORK(item, func) \
	do { ll_init_work(&(item)->work, func); INIT_LIST_HEAD(&(item)->timer); (item)->armed = false; } while (0)
#define WQ_UNBOUND 1u
#define WQ_MEM_RECLAIM 2u
#define WQ_HIGHPRI 4u
extern struct workqueue_struct ll_system_queue;
#define system_wq (&ll_system_queue)
#define system_unbound_wq system_wq
#define system_highpri_wq system_wq
#define system_percpu_wq system_wq
#define system_dfl_wq system_wq
#define system_long_wq system_wq
struct workqueue_struct *ll_alloc_queue(const char *name, bool ordered);
#define alloc_ordered_workqueue(name, flags, ...) ((void)(flags), ll_alloc_queue(name, true))
#define alloc_workqueue(name, flags, most, ...) ((void)(flags), ll_alloc_queue(name, (most) == 1))
void flush_workqueue(struct workqueue_struct *queue);
void destroy_workqueue(struct workqueue_struct *queue);
bool queue_work(struct workqueue_struct *queue, struct work_struct *work);
bool queue_delayed_work(struct workqueue_struct *queue, struct delayed_work *work, unsigned long delay);
/* Starts the time over. True when it was already running. */
bool mod_delayed_work(struct workqueue_struct *queue, struct delayed_work *work, unsigned long delay);
bool flush_delayed_work(struct delayed_work *work);
#define schedule_work(work) queue_work(system_wq, work)
#define schedule_delayed_work(work, delay) queue_delayed_work(system_wq, work, delay)
#define to_delayed_work(item) container_of(item, struct delayed_work, work)
#define work_pending(item) ((item)->pending)
#define delayed_work_pending(item) ((item)->armed || (item)->work.pending)
bool flush_work(struct work_struct *work);
bool cancel_work_sync(struct work_struct *work);
bool cancel_delayed_work_sync(struct delayed_work *work);
bool disable_work(struct work_struct *work);
bool disable_work_sync(struct work_struct *work);
bool enable_work(struct work_struct *work);

#endif
