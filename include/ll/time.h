/* SPDX-License-Identifier: MIT */
/*
 * Waiting and the time of day. Below two milliseconds a sleep keeps the CPU. During a longer
 * one interrupt handlers, timers, polls and other threads run.
 */
#ifndef LL_TIME_H
#define LL_TIME_H

#include "sync.h"

#define MSEC_PER_SEC 1000L
#define USEC_PER_MSEC 1000L
#define NSEC_PER_USEC 1000L
#define NSEC_PER_MSEC 1000000L
#define NSEC_PER_SEC 1000000000L

/* Nanoseconds since the machine started. */
u64 ll_clock(void);
void ll_delay(u64 nanoseconds);
void ll_sleep(u64 nanoseconds);

#define ndelay(ns) ll_delay(ns)
#define udelay(us) ll_delay((us) * 1000ull)
#define mdelay(ms) ll_delay((ms) * 1000000ull)
#define usleep_range(from, to) ((void)(to), ll_sleep((from) * 1000ull))
#define fsleep(us) ll_sleep((us) * 1000ull)
#define msleep(ms) ll_sleep((ms) * 1000000ull)
/* No signals here, so all of the time passes. */
#define msleep_interruptible(ms) (msleep(ms), 0ul)
#define ssleep(s) msleep((s) * 1000)

struct timespec64 {
	s64 tv_sec;
	long tv_nsec;
};
static inline struct timespec64 ns_to_timespec64(s64 ns)
{
	return (struct timespec64){ ns / NSEC_PER_SEC, (long)(ns % NSEC_PER_SEC) };
}
static inline s64 timespec64_to_ns(const struct timespec64 *time)
{
	return time->tv_sec * NSEC_PER_SEC + time->tv_nsec;
}
static inline struct timespec64 timespec64_add(struct timespec64 a, struct timespec64 b)
{
	const long ns = a.tv_nsec + b.tv_nsec;

	return (struct timespec64){ a.tv_sec + b.tv_sec + ns / NSEC_PER_SEC, ns % NSEC_PER_SEC };
}
#define ns_to_ktime(ns) ((ktime_t)(ns))
#define ktime_to_ns(time) ((s64)(time))
/* The domain does not know the date. */
#define ktime_get_real() ((ktime_t)ll_clock())
#define ktime_get() ((ktime_t)ll_clock())

/* A free-running counter of a device, turned into nanoseconds. */
struct cyclecounter {
	u64 (*read)(struct cyclecounter *counter);
	u64 mask;
	u32 mult, shift;
};
struct timecounter {
	struct cyclecounter *cc;
	u64 cycle_last, nsec, mask, frac;
};
#define CYCLECOUNTER_MASK(bits) (~0ull >> (64 - (bits)))
void timecounter_init(struct timecounter *time, struct cyclecounter *counter, u64 start);
u64 timecounter_read(struct timecounter *time);
u64 timecounter_cyc2time(const struct timecounter *time, u64 cycles);
static inline void timecounter_adjtime(struct timecounter *time, s64 change)
{
	time->nsec += (u64)change;
}

#endif
