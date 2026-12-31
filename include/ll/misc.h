/* SPDX-License-Identifier: MIT */
/* Numbers, texts and small conveniences. */
#ifndef LL_MISC_H
#define LL_MISC_H

#include "mem.h"
#include "time.h"

/* Division of 64 bits. */
static inline u64 div_u64(u64 value, u32 by)
{
	return value / by;
}
static inline u64 div_u64_rem(u64 value, u32 by, u32 *rest)
{
	*rest = (u32)(value % by);
	return value / by;
}
#define div64_u64(value, by) ((u64)(value) / (u64)(by))
#define div64_u64_rem(value, by, rest) ({ *(rest) = (u64)(value) % (u64)(by); (u64)(value) / (u64)(by); })
#define div64_s64(value, by) ((s64)(value) / (s64)(by))
#define div_s64(value, by) ((s64)(value) / (s32)(by))
#define mult_frac(value, up, by) ((value) / (by) * (up) + (value) % (by) * (up) / (by))
#define mul_u32_u32(a, b) ((u64)(u32)(a) * (u32)(b))
#define DIV_ROUND_UP_ULL(value, by) DIV_ROUND_UP((u64)(value), by)
#define DIV_ROUND_DOWN_ULL(value, by) ((u64)(value) / (by))
#define DIV_ROUND_CLOSEST_ULL(value, by) (((u64)(value) + (by) / 2) / (by))
/* Halves go away from zero. */
#define DIV_ROUND_CLOSEST(value, by) \
	({ const __typeof__(value) up_ = (value); const __typeof__(by) by_ = (by); \
	   ((__typeof__(value))-1 > 0 || (__typeof__(by))-1 > 0 || (up_ > 0) == (by_ > 0)) ? \
		   (up_ + by_ / 2) / by_ : (up_ - by_ / 2) / by_; })
#define abs(value) ({ __auto_type value_ = (value); value_ < 0 ? -value_ : value_; })
#define abs_diff(a, b) ({ __auto_type a_ = (a); __auto_type b_ = (b); a_ > b_ ? a_ - b_ : b_ - a_; })
#define sign_extend32(value, bit) ((s32)((u32)(value) << (31 - (bit))) >> (31 - (bit)))
#define sign_extend64(value, bit) ((s64)((u64)(value) << (63 - (bit))) >> (63 - (bit)))
#define round_up(value, power) ((((value) - 1) | ((__typeof__(value))(power) - 1)) + 1)
#define round_down(value, power) ((value) & ~((__typeof__(value))(power) - 1))
#define IS_ALIGNED(value, power) (((value) & ((__typeof__(value))(power) - 1)) == 0)
#define PAGE_ALIGNED(address) IS_ALIGNED((unsigned long)(address), PAGE_SIZE)
#define ALIGN_DOWN(value, power) round_down(value, power)
#define PTR_ALIGN(pointer, power) ((__typeof__(pointer))ALIGN((unsigned long)(pointer), power))
#define is_power_of_2(value) ((value) && !((value) & ((value) - 1)))
#define min3(a, b, c) min(min(a, b), c)
#define max3(a, b, c) max(max(a, b), c)
#define clamp_val(value, low, high) clamp_t(__typeof__(value), value, low, high)
#define in_range(value, start, count) ((value) >= (start) && (value) - (start) < (count))
#define swap_ends(value) __builtin_bswap32(value)
#define swab16(value) __builtin_bswap16(value)
#define swab32(value) __builtin_bswap32(value)
#define KHZ2PICOS(khz) (1000000000ul / (khz))

/* The place of a bit. ffs and fls count from 1. */
#define ffs(value) __builtin_ffs((int)(value))
static inline int fls(unsigned int value)
{
	return value ? 32 - __builtin_clz(value) : 0;
}
static inline int fls64(u64 value)
{
	return value ? 64 - __builtin_clzll(value) : 0;
}
#define __ffs(value) ((unsigned long)__builtin_ctzl(value))
#define __fls(value) (63ul - (unsigned long)__builtin_clzl(value))
#define ilog2(value) (fls64(value) - 1)
#define order_base_2(value) ((value) > 1 ? ilog2((value) - 1) + 1 : 0)
#define roundup_pow_of_two(value) (1ul << order_base_2(value))
#define rounddown_pow_of_two(value) (1ul << ilog2(value))
static inline unsigned int hweight32(u32 value)
{
	unsigned int bits = 0;

	for (; value; value &= value - 1)
		++bits;
	return bits;
}
#define hweight64(value) hweight_long(value)
#define hweight8(value) hweight32((u8)(value))
#define hweight16(value) hweight32((u16)(value))
#define hweight_long(value) (hweight32((u32)(value)) + hweight32((u32)((u64)(value) >> 32)))
#define find_first_bit(bits, count) ll_next_bit(bits, count, 0)
#define find_next_bit(bits, count, from) ll_next_bit(bits, count, from)
static inline unsigned long find_next_zero_bit(const unsigned long *bits, unsigned long count, unsigned long from)
{
	while (from < count && test_bit((long)from, bits))
		++from;
	return from;
}
#define find_first_zero_bit(bits, count) find_next_zero_bit(bits, count, 0)
#define DECLARE_BITMAP(name, count) unsigned long name[BITS_TO_LONGS(count)]
#define bitmap_zero(bits, count) ((void)memset(bits, 0, BITS_TO_LONGS(count) * sizeof(long)))
static inline bool bitmap_empty(const unsigned long *bits, unsigned long count)
{
	return find_first_bit(bits, count) >= count;
}
static inline void bitmap_set(unsigned long *bits, unsigned int start, unsigned int count)
{
	while (count--)
		set_bit((long)start++, bits);
}
static inline void bitmap_clear(unsigned long *bits, unsigned int start, unsigned int count)
{
	while (count--)
		clear_bit((long)start++, bits);
}
#define SZ_1K 0x400
#define SZ_4K 0x1000
#define SZ_64K 0x10000
#define SZ_1M 0x100000
#define SZ_1G 0x40000000
#define SZ_4G 0x100000000ull
/* An index that a wrong guess of the CPU cannot carry past the end of its table. */
static inline unsigned long array_index_nospec(unsigned long index, unsigned long size)
{
	__asm__("" : "+r"(index));
	return index & (unsigned long)((long)(index - size) >> 63);
}

/* Sizes that would not fit become the largest one, which no allocation can have. */
#define check_mul_overflow(a, b, product) __builtin_mul_overflow(a, b, product)
#define check_sub_overflow(a, b, rest) __builtin_sub_overflow(a, b, rest)
#define array_size(a, b) ll_struct_bytes(0, a, b)
#define size_mul(a, b) ll_struct_bytes(0, a, b)
#define size_add(a, b) ll_struct_bytes(a, 1, b)
#define array3_size(a, b, c) array_size(array_size(a, b), c)
#define flex_array_size(pointer, member, count) array_size(count, sizeof((pointer)->member[0]))
#define struct_size_i(pointer, member, count) struct_size(pointer, member, count)
#define kvmalloc(size, flags) kmalloc(size, flags)
#define kvmalloc_array(count, size, flags) kmalloc_array(count, size, flags)
#define kvrealloc(memory, size, flags) krealloc(memory, size, flags)
#define kzalloc_obj(object, ...) \
	((__typeof__(object) *)kzalloc(sizeof(object), GFP_KERNEL __VA_OPT__(* 0 + (__VA_ARGS__))))
#define kmalloc_track_caller(size, flags) kmalloc(size, flags)
#define kmalloc_node_track_caller(size, flags, node) ((void)(node), kmalloc(size, flags))
#define kmalloc_node(size, flags, node) ((void)(node), kmalloc(size, flags))
#define kmalloc_size_roundup(size) (size)
#define ksize(memory) ll_alloc_size(memory)
void *krealloc(const void *memory, size_t size, gfp_t flags);
#define krealloc_array(memory, count, size, flags) krealloc(memory, ll_struct_bytes(0, size, count), flags)
char *kasprintf(gfp_t flags, const char *format, ...) __printf(2, 3);
char *kvasprintf(gfp_t flags, const char *format, va_list list);
#define kstrdup_const(text, flags) kstrdup(text, flags)
#define kfree_const(text) kfree(text)
char *kstrndup(const char *text, size_t most, gfp_t flags);

/* Records of one size. */
struct kmem_cache {
	size_t size, align;
	void (*construct)(void *record);
};
#define SLAB_HWCACHE_ALIGN 1u
#define SLAB_TYPESAFE_BY_RCU 2u
#define SLAB_RECLAIM_ACCOUNT 0u
struct kmem_cache *kmem_cache_create(const char *name, size_t size, size_t align, unsigned long flags,
				     void (*construct)(void *record));
void kmem_cache_destroy(struct kmem_cache *cache);
#define KMEM_CACHE(record, flags) kmem_cache_create(#record, sizeof(struct record), __alignof__(struct record), flags, NULL)
static inline void *kmem_cache_alloc(const struct kmem_cache *cache, gfp_t flags)
{
	return kmalloc(cache->size, flags);
}
static inline void *kmem_cache_zalloc(const struct kmem_cache *cache, gfp_t flags)
{
	return kzalloc(cache->size, flags);
}
static inline void kmem_cache_free(const struct kmem_cache *cache, void *record)
{
	(void)cache;
	kfree(record);
}

#define kbasename(path) ll_base_name(path)
const char *ll_base_name(const char *path);
char *strchr(const char *text, int byte);
char *strrchr(const char *text, int byte);
char *strnchr(const char *text, size_t size, int byte);
char *strstr(const char *text, const char *part);
int strncmp(const char *a, const char *b, size_t size);
int strcasecmp(const char *a, const char *b);
size_t strnlen(const char *text, size_t size);
char *strcpy(char *to, const char *from);
char *strncpy(char *to, const char *from, size_t size);
char *strcat(char *to, const char *more);
char *strim(char *text);
char *skip_spaces(const char *text);
char *strreplace(char *text, char old, char next);
bool strstarts(const char *text, const char *start);
size_t str_has_prefix(const char *text, const char *start);
char *strsep(char **text, const char *ends);
void *memchr_inv(const void *memory, int byte, size_t size);
#define mem_is_zero(memory, size) (!memchr_inv(memory, 0, size))
void *memchr(const void *memory, int byte, size_t size);
int scnprintf(char *to, size_t size, const char *format, ...) __printf(3, 4);
#define strscpy_pad(to, from, ...) \
	({ __auto_type to_ = (to); const size_t room_ = sizeof(to) __VA_OPT__(* 0 + (__VA_ARGS__)); \
	   const ssize_t length_ = ll_strscpy(to_, from, room_); \
	   (void)(length_ < 0 ? NULL : memset(to_ + length_, 0, room_ - (size_t)length_)); length_; })
#define strtomem_pad(to, from, byte) ll_strtomem_pad(to, sizeof(to), from, byte)
void ll_strtomem_pad(char *to, size_t size, const char *from, int byte);
#define strcspn(text, set) ll_span(text, set, false)
#define strspn(text, set) ll_span(text, set, true)
size_t ll_span(const char *text, const char *set, bool in);
long simple_strtol(const char *text, char **end, unsigned int base);
unsigned long simple_strtoul(const char *text, char **end, unsigned int base);
int kstrtoint(const char *text, unsigned int base, int *value);
int kstrtouint(const char *text, unsigned int base, unsigned int *value);
int kstrtoul(const char *text, unsigned int base, unsigned long *value);
int match_string(const char *const *texts, size_t count, const char *text);
#define isspace(byte) ((byte) == ' ' || ((byte) >= '\t' && (byte) <= '\r'))
#define isdigit(byte) ((byte) >= '0' && (byte) <= '9')
#define isprint(byte) ((byte) >= ' ' && (byte) <= '~')
#define isupper(byte) ((byte) >= 'A' && (byte) <= 'Z')
#define islower(byte) ((byte) >= 'a' && (byte) <= 'z')
#define tolower(byte) (isupper(byte) ? (byte) + 32 : (byte))
#define toupper(byte) (islower(byte) ? (byte) - 32 : (byte))
#define isgraph(byte) ((byte) > ' ' && (byte) <= '~')
#define isascii(byte) (((byte) & ~0x7f) == 0)
#define isalnum(byte) (isdigit(byte) || isupper(byte) || islower(byte))
#define str_yes_no(value) ((value) ? "yes" : "no")
#define str_on_off(value) ((value) ? "on" : "off")
#define str_enabled_disabled(value) ((value) ? "enabled" : "disabled")
#define str_enable_disable(value) ((value) ? "enable" : "disable")
#define str_true_false(value) ((value) ? "true" : "false")
#define str_plural(count) ((count) == 1 ? "" : "s")
void sort(void *records, size_t count, size_t size, int (*compare)(const void *a, const void *b),
	  void (*exchange)(void *a, void *b, int size));

#define ktime_sub(a, b) ((a) - (b))
#define ktime_add(a, b) ((a) + (b))
#define ktime_sub_ns(time, ns) ((time) - (s64)(ns))
#define ktime_add_ns(time, ns) ((time) + (s64)(ns))
#define ktime_add_us(time, us) ((time) + (s64)(us) * 1000)
#define ktime_to_us(time) ((s64)(time) / 1000)
#define ktime_to_ms(time) ((s64)(time) / 1000000)
#define ktime_ms_delta(later, earlier) ktime_to_ms(ktime_sub(later, earlier))
#define ktime_us_delta(later, earlier) ktime_to_us(ktime_sub(later, earlier))
#define ktime_set(seconds, ns) ((ktime_t)((s64)(seconds) * NSEC_PER_SEC + (s64)(ns)))
#define ktime_after(a, b) ((a) > (b))
#define ktime_before(a, b) ((a) < (b))
#define ktime_compare(a, b) ((a) < (b) ? -1 : (a) > (b))
#define ktime_to_timespec64(time) ns_to_timespec64(time)
#define ktime_get_ns() ll_clock()
#define ktime_get_boottime_ns() ll_clock()
#define ktime_get_raw_ns() ll_clock()
#define ktime_get_raw() ktime_get()
#define ktime_get_coarse() ktime_get()
#define get_jiffies_64() ((u64)jiffies)
#define jiffies_to_msecs(ticks) ((unsigned int)((ticks) * (1000 / HZ)))
#define jiffies_to_nsecs(ticks) ((u64)(ticks) * (NSEC_PER_SEC / HZ))
#define nsecs_to_jiffies64(ns) ((u64)(ns) / (NSEC_PER_SEC / HZ))
#define nsecs_to_jiffies(ns) ((unsigned long)nsecs_to_jiffies64(ns))
#define usecs_to_jiffies(us) DIV_ROUND_UP((unsigned long)(us), 1000000 / HZ)
#define time_before_eq(a, b) time_after_eq(b, a)

/* A timer in nanoseconds. It fires with the tick after its time. */
typedef enum hrtimer_restart {
	HRTIMER_NORESTART,
	HRTIMER_RESTART,
} hrtimer_restart_t;
enum hrtimer_mode {
	HRTIMER_MODE_ABS,
	HRTIMER_MODE_REL,
};
#define CLOCK_MONOTONIC 1
struct hrtimer {
	struct timer_list timer;
	struct {
		ktime_t expires;
	} node;
	enum hrtimer_restart (*function)(struct hrtimer *timer);
};
void hrtimer_setup(struct hrtimer *timer, enum hrtimer_restart (*function)(struct hrtimer *timer), int clock,
		   enum hrtimer_mode mode);
void hrtimer_start(struct hrtimer *timer, ktime_t time, enum hrtimer_mode mode);
int hrtimer_cancel(struct hrtimer *timer);
#define hrtimer_try_to_cancel(at) hrtimer_cancel(at)
#define hrtimer_is_queued(at) timer_pending(&(at)->timer)
#define hrtimer_active(at) hrtimer_is_queued(at)
/* How often the interval passed. The time is then the first one that is still to come. */
u64 hrtimer_forward(struct hrtimer *timer, ktime_t now, ktime_t interval);
#define hrtimer_forward_now(at, interval) hrtimer_forward(at, ktime_get(), interval)

/* Soon, and not in the middle of the caller. */
struct irq_work {
	struct timer_list timer;
	void (*func)(struct irq_work *work);
};
void init_irq_work(struct irq_work *work, void (*func)(struct irq_work *work));
bool irq_work_queue(struct irq_work *work);
static inline void irq_work_sync(struct irq_work *work)
{
	while (timer_pending(&work->timer))
		msleep(10);
}

/* A thread with a queue of its own: here an ordered queue. */
struct kthread_worker {
	struct workqueue_struct *queue;
	struct task_struct *task;
};
struct kthread_work {
	struct work_struct item;
	void (*func)(struct kthread_work *work);
};
struct kthread_worker *kthread_run_worker(unsigned int flags, const char *name, ...) __printf(2, 3);
void kthread_destroy_worker(struct kthread_worker *worker);
void kthread_init_work(struct kthread_work *work, void (*func)(struct kthread_work *work));
#define kthread_queue_work(worker, work) queue_work((worker)->queue, &(work)->item)
#define kthread_flush_work(work) ((void)flush_work(&(work)->item))
#define kthread_flush_worker(worker) flush_workqueue((worker)->queue)
#define kthread_cancel_work_sync(work) cancel_work_sync(&(work)->item)
#define sched_set_fifo(task) ((void)(task))

#define DUMP_PREFIX_NONE 0
#define DUMP_PREFIX_ADDRESS 1
#define DUMP_PREFIX_OFFSET 2
void print_hex_dump(const char *level, const char *prefix, int prefix_type, int row, int group, const void *memory,
		    size_t size, bool ascii);

/* So many messages in a time, and a line about the rest. */
struct ratelimit_state {
	int interval, burst, printed;
	unsigned long begin;
};
#define DEFINE_RATELIMIT_STATE(name, ticks, most) struct ratelimit_state name = { .interval = (ticks), .burst = (most) }
#define DEFAULT_RATELIMIT_INTERVAL (5 * HZ)
#define DEFAULT_RATELIMIT_BURST 10
bool __ratelimit(struct ratelimit_state *state);

typedef struct {
	u8 b[16];
} uuid_t;
#define uuid_copy(to, from) ((void)(*(to) = *(from)))
static inline void import_uuid(uuid_t *to, const u8 *from)
{
	memcpy(to, from, sizeof(*to));
}
static inline void export_uuid(u8 *to, const uuid_t *from)
{
	memcpy(to, from, sizeof(*from));
}

#endif
