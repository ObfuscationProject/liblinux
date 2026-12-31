/* SPDX-License-Identifier: MIT */
/* What the parts of the runtime share. Drivers do not see this header. */
#ifndef LL_RUNTIME_H
#define LL_RUNTIME_H

#include <ll/net.h>
#include <ll/virtio.h>
#include "liblinux/split_net.h"

/* memory.c: pages and small blocks out of one granted range */
void ll_heap_init(void *base, size_t size);
size_t ll_heap_used(void);

/* exec.c */
void ll_exec_init(void);
/*
 * Runs due timers, work and polls. A driver that runs out of memory queues itself again at
 * once, so one turn is bounded. False when something is left for after the next wait.
 */
bool ll_exec_run(void);
/* Ticks until the next timer or leftover, at most limit. */
u32 ll_exec_next(u32 limit);

/* virtio.c */
void ll_virtio_init(ll_exchange *wire, ll_net *net);
/* Takes completions from the device. True when there were any. */
bool ll_virtio_service(void);
/* Posts every free receive page, as the supervisor requires before a wait. */
void ll_virtio_refill(void);
unsigned int ll_virtio_sending(void);
void ll_virtio_config(void);
void ll_virtio_remove(void);

/* netdev.c */
extern ll_net *ll_shared;
extern u64 ll_generation;
struct net_device *ll_netdev(void);
int ll_net_open(void);
void ll_net_close(void);
/* Hands frames of the native side to the driver. True when there were any. */
bool ll_net_send(void);
void ll_net_publish(u64 config);

/* main.c: one operation of the exchange. A refusal ends the domain. */
u64 ll_call(u16 operation, u64 handle, u32 offset, u64 value, u64 *result_handle);
extern u64 ll_device;

/* The hosted tests replace the trap into the supervisor and the fixed addresses. */
#ifdef LL_HOST
void ll_host_enter(void);
void ll_host_log(const char *line);
void ll_host_end(const char *reason) __noreturn;
ll_net_buffer *ll_host_dma(u32 page);
#define LL_BUFFER(page) ll_host_dma(page)
#else
#define LL_BUFFER(page) ((ll_net_buffer *)(uintptr_t)(LL_NET_DMA + (page) * LL_PAGE))
#endif

#endif
