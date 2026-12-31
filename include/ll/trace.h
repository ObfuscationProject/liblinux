/* SPDX-License-Identifier: MIT */
/* Trace points: checked by the compiler, never recorded. */
#ifndef LL_TRACE_H
#define LL_TRACE_H

#include "base.h"

#define TP_PROTO(...) __VA_ARGS__
#define TP_ARGS(...) __VA_ARGS__
#define TRACE_EVENT(name, prototype, ...) \
	static inline void trace_##name(prototype) { } \
	static inline bool trace_##name##_enabled(void) { return false; } \
	struct ll_trace_##name
#define DECLARE_EVENT_CLASS(name, ...) struct ll_events_##name
#define DEFINE_EVENT(events, name, prototype, ...) TRACE_EVENT(name, TP_PROTO(prototype))

#endif
