/* SPDX-License-Identifier: MIT */
/* The worker: bring the device up, start the driver, then serve events until the supervisor stops it. */
#include "runtime.h"

u64 ll_device;
static ll_exchange *wire;
static u64 sequence, events, parked;
static bool stopping, attached;

/* The supervisor accepts a call only from the stack that it gave, so a thread borrows it. */
static void enter(void)
{
#ifdef LL_HOST
	ll_host_enter();
#else
	void *const stack = ll_thread_main_stack();

#if defined(__aarch64__)
	if (stack)
		__asm__ volatile("mov x19, sp; mov sp, %0; svc #0x81; mov sp, x19" :: "r"(stack) : "x19", "memory", "cc");
	else
		__asm__ volatile("svc #0x81" ::: "memory", "cc");
#else
	if (stack)
		__asm__ volatile("mov %%rsp, %%rbx; mov %0, %%rsp; int $0x81; mov %%rbx, %%rsp" ::
				 "r"(stack) : "rbx", "memory", "cc");
	else
		__asm__ volatile("int $0x81" ::: "memory", "cc");
#endif
#endif
}

/* False when the supervisor did not answer this very request. */
static bool transact(ll_message *message)
{
	const u16 operation = message->operation;

	message->size = sizeof(*message);
	message->generation = ll_generation;
	message->sequence = ++sequence;
	if (ll_put(&wire->commands, message) != 1)
		return false;
	enter();
	return ll_get(&wire->replies, message) == 1 && message->size == sizeof(*message) &&
	       message->operation == operation && message->generation == ll_generation && message->sequence == sequence;
}

bool ll_busy(void)
{
	return sequence - parked > 256;
}

u32 ll_request(ll_message *message)
{
	if (!transact(message))
		ll_panic("a malformed answer");
	return message->status;
}

u64 ll_call(u16 operation, u64 handle, u32 offset, u64 value, u64 *result_handle)
{
	ll_message message = { .operation = operation, .handle = handle, .offset = offset, .value = value };

	if (ll_request(&message))
		ll_panic("the supervisor refused an operation");
	if (result_handle)
		*result_handle = message.handle;
	return message.value;
}

void ll_panic(const char *reason)
{
	ll_message message = { .operation = LL_ABORT, .handle = ll_device };

	ll_log("%s", reason);
#ifdef LL_HOST
	ll_host_end(reason);
#endif
	(void)transact(&message);
	__builtin_trap();
}

void ll_refuse(const char *name)
{
	ll_log("not offered: %s", name);
	ll_panic("the driver reached an operation that the domain does not offer");
}

void ll_wait(u32 ticks)
{
	ll_message event;

	if (attached) {
		ll_net_take();
		ll_net_publish(ll_bus_link());
	}
	ll_call(LL_ARM, ll_device, 0, ticks, NULL);
	ll_call(LL_WAIT, ll_device, 0, ll_bus_completed(), NULL);
	parked = sequence;
	if (ll_get(&wire->events, &event) != 1 || event.size != sizeof(event) || event.generation != ll_generation ||
	    event.sequence != ++events || event.status || event.handle != ll_device)
		ll_panic("a malformed event");
	jiffies = event.value;
	switch (event.operation) {
	case LL_SHUTDOWN:
		stopping = true;
		break;
	case LL_IRQ:
		ll_bus_interrupt(&event);
		break;
	case LL_TIMER:
	case LL_NET_WAKE:
		break;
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
	sequence = events = parked = 0;
	stopping = attached = false;
	ll_generation = exchange->header.generation;
	ll_device = exchange->header.device;
	if (!ll_bus_compatible(&exchange->header, target))
		ll_panic("an incompatible supervisor");
	ll_heap_init(heap, heap_size);
	ll_exec_init();
	ll_net_init();
	ll_bus_init(heap, heap_size);
	if (ll_module_init() || !ll_netdev())
		ll_panic("the driver did not take the device");
	if (ll_net_open())
		ll_panic("the driver did not open the device");
	attached = true;
	while (!stopping) {
		ll_bus_slice();
		settle();
		ll_wait(ll_bus_next(ll_exec_next(ll_net_waiting() ? 1 : 25)));
	}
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
	ll_message message = { .operation = LL_STOP };
	ll_exchange *const exchange = (ll_exchange *)LL_SHARED_BASE;
	size_t size;
	void *const heap = ll_bus_heap(&exchange->header, &size);

	ll_main(exchange, (ll_net *)LL_NET_BASE, heap, size);
	message.handle = ll_device;
	(void)transact(&message);
	__builtin_trap();
}
#endif
