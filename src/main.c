/* SPDX-License-Identifier: MIT */
/* The worker: bring the device up, start the driver, then serve events until the supervisor stops it. */
#include "runtime.h"

u64 ll_device;
static ll_exchange *wire;
static u64 sequence, events;

static void enter(void)
{
#ifdef LL_HOST
	ll_host_enter();
#elif defined(__aarch64__)
	__asm__ volatile("svc #0x81" ::: "memory", "cc");
#else
	__asm__ volatile("int $0x81" ::: "memory", "cc");
#endif
}

static bool try_call(u16 operation, u64 handle, u32 offset, u64 value, ll_message *reply)
{
	const ll_message request = {
		.size = sizeof(request),
		.operation = operation,
		.generation = ll_generation,
		.sequence = ++sequence,
		.handle = handle,
		.offset = offset,
		.value = value,
	};

	if (ll_put(&wire->commands, &request) != 1)
		return false;
	enter();
	return ll_get(&wire->replies, reply) == 1 && reply->size == sizeof(*reply) && reply->operation == operation &&
	       reply->generation == ll_generation && reply->sequence == request.sequence && !reply->status;
}

u64 ll_call(u16 operation, u64 handle, u32 offset, u64 value, u64 *result_handle)
{
	ll_message reply;

	if (!try_call(operation, handle, offset, value, &reply))
		ll_panic("the supervisor refused an operation");
	if (result_handle)
		*result_handle = reply.handle;
	return reply.value;
}

void ll_panic(const char *reason)
{
	ll_message reply;

	ll_log("%s", reason);
#ifdef LL_HOST
	ll_host_end(reason);
#endif
	(void)try_call(LL_ABORT, ll_device, 0, 0, &reply);
	__builtin_trap();
}

void ll_refuse(const char *name)
{
	ll_log("not offered: %s", name);
	ll_panic("the driver reached an operation that the domain does not offer");
}

/* One event: true to go on, false to stop. */
static bool wait_event(void)
{
	ll_message event;

	/* Look again soon while a frame is out, in case its completion raises no interrupt. */
	ll_call(LL_ARM, ll_device, 0, ll_exec_next(ll_virtio_sending() ? 1 : 25), NULL);
	ll_call(LL_WAIT, ll_device, 0, 0, NULL);
	if (ll_get(&wire->events, &event) != 1 || event.size != sizeof(event) || event.generation != ll_generation ||
	    event.sequence != ++events || event.status || event.handle != ll_device)
		ll_panic("a malformed event");
	jiffies = event.value;
	switch (event.operation) {
	case LL_SHUTDOWN:
		return false;
	case LL_IRQ:
		ll_call(LL_IRQ_ACK, ll_device, 0, event.sequence, NULL);
		return true;
	case LL_TIMER:
	case LL_NET_WAKE:
		return true;
	default:
		ll_panic("an unknown event");
	}
}

static void settle(void)
{
	bool done;

	/*
	 * The device is not asked again here: more completions are for the next slice. The native
	 * side takes received frames between slices, and the supervisor bounds the calls in one.
	 */
	do
		done = ll_exec_run();
	while (ll_net_send() && done);
	if (ll_shared->tx.head != ll_shared->tx.tail)
		ll_panic("no memory or no room for a frame of the native side");
}

/* Returns after an orderly stop, with everything the driver owned given back. */
void ll_main(ll_exchange *exchange, ll_net *net, void *heap, size_t heap_size)
{
#ifdef LL_HOST
	const u32 target = exchange->header.target;
#elif defined(__aarch64__)
	const u32 target = LL_AARCH64;
#else
	const u32 target = LL_X86_64;
#endif
	wire = exchange;
	ll_shared = net;
	sequence = events = 0;
	ll_generation = exchange->header.generation;
	ll_device = exchange->header.device;
	if (!ll_net_compatible(&exchange->header, target))
		ll_panic("an incompatible supervisor");
	ll_heap_init(heap, heap_size);
	ll_exec_init();
	ll_virtio_init(exchange, net);
	ll_virtio_refill();
	if (ll_module_init() || !ll_netdev())
		ll_panic("the driver did not take the device");
	if (ll_net_open())
		ll_panic("the driver did not open the device");
	do {
		ll_virtio_config();
		ll_virtio_service();
		settle();
		ll_net_publish(ll_call(LL_NET_CONFIG, ll_device, 0, 0, NULL));
	} while (wait_event());
	ll_net_close();
	ll_module_exit();
	(void)ll_exec_run();
	ll_log("stopped with %zu bytes in use", ll_heap_used());
}

#ifndef LL_HOST
/* The supervisor enters here with a fresh stack. */
void ll_entry(void);
void ll_entry(void)
{
	ll_message reply;

	ll_main((ll_exchange *)LL_SHARED_BASE, (ll_net *)LL_NET_BASE, (void *)LL_HEAP_BASE, LL_HEAP_PAGES * LL_PAGE);
	(void)try_call(LL_STOP, ll_device, 0, 0, &reply);
	__builtin_trap();
}
#endif
