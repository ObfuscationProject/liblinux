/* SPDX-License-Identifier: MIT */
/* What the parts of the runtime share. Drivers do not see this header. */
#ifndef LL_RUNTIME_H
#define LL_RUNTIME_H

#include <ll/net.h>
#include <ll/thread.h>
#include "liblinux/graphics.h"

/* memory.c: pages and small blocks out of one granted range */
void ll_heap_init(void *base, size_t size);
size_t ll_heap_used(void);

/* exec.c */
void ll_exec_init(void);
/*
 * Runs due timers, polls, work and threads. A driver that runs out of memory queues itself again at
 * once, so one turn is bounded. False when something is left for after the next wait.
 */
bool ll_exec_run(void);
/* The caller holds a lock that forbids sleeping, or is an interrupt handler, a timer or a poll. */
bool ll_exec_atomic(void);
/* Ends the domain in that case. */
void ll_exec_may_sleep(void);
/* Ticks until the next timer or leftover, at most limit. */
u32 ll_exec_next(u32 limit);

/* thread.c */
void ll_thread_init(void);
/* It starts at the next turn and is gone when the function returns. NULL without memory. */
struct task_struct *ll_thread_create(void (*function)(void *data), void *data, const char *name);
bool ll_thread_ready(void);
/* One thread until it sleeps. False when none may run. */
bool ll_thread_run(void);
/* Sleeps in the state that the caller has set, at most until so many ticks from the last event. */
void ll_thread_pause(unsigned long ticks);
/* Where the supervisor accepts a call from a thread: its own stack, below what is in use. NULL there. */
void *ll_thread_main_stack(void);

/* time.c, for a bus that has a clock */
void ll_time_init(void);

/* The bus behind the driver: virtio.c or pci.c */
void *ll_bus_heap(const ll_header *header, size_t *size);
bool ll_bus_compatible(const ll_header *header, u32 target);
/* Says hello and finds the device. The driver comes next. */
void ll_bus_init(void *heap, size_t size);
/* What the device did since the last wait: completions, interrupt handlers. */
void ll_bus_slice(void);
void ll_bus_interrupt(const ll_message *event);
/* Shortens the next wait when something should be looked at soon. */
u32 ll_bus_next(u32 limit);
/* The address in the low 48 bits and the carrier above, as the native side is told. */
u64 ll_bus_link(void);
/*
 * How a frame of the native side ends. Without bus mastering the supervisor sees each one
 * leave, so the driver may drop none. With it the driver's word counts.
 */
bool ll_bus_drops(void);
u64 ll_bus_sending(void);
bool ll_bus_sent(u64 before);
u64 ll_bus_completed(void);

/* The service: netdev.c for a network card, graphics.c for a graphics card. */
extern const u32 ll_service;
void ll_service_init(void *shared);
/* The driver is there. Ends the domain when it did not take the device. */
void ll_service_start(void);
void ll_service_stop(void);
/* Before the worker parks. */
void ll_service_park(void);
/* Hands work of the native side to the driver. True when there was any. */
bool ll_service_run(void);
/* Some is left for soon. */
bool ll_service_waiting(void);
/* False for an event that it does not know. */
bool ll_service_event(const ll_message *event);
/*
 * How many frames a poll may hand over now, at most its weight. Zero while the native side has
 * not taken the last ones, so that the rest waits in the card.
 */
int ll_service_budget(int weight);
/* The last line of text, for the supervisor's log when the domain ends. */
void ll_service_log(const char *line);

/* netdev.c */
extern ll_net *ll_shared;
extern u64 ll_generation;
/* Frames of the native side that the driver gave back. */
extern u64 ll_net_finished;
struct net_device *ll_netdev(void);

/* graphics.c and screen.c */
struct device;
/* A node below /dev appears or goes away. */
void ll_node_add(const char *name, u32 device);
void ll_node_remove(u32 device);
/* Zero serial: there is no picture now. */
void ll_screen_new(const ll_screen *screen);
/* Brings a part of the screen's memory to the screen. */
int ll_screen_show(u32 x, u32 y, u32 width, u32 height);

/*
 * main.c: one operation of the exchange. The first returns the status and leaves the answer in
 * the message, the second ends the domain on a refusal.
 */
u32 ll_request(ll_message *message);
u64 ll_call(u16 operation, u64 handle, u32 offset, u64 value, u64 *result_handle);
extern u64 ll_device;
/* Parks the worker for at most so many ticks and takes one event. */
void ll_wait(u32 ticks);
/* The worker made many calls since it was last parked. */
bool ll_busy(void);

/* The hosted tests replace the trap into the supervisor and the fixed addresses. */
#ifdef LL_HOST
void ll_host_enter(void);
void ll_host_log(const char *line);
void ll_host_end(const char *reason) __noreturn;
ll_net_buffer *ll_host_dma(u32 page);
const u64 *ll_host_runs(void);
#define LL_BUFFER(page) ll_host_dma(page)
#else
#define LL_BUFFER(page) ((ll_net_buffer *)(uintptr_t)(LL_NET_DMA + (page) * LL_PAGE))
#endif

#endif
