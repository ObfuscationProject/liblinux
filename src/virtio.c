/* SPDX-License-Identifier: MIT */
/*
 * The driver's queues on top of the exchange. The supervisor owns the device and its rings,
 * and lends eight pages per direction. All eight receive pages are always posted, so a frame
 * that finds no buffer of the driver is dropped and counted. A transmit buffer is copied into
 * a page when the driver adds it.
 */
#include "runtime.h"
#include <ll/virtio.h>
#include <linux/virtio_net.h>

#define RX 0
#define TX 1
#define HEADER 12u
#define SEGMENTS 4u

/* The driver keeps a queue stopped until a frame with all its fragments fits, hence TX_SIZE. */
#define RX_SIZE 16u
#define TX_SIZE 64u

struct slot {
	void *cookie, *context;
	unsigned int count, length;
	struct {
		void *data;
		unsigned int size;
	} part[SEGMENTS];
};

struct queue {
	struct virtqueue vq;
	unsigned int size;
	/* Counters that only grow: added by the driver, completed, collected by the driver. */
	unsigned int added, filled, taken;
	struct slot *slots;
	bool callbacks, broken;
	/* The pages: their lease, device address and those the device has. */
	u64 lease, address;
	u16 next;
	u32 posted, unsent;
	/* Per transmit page the driver's cookie and its descriptors. */
	void *cookie[LL_NET_COUNT];
	unsigned int parts[LL_NET_COUNT];
};

static struct queue queues[2];
static u64 config;
static struct virtio_device device;
static struct virtio_driver *driver;

static void config_get(struct virtio_device *vdev, unsigned int offset, void *to, unsigned int size)
{
	/* The address and the link state are all that the negotiated features define. */
	u8 fields[8];

	(void)vdev;
	for (unsigned int i = 0; i < sizeof(fields); ++i)
		fields[i] = i < 7 ? (u8)(config >> (8 * i)) : 0;
	fields[6] &= 1;
	BUG_ON(offset > sizeof(fields) || size > sizeof(fields) - offset);
	memcpy(to, fields + offset, size);
}

static void delete_queues(struct virtio_device *vdev)
{
	(void)vdev;
	for (unsigned int i = 0; i < 2; ++i) {
		kfree(queues[i].slots);
		queues[i].slots = NULL;
	}
}

static const struct virtio_config_ops config_ops = {
	.get = config_get,
	.del_vqs = delete_queues,
};

void *ll_bus_heap(const ll_header *header, size_t *size)
{
	(void)header;
	*size = LL_HEAP_PAGES * LL_PAGE;
	return (void *)LL_HEAP_BASE;
}

bool ll_bus_compatible(const ll_header *header, u32 target)
{
	return ll_net_compatible(header, target);
}

static void refill(void);

/* The device is live from here on. It has nothing to send until the driver opens. */
void ll_bus_init(void *heap, size_t size)
{
	(void)heap, (void)size;
	memset(queues, 0, sizeof(queues));
	ll_call(LL_HELLO, ll_device, 0, 0, NULL);
	if ((ll_call(LL_NET_FEATURES_READ, ll_device, 0, 0, NULL) & LL_NET_FEATURES) != LL_NET_FEATURES)
		ll_panic("the device lacks a required feature");
	ll_call(LL_NET_NEGOTIATE, ll_device, 0, LL_NET_FEATURES, NULL);
	for (u32 i = 0; i < 2; ++i) {
		queues[i].address = ll_call(LL_DMA, ll_device, i, LL_NET_COUNT, &queues[i].lease);
		ll_call(LL_BIND_QUEUE, queues[i].lease, i, 0, NULL);
	}
	ll_call(LL_NET_READY, ll_device, 0, 0, NULL);
	config = ll_call(LL_NET_CONFIG, ll_device, 0, 0, NULL);
	device = (struct virtio_device){
		.dev = { .name = "virtio0" },
		.id = { .device = 1, .vendor = 0x1af4 },
		.config = &config_ops,
		.features = LL_NET_FEATURES,
		.config_enabled = true,
	};
	refill();
}

static void look_at_config(void)
{
	const u64 now = ll_call(LL_NET_CONFIG, ll_device, 0, 0, NULL);

	if ((now ^ config) & ~(0x1ffull << 48))
		ll_panic("the hardware address changed");
	if (now != config) {
		config = now;
		virtio_config_changed(&device);
	}
}

void virtio_config_changed(struct virtio_device *vdev)
{
	if (!vdev->config_enabled) {
		vdev->config_pending = true;
		return;
	}
	if (driver && driver->config_changed)
		driver->config_changed(vdev);
}

void virtio_config_driver_enable(struct virtio_device *vdev)
{
	vdev->config_enabled = true;
	if (vdev->config_pending) {
		vdev->config_pending = false;
		virtio_config_changed(vdev);
	}
}

void virtio_config_driver_disable(struct virtio_device *vdev)
{
	vdev->config_enabled = false;
}

int register_virtio_driver(struct virtio_driver *next)
{
	const struct virtio_device_id *id = next->id_table;
	u64 known = BIT_ULL(32);
	int result;

	if (driver)
		return -EBUSY;
	for (; id->device; ++id)
		if (id->device == device.id.device && (id->vendor == VIRTIO_DEV_ANY_ID || id->vendor == device.id.vendor))
			break;
	if (!id->device)
		return 0;
	for (unsigned int i = 0; i < next->feature_table_size; ++i)
		if (next->feature_table[i] < 64)
			known |= BIT_ULL(next->feature_table[i]);
	/* The device already works with these, so the driver must know every one of them. */
	if (device.features & ~known)
		return -EOPNOTSUPP;
	device.dev.driver = &next->driver;
	driver = next;
	result = next->validate ? next->validate(&device) : 0;
	if (!result)
		result = next->probe(&device);
	if (result) {
		ll_release_managed(&device.dev);
		driver = NULL;
	}
	return result;
}

void unregister_virtio_driver(struct virtio_driver *old)
{
	if (driver != old)
		return;
	if (old->remove)
		old->remove(&device);
	ll_release_managed(&device.dev);
	driver = NULL;
}

void virtio_device_ready(struct virtio_device *vdev)
{
	(void)vdev;
}

/* Only the supervisor resets the hardware. The driver's queues stop here and give no more buffers. */
void virtio_reset_device(struct virtio_device *vdev)
{
	(void)vdev;
	for (unsigned int i = 0; i < 2; ++i)
		queues[i].broken = true;
}

static struct queue *of(const struct virtqueue *vq)
{
	return container_of(vq, struct queue, vq);
}

static void count_free(struct queue *queue)
{
	unsigned int used = queue->added - queue->taken;

	if (queue == &queues[TX]) {
		used = 0;
		for (unsigned int i = 0; i < LL_NET_COUNT; ++i)
			used += queue->parts[i];
		for (unsigned int i = queue->taken; i != queue->filled; ++i)
			used += queue->slots[i % queue->size].count;
	}
	queue->vq.num_free = queue->size - used;
}

int virtio_find_vqs(struct virtio_device *vdev, unsigned int count, struct virtqueue *out[],
		    struct virtqueue_info info[], struct irq_affinity *affinity)
{
	(void)affinity;
	if (count != 2)
		return -EINVAL;
	for (unsigned int i = 0; i < 2; ++i) {
		struct queue *queue = &queues[i];

		queue->size = i == RX ? RX_SIZE : TX_SIZE;
		queue->slots = kcalloc(queue->size, sizeof(*queue->slots), GFP_KERNEL);
		if (!queue->slots) {
			delete_queues(vdev);
			return -ENOMEM;
		}
		queue->added = queue->filled = queue->taken = 0;
		queue->callbacks = true;
		queue->broken = false;
		queue->vq = (struct virtqueue){
			.name = info[i].name,
			.vdev = vdev,
			.index = i,
			.num_free = queue->size,
			.num_max = queue->size,
			.callback = info[i].callback,
		};
		out[i] = &queue->vq;
	}
	return 0;
}

static void *segment(const struct scatterlist *entry, bool mapped)
{
	return mapped ? (void *)(uintptr_t)entry->dma_address : sg_virt(entry);
}

static int add_receive(struct queue *queue, struct scatterlist *list, unsigned int count, void *cookie, void *context,
		       bool mapped)
{
	struct slot *slot = &queue->slots[queue->added % queue->size];

	if (queue->broken)
		return -EIO;
	if (queue->added - queue->taken >= queue->size)
		return -ENOSPC;
	if (count > SEGMENTS)
		return -EINVAL;
	*slot = (struct slot){ .cookie = cookie, .context = context, .count = count };
	for (unsigned int i = 0; i < count; ++i) {
		slot->part[i].data = segment(&list[i], mapped);
		slot->part[i].size = list[i].length;
	}
	++queue->added;
	count_free(queue);
	return 0;
}

static int add_transmit(struct queue *queue, struct scatterlist *list, unsigned int count, void *cookie, bool mapped)
{
	unsigned int page = 0, length = 0;
	u8 *out;

	if (queue->broken)
		return -EIO;
	while (page < LL_NET_COUNT && queue->cookie[page])
		++page;
	if (page == LL_NET_COUNT || count > queue->vq.num_free)
		return -ENOSPC;
	out = (u8 *)LL_BUFFER(LL_NET_COUNT + page);
	for (unsigned int i = 0; i < count; ++i) {
		if (list[i].length > sizeof(ll_net_buffer) - length)
			return -EINVAL;
		memcpy(out + length, segment(&list[i], mapped), list[i].length);
		length += list[i].length;
	}
	if (length < HEADER + ETH_HLEN || memcmp(out, (const u8[HEADER]){ 0 }, HEADER))
		return -EINVAL;
	ll_shared->queue[TX].descriptors[page] = (ll_descriptor){ queue->address + page * LL_PAGE, length, 0, 0 };
	queue->cookie[page] = cookie;
	queue->parts[page] = count;
	queue->unsent |= 1u << page;
	++queue->added;
	count_free(queue);
	return 0;
}

int virtqueue_add_outbuf(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie, gfp_t flags)
{
	(void)flags;
	return add_transmit(of(vq), list, count, cookie, false);
}
int virtqueue_add_outbuf_premapped(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie,
				   gfp_t flags)
{
	(void)flags;
	return add_transmit(of(vq), list, count, cookie, true);
}
int virtqueue_add_inbuf(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie, gfp_t flags)
{
	(void)flags;
	return add_receive(of(vq), list, count, cookie, NULL, false);
}
int virtqueue_add_inbuf_premapped(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie,
				  void *context, gfp_t flags)
{
	(void)flags;
	return add_receive(of(vq), list, count, cookie, context, true);
}

/* Offers the pages of a mask to the device. */
static void post(unsigned int index, u32 pages)
{
	struct queue *queue = &queues[index];
	ll_net_queue *ring = &ll_shared->queue[index];
	u16 available = ring->available;

	if (!pages)
		return;
	for (u16 i = 0; i < LL_NET_COUNT; ++i) {
		if (!(pages & (1u << i)))
			continue;
		if (index == RX)
			ring->descriptors[i] = (ll_descriptor){ queue->address + i * LL_PAGE, sizeof(ll_net_buffer), 2, 0 };
		ring->heads[available++ % LL_NET_COUNT] = i;
	}
	queue->posted |= pages;
	__atomic_store_n(&ring->available, available, __ATOMIC_RELEASE);
	ll_call(LL_NOTIFY, queue->lease, index, 0, NULL);
}

/* Posts every free receive page, as the supervisor requires before a wait. */
static void refill(void)
{
	post(RX, ~queues[RX].posted & (BIT(LL_NET_COUNT) - 1));
}

u64 ll_bus_sending(void)
{
	u64 count = 0;

	for (unsigned int i = 0; i < LL_NET_COUNT; ++i)
		count += queues[TX].cookie[i] != NULL;
	return count;
}

/* The supervisor waits for one completion per frame, so every frame needs its page. */
bool ll_bus_drops(void)
{
	return false;
}

bool ll_bus_sent(u64 before)
{
	return ll_bus_sending() == before + 1;
}

/* It sees completions itself. */
u64 ll_bus_completed(void)
{
	return 0;
}

/* Look again soon while a frame is out, in case its completion raises no interrupt. */
u32 ll_bus_next(u32 limit)
{
	return ll_bus_sending() ? 1 : limit;
}

u64 ll_bus_link(void)
{
	/* Read just now. The driver hears of a change in the next slice. */
	return ll_call(LL_NET_CONFIG, ll_device, 0, 0, NULL);
}

void ll_bus_interrupt(const ll_message *event)
{
	ll_call(LL_IRQ_ACK, ll_device, 0, event->sequence, NULL);
}

static void receive(struct queue *queue, const ll_net_buffer *buffer, u32 length)
{
	struct slot *slot;
	u32 done = 0;

	if (length < HEADER + ETH_HLEN || length > sizeof(*buffer))
		ll_panic("the device returned a wrong length");
	if (!queue->slots || queue->broken || queue->filled == queue->added) {
		++ll_shared->link.stats.rx_dropped;
		return;
	}
	slot = &queue->slots[queue->filled % queue->size];
	for (unsigned int i = 0; i < slot->count && done < length; ++i) {
		const u32 part = min(length - done, slot->part[i].size);

		memcpy(slot->part[i].data, (const u8 *)buffer + done, part);
		done += part;
	}
	if (done != length) {
		++ll_shared->link.stats.rx_dropped;
		return;
	}
	slot->length = length;
	++queue->filled;
}

void ll_bus_slice(void)
{
	look_at_config();
	for (u32 i = 0; i < 2; ++i) {
		struct queue *queue = &queues[i];
		ll_net_queue *ring = &ll_shared->queue[i];
		u16 used;

		ll_call(LL_NET_POLL, queue->lease, i, 0, NULL);
		used = __atomic_load_n(&ring->consumed, __ATOMIC_ACQUIRE);
		if ((u16)(used - queue->next) > LL_NET_COUNT)
			ll_panic("too many completions");
		while (queue->next != used) {
			const ll_used item = ring->used[queue->next++ % LL_NET_COUNT];

			if (item.id >= LL_NET_COUNT || !(queue->posted & (1u << item.id)))
				ll_panic("a completion without its buffer");
			queue->posted &= ~(1u << item.id);
			if (i == RX) {
				receive(queue, LL_BUFFER(item.id), item.length);
				continue;
			}
			if (item.length)
				ll_panic("the device wrote to a transmit buffer");
			++ll_shared->link.stats.tx_packets;
			ll_shared->link.stats.tx_bytes += ring->descriptors[item.id].length - HEADER;
			if (!queue->slots)
				continue;
			queue->slots[queue->filled++ % queue->size] =
				(struct slot){ .cookie = queue->cookie[item.id], .count = queue->parts[item.id] };
			queue->cookie[item.id] = NULL;
			queue->parts[item.id] = 0;
		}
		if (i == RX)
			refill();
		if (queue->slots && queue->filled != queue->taken && queue->callbacks && !queue->broken && queue->vq.callback)
			queue->vq.callback(&queue->vq);
	}
}

void *virtqueue_get_buf_ctx(struct virtqueue *vq, unsigned int *length, void **context)
{
	struct queue *queue = of(vq);
	const struct slot *slot;

	if (queue->broken || queue->filled == queue->taken)
		return NULL;
	slot = &queue->slots[queue->taken++ % queue->size];
	*length = slot->length;
	if (context)
		*context = slot->context;
	count_free(queue);
	return slot->cookie;
}
void *virtqueue_get_buf(struct virtqueue *vq, unsigned int *length)
{
	return virtqueue_get_buf_ctx(vq, length, NULL);
}

/* After a reset: first what was complete but not collected, then the rest. */
void *virtqueue_detach_unused_buf(struct virtqueue *vq)
{
	struct queue *queue = of(vq);

	if (queue->filled != queue->taken || (queue == &queues[RX] && queue->added != queue->taken)) {
		const unsigned int at = queue->taken++;

		if ((int)(queue->filled - queue->taken) < 0)
			queue->filled = queue->taken;
		return queue->slots[at % queue->size].cookie;
	}
	for (unsigned int i = 0; i < LL_NET_COUNT; ++i) {
		void *cookie = queue->cookie[i];

		queue->cookie[i] = NULL;
		queue->parts[i] = 0;
		if (cookie)
			return cookie;
	}
	return NULL;
}

bool virtqueue_kick_prepare(struct virtqueue *vq)
{
	return vq->index == TX ? of(vq)->unsent != 0 : true;
}
bool virtqueue_notify(struct virtqueue *vq)
{
	struct queue *queue = of(vq);
	const u32 pages = queue->unsent;

	if (queue->broken)
		return false;
	queue->unsent = 0;
	if (vq->index == TX)
		post(TX, pages);
	return true;
}
bool virtqueue_kick(struct virtqueue *vq)
{
	return !virtqueue_kick_prepare(vq) || virtqueue_notify(vq);
}

void virtqueue_disable_cb(struct virtqueue *vq)
{
	of(vq)->callbacks = false;
}
unsigned int virtqueue_enable_cb_prepare(struct virtqueue *vq)
{
	of(vq)->callbacks = true;
	return of(vq)->taken;
}
bool virtqueue_enable_cb_delayed(struct virtqueue *vq)
{
	of(vq)->callbacks = true;
	return of(vq)->filled == of(vq)->taken;
}
bool virtqueue_poll(struct virtqueue *vq, unsigned int seen)
{
	return !of(vq)->broken && of(vq)->filled != seen;
}
bool virtqueue_is_broken(const struct virtqueue *vq)
{
	return of(vq)->broken;
}

dma_addr_t virtqueue_map_single_attrs(const struct virtqueue *vq, void *data, size_t size,
				      enum dma_data_direction direction, unsigned long attributes)
{
	(void)vq, (void)size, (void)direction, (void)attributes;
	return (uintptr_t)data;
}
void virtqueue_unmap_single_attrs(const struct virtqueue *vq, dma_addr_t address, size_t size,
				  enum dma_data_direction direction, unsigned long attributes)
{
	(void)vq, (void)address, (void)size, (void)direction, (void)attributes;
}

/* The domain negotiates no offloads, so every header must describe a complete plain frame. */
int virtio_net_hdr_tnl_from_skb(const struct sk_buff *skb, struct virtio_net_hdr_v1_hash_tunnel *header,
				bool tunnel, bool little_endian, int vlan_bytes, bool data_valid, bool header_length)
{
	(void)little_endian, (void)vlan_bytes, (void)data_valid, (void)header_length;
	if (tunnel || skb->ip_summed == CHECKSUM_PARTIAL || skb_is_gso(skb))
		return -EINVAL;
	memset(&header->hash_hdr.hdr, 0, sizeof(header->hash_hdr.hdr));
	return 0;
}

int virtio_net_hdr_tnl_to_skb(struct sk_buff *skb, const struct virtio_net_hdr_v1_hash_tunnel *header,
			      bool ethernet, bool tunnel, bool tunnel_csum, bool little_endian)
{
	const struct virtio_net_hdr_v1 *plain = &header->hash_hdr.hdr;

	(void)skb, (void)ethernet, (void)tunnel_csum, (void)little_endian;
	return tunnel || plain->gso_type != VIRTIO_NET_HDR_GSO_NONE || plain->flags & VIRTIO_NET_HDR_F_NEEDS_CSUM
		? -EINVAL : 0;
}

int virtio_net_handle_csum_offload(struct sk_buff *skb, const struct virtio_net_hdr *header, bool tunnel_csum)
{
	(void)tunnel_csum;
	if (header->flags & VIRTIO_NET_HDR_F_NEEDS_CSUM)
		return -EINVAL;
	if (header->flags & VIRTIO_NET_HDR_F_DATA_VALID)
		skb->ip_summed = CHECKSUM_UNNECESSARY;
	return 0;
}
