/* SPDX-License-Identifier: MIT */
/* Delays, sleeps and counters of a device. */
#include "runtime.h"
#include <ll/ptp.h>

/* The CPU's own counter saves a call into the kernel for a delay of microseconds. */
static u64 counter(void)
{
	u64 value;

#if defined(__aarch64__)
	__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(value));
#else
	u32 low, high;

	__asm__ volatile("lfence; rdtsc" : "=a"(low), "=d"(high));
	value = (u64)high << 32 | low;
#endif
	return value;
}

/* How often the counter ticks in a second, or zero, and the nanoseconds spent waiting since the last call. */
static u64 frequency, spun;

void ll_time_init(void)
{
	ll_message message = { .operation = LL_CLOCK, .handle = ll_device };

	frequency = ll_request(&message) ? 0 : message.auxiliary;
	spun = 0;
}

u64 ll_clock(void)
{
	return ll_call(LL_CLOCK, ll_device, 0, 0, NULL);
}

void ll_delay(u64 nanoseconds)
{
	if (!frequency) {
		const u64 start = ll_clock();

		while (ll_clock() - start < nanoseconds)
			;
		return;
	}
	while (nanoseconds) {
		const u64 part = min(nanoseconds, NSEC_PER_MSEC - spun), from = counter();

		while (counter() - from < part * frequency / NSEC_PER_SEC)
			cpu_relax();
		nanoseconds -= part;
		spun += part;
		/* A call at least every millisecond tells the supervisor that the domain is alive. */
		if (spun >= NSEC_PER_MSEC) {
			spun = 0;
			(void)ll_clock();
		}
	}
}

void ll_sleep(u64 nanoseconds)
{
	u64 now, end;

	ll_exec_may_sleep();
	/* A driver that waits in many small steps parks before the supervisor calls that a loop. */
	if (nanoseconds < 2 * NSEC_PER_MSEC && !ll_busy()) {
		ll_delay(nanoseconds);
		return;
	}
	end = ll_clock() + nanoseconds;
	while ((now = ll_clock()) < end) {
		ll_wait(ll_exec_next(min_t(u32, 25, DIV_ROUND_UP(end - now, LL_TICK_NS))));
		ll_bus_slice();
		(void)ll_exec_soft();
	}
}

void timecounter_init(struct timecounter *time, struct cyclecounter *cycles, u64 start)
{
	*time = (struct timecounter){ .cc = cycles, .cycle_last = cycles->read(cycles), .nsec = start,
				      .mask = BIT_ULL(cycles->shift) - 1 };
}

u64 timecounter_read(struct timecounter *time)
{
	const u64 now = time->cc->read(time->cc);
	const u64 scaled = ((now - time->cycle_last) & time->cc->mask) * time->cc->mult + time->frac;

	time->cycle_last = now;
	time->frac = scaled & time->mask;
	time->nsec += scaled >> time->cc->shift;
	return time->nsec;
}

/* A time close to the last reading, before or after it. */
u64 timecounter_cyc2time(const struct timecounter *time, u64 cycles)
{
	const u64 after = (cycles - time->cycle_last) & time->cc->mask;
	const u64 before = (time->cycle_last - cycles) & time->cc->mask;

	if (after > time->cc->mask / 2)
		return time->nsec - ((before * time->cc->mult - time->frac) >> time->cc->shift);
	return time->nsec + ((after * time->cc->mult + time->frac) >> time->cc->shift);
}

/* The rate of a clock that runs faster or slower by parts / 65536 millionths. */
u64 adjust_by_scaled_ppm(u64 base, long parts)
{
	const u64 whole = 1000000ull << 16, size = (u64)(parts < 0 ? -parts : parts);
	u64 change;

	if (__builtin_mul_overflow(base, size, &change))
		change = base / whole * size;
	else
		change /= whole;
	return parts < 0 ? base - change : base + change;
}
