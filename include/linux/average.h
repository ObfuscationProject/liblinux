/* SPDX-License-Identifier: MIT */
/* Exponentially weighted averages: precision fraction bits, weight a power of two. */
#ifndef LL_LINUX_AVERAGE_H
#define LL_LINUX_AVERAGE_H
#include <ll/base.h>

#define DECLARE_EWMA(name, precision, weight) \
	struct ewma_##name { unsigned long internal; }; \
	static_assert((weight) > 0 && ((weight) & ((weight) - 1)) == 0); \
	static inline void ewma_##name##_init(struct ewma_##name *average) { average->internal = 0; } \
	static inline unsigned long ewma_##name##_read(const struct ewma_##name *average) \
	{ return average->internal >> (precision); } \
	static inline void ewma_##name##_add(struct ewma_##name *average, unsigned long value) \
	{ \
		const unsigned long old_ = READ_ONCE(average->internal), new_ = value << (precision); \
		WRITE_ONCE(average->internal, old_ ? (old_ * ((weight) - 1) + new_) / (weight) : new_); \
	}
#endif
