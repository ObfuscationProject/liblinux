/* SPDX-License-Identifier: MIT */
/* One Ethernet device between its driver and the frame rings of the exchange. */
#include "runtime.h"
#include <ll/ethtool.h>
#include <ll/time.h>
#include <ll/xdp.h>

ll_net *ll_shared;
u64 ll_generation;
u64 ll_net_finished;
static struct net_device *device;
/* Frames of the native side that the driver did not take yet. It owns at most this many. */
static struct sk_buff *backlog[LL_NET_COUNT];
static unsigned int waiting;
static void take(void);

const u32 ll_service = LL_ETHERNET;

void ll_service_init(void *shared)
{
	ll_shared = shared;
	device = NULL;
	ll_net_finished = 0;
	waiting = 0;
}

struct net_device *ll_netdev(void)
{
	return device;
}

struct net_device *alloc_etherdev_mq(int private_size, unsigned int queues)
{
	struct net_device *dev = kzalloc(sizeof(*dev), GFP_KERNEL);

	if (!dev)
		return NULL;
	dev->tx = kcalloc(queues, sizeof(*dev->tx), GFP_KERNEL);
	dev->rx = kcalloc(queues, sizeof(*dev->rx), GFP_KERNEL);
	dev->driver_private = kzalloc((size_t)private_size, GFP_KERNEL);
	if (!dev->tx || !dev->rx || !dev->driver_private) {
		free_netdev(dev);
		return NULL;
	}
	for (unsigned int i = 0; i < queues; ++i) {
		dev->tx[i].dev = dev;
		dev->rx[i].dev = dev;
	}
	dev->num_tx_queues = dev->real_num_tx_queues = queues;
	dev->num_rx_queues = dev->real_num_rx_queues = queues;
	dev->mtu = dev->max_mtu = ETH_DATA_LEN;
	dev->min_mtu = ETH_MIN_MTU;
	dev->addr_len = ETH_ALEN;
	dev->present = true;
	strscpy(dev->name, "eth0");
	dev->dev.name = dev->name;
	return dev;
}

void free_netdev(struct net_device *dev)
{
	if (!dev)
		return;
	BUG_ON(dev->registered);
	kfree(dev->tx);
	kfree(dev->rx);
	kfree(dev->driver_private);
	kfree(dev);
}

int register_netdevice(struct net_device *dev)
{
	BUG_ON(ll_rtnl.owner != current);
	if (device || !is_valid_ether_addr(dev->dev_addr) || !dev->netdev_ops || !dev->netdev_ops->ndo_start_xmit)
		return -EINVAL;
	/* A driver may leave the number to the kernel. This is the only device. */
	if (strcmp(dev->name, "eth%d") == 0)
		strscpy(dev->name, "eth0");
	if (dev->watchdog_timeo <= 0)
		dev->watchdog_timeo = 5 * HZ;
	device = dev;
	dev->registered = true;
	return 0;
}

int register_netdev(struct net_device *dev)
{
	int result;

	rtnl_lock();
	result = register_netdevice(dev);
	rtnl_unlock();
	return result;
}

void unregister_netdev(struct net_device *dev)
{
	BUG_ON(device != dev);
	dev->dismantle = true;
	ll_service_stop();
	device = NULL;
	dev->registered = false;
}

static int open(void)
{
	int result = 0;

	BUG_ON(!device || device->running);
	rtnl_lock();
	if (device->netdev_ops->ndo_validate_addr)
		result = device->netdev_ops->ndo_validate_addr(device);
	if (!result) {
		device->running = true;
		/* The native side filters by itself and does not say which groups it wants. */
		device->flags |= IFF_UP | IFF_ALLMULTI;
		if (device->netdev_ops->ndo_open)
			result = device->netdev_ops->ndo_open(device);
	}
	if (!result) {
		if (device->netdev_ops->ndo_set_rx_mode)
			device->netdev_ops->ndo_set_rx_mode(device);
	} else {
		device->running = false;
		device->flags &= ~(unsigned int)IFF_UP;
	}
	rtnl_unlock();
	return result;
}

void ll_service_start(void)
{
	if (!device)
		ll_panic("the driver did not take the device");
	if (open())
		ll_panic("the driver did not open the device");
}

void ll_service_stop(void)
{
	if (!device || !device->running)
		return;
	rtnl_lock();
	netif_tx_stop_all_queues(device);
	device->running = false;
	device->flags &= ~(unsigned int)IFF_UP;
	if (device->netdev_ops->ndo_stop)
		device->netdev_ops->ndo_stop(device);
	rtnl_unlock();
	take();
}

static void drop(void)
{
	for (unsigned int i = 0; i < waiting; ++i)
		kfree_skb(backlog[i]);
	waiting = 0;
}

/*
 * The supervisor wants the ring empty before every wait. A frame that cannot be kept is lost
 * like one on a cable. ll_net_finished counts it, unless the bus promised to send each one.
 */
static void take(void)
{
	ll_frame *frame;
	int found;

	while ((found = ll_frame_peek(&ll_shared->tx, ll_generation, &frame)) > 0) {
		const unsigned int room = device ? ALIGN(device->needed_headroom, 16u) : 0;
		/* Devices want at least the shortest Ethernet frame. */
		struct sk_buff *skb = alloc_skb(room + max_t(u32, frame->length, ETH_ZLEN), GFP_ATOMIC);

		if (waiting == ARRAY_SIZE(backlog))
			ll_panic("too many frames of the native side");
		if (!skb) {
			if (!ll_bus_drops() && device->running)
				ll_panic("no memory for a frame of the native side");
			++ll_shared->link.stats.tx_busy;
			++ll_net_finished;
			ll_frame_release(&ll_shared->tx);
			continue;
		}
		skb_reserve(skb, (int)room);
		skb_put_data(skb, frame->data, frame->length);
		skb->native = true;
		skb->dev = device;
		skb->protocol = ((const struct ethhdr *)skb->data)->h_proto;
		skb_reset_mac_header(skb);
		skb_set_network_header(skb, ETH_HLEN);
		ll_frame_release(&ll_shared->tx);
		backlog[waiting++] = skb;
	}
	if (found < 0)
		ll_panic("corrupt transmit ring");
	if (!device || !device->running || (ll_bus_drops() && !device->carrier))
		drop();
}

/*
 * The native side can exhaust its credits long before a large hardware ring fills.
 * Watch outstanding bytes as well as a stopped queue, even if no more interrupts arrive.
 */
static void watch(void)
{
	struct netdev_queue *queue;

	if (!device || !device->running || !device->present || !device->carrier ||
	    !device->netdev_ops->ndo_tx_timeout)
		return;
	queue = netdev_get_tx_queue(device, 0);
	if ((!queue->stopped && queue->sent == queue->done) ||
	    !time_after(jiffies, queue->trans_start + (unsigned long)device->watchdog_timeo))
		return;
	queue->trans_start = jiffies;
	device->netdev_ops->ndo_tx_timeout(device, 0);
}

bool ll_service_waiting(void)
{
	return waiting != 0;
}

/*
 * The native side waits for one completion per frame. With a bus that sees each frame leave, a
 * frame that the driver neither sends nor refuses would leave that count wrong for ever, so it
 * ends the domain.
 */
bool ll_service_run(void)
{
	bool any = false;

	take();
	watch();
	while (waiting) {
		struct netdev_queue *queue = netdev_get_tx_queue(device, 0);
		struct sk_buff *skb = backlog[0];
		const u64 before = ll_bus_sending();
		const unsigned int length = skb->len;
		netdev_tx_t result;

		/* Without a link the driver stops the queue. It still takes a frame that was on its way. */
		if (queue->stopped && (device->carrier || ll_bus_drops()))
			break;
		device->more = waiting > 1;
		local_bh_disable();
		ll_spin_lock(&queue->locked);
		result = device->netdev_ops->ndo_start_xmit(skb, device);
		ll_spin_unlock(&queue->locked);
		local_bh_enable();
		if (result == NETDEV_TX_BUSY) {
			++ll_shared->link.stats.tx_busy;
			break;
		}
		if (!ll_bus_sent(before))
			ll_panic("the driver dropped a frame of the native side");
		if (ll_bus_drops()) {
			++ll_shared->link.stats.tx_packets;
			ll_shared->link.stats.tx_bytes += length;
		}
		queue->trans_start = jiffies;
		--waiting;
		memmove(backlog, backlog + 1, waiting * sizeof(backlog[0]));
		any = true;
	}
	if (waiting && !ll_bus_drops())
		ll_panic("no room for a frame of the native side");
	return any;
}

void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb)
{
	static u8 frame[LL_FRAME_MAX];
	ll_net_stats *stats = &ll_shared->link.stats;
	unsigned int length;
	int put = 0;

	(void)napi;
	__skb_push(skb, ETH_HLEN);
	length = skb->len + (skb->vlan_present ? VLAN_HLEN : 0);
	if (length <= sizeof(frame)) {
		const unsigned int head = skb->vlan_present ? 2 * ETH_ALEN : 0;

		/* The device took the tag off. The native side wants the frame as it was on the cable. */
		skb_copy_bits(skb, 0, frame, (int)head);
		if (head) {
			memcpy(frame + head, &skb->vlan_proto, 2);
			memcpy(frame + head + 2, &(__be16){ htons(skb->vlan_tci) }, 2);
		}
		skb_copy_bits(skb, (int)head, frame + (length - skb->len) + head, (int)(skb->len - head));
		put = ll_frame_put(&ll_shared->rx, ll_generation, frame, length);
	}
	if (put < 0)
		ll_panic("corrupt receive ring");
	if (put) {
		++stats->rx_packets;
		stats->rx_bytes += length;
	} else {
		++stats->rx_dropped;
	}
	kfree_skb(skb);
}

int ll_service_budget(int weight)
{
	static bool full;
	static unsigned long since;
	const ll_frames *ring = &ll_shared->rx;
	const u32 used = ring->tail - __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);

	if (used < LL_NET_COUNT) {
		full = false;
		return min_t(int, weight, LL_NET_COUNT - used);
	}
	if (!full) {
		full = true;
		since = jiffies;
	}
	/* Nobody listens any more. A poll also finds sent frames, so it goes on and loses the received ones. */
	return jiffies - since < 10 ? 0 : weight;
}

bool ll_service_event(const ll_message *event)
{
	/* The native side sent a frame, or took one after a full ring. */
	return event->operation == LL_NET_WAKE;
}

void ll_service_log(const char *line)
{
	if (ll_shared)
		memcpy(ll_shared->text, line, sizeof(ll_shared->text));
}

void ll_service_park(void)
{
	ll_net_link *link = &ll_shared->link;
	u64 config;

	take();
	config = ll_bus_link();
	link->generation = ll_generation;
	for (unsigned int i = 0; i < ETH_ALEN; ++i)
		link->mac[i] = (u8)(config >> (8 * i));
	link->up = device && device->running && (config >> 48 & 1);
}

void netif_carrier_on(struct net_device *dev)
{
	dev->carrier = true;
}
void netif_carrier_off(struct net_device *dev)
{
	dev->carrier = false;
}
void netif_device_attach(struct net_device *dev)
{
	dev->present = true;
	netif_tx_wake_all_queues(dev);
}
void netif_device_detach(struct net_device *dev)
{
	dev->present = false;
	netif_tx_stop_all_queues(dev);
}
int netif_set_real_num_tx_queues(struct net_device *dev, unsigned int queues)
{
	if (!queues || queues > dev->num_tx_queues)
		return -EINVAL;
	dev->real_num_tx_queues = queues;
	return 0;
}
int netif_set_real_num_rx_queues(struct net_device *dev, unsigned int queues)
{
	if (!queues || queues > dev->num_rx_queues)
		return -EINVAL;
	dev->real_num_rx_queues = queues;
	return 0;
}
void netif_tx_wake_queue(struct netdev_queue *queue)
{
	queue->stopped = false;
}
void netif_tx_stop_all_queues(struct net_device *dev)
{
	for (unsigned int i = 0; i < dev->num_tx_queues; ++i)
		dev->tx[i].stopped = true;
}
void netif_tx_wake_all_queues(struct net_device *dev)
{
	for (unsigned int i = 0; i < dev->num_tx_queues; ++i)
		dev->tx[i].stopped = false;
}
void netif_tx_lock_bh(struct net_device *dev)
{
	local_bh_disable();
	for (unsigned int i = 0; i < dev->num_tx_queues; ++i)
		ll_spin_lock(&dev->tx[i].locked);
}
void netif_tx_unlock_bh(struct net_device *dev)
{
	for (unsigned int i = 0; i < dev->num_tx_queues; ++i)
		ll_spin_unlock(&dev->tx[i].locked);
	local_bh_enable();
}
bool netdev_xmit_more(void)
{
	return device && device->more;
}
/* The exchange limits what is in flight. The counts only have to balance. */
bool __netdev_tx_sent_queue(struct netdev_queue *queue, unsigned int bytes, bool more)
{
	queue->sent += bytes;
	return !more || queue->stopped;
}
void netdev_tx_completed_queue(struct netdev_queue *queue, unsigned int packets, unsigned int bytes)
{
	(void)packets;
	queue->done += bytes;
	BUG_ON(queue->done > queue->sent);
}
void netdev_tx_reset_queue(struct netdev_queue *queue)
{
	queue->sent = queue->done = 0;
}

/* The driver's own count, which ndo_get_stats64 fills from the device. */
struct rtnl_link_stats64 *dev_get_stats(struct net_device *dev, struct rtnl_link_stats64 *stats)
{
	memset(stats, 0, sizeof(*stats));
	if (dev->netdev_ops->ndo_get_stats64)
		dev->netdev_ops->ndo_get_stats64(dev, stats);
	return stats;
}

netdev_features_t passthru_features_check(struct sk_buff *skb, struct net_device *dev, netdev_features_t features)
{
	(void)skb, (void)dev;
	return features;
}

/* The checksum of Ethernet, least significant bit first and not inverted at the end. */
u32 ether_crc_le(int length, const u8 *data)
{
	u32 crc = ~0u;

	while (length-- > 0) {
		crc ^= *data++;
		for (unsigned int bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0);
	}
	return crc;
}

/* The key spreads flows over queues. It protects nothing, so the time is enough of a seed. */
void netdev_rss_key_fill(void *key, size_t size)
{
	u64 state = ll_clock();
	u8 *out = key;

	for (size_t i = 0; i < size; ++i) {
		state = (state ^ (state >> 30)) * 0xbf58476d1ce4e5b9ull + i;
		out[i] = (u8)(state >> 56);
	}
}

/* The exchange carries one primary address and no secondary unicast addresses. */
int __dev_uc_sync(struct net_device *dev, ll_addr_op add, ll_addr_op remove)
{
	(void)add, (void)remove;
	return netdev_uc_empty(dev) ? 0 : -EOPNOTSUPP;
}

void __dev_uc_unsync(struct net_device *dev, ll_addr_op remove)
{
	(void)remove;
	BUG_ON(!netdev_uc_empty(dev));
}

void eth_hw_addr_set(struct net_device *dev, const u8 *address)
{
	memcpy(dev->dev_addr, address, ETH_ALEN);
}
int eth_validate_addr(struct net_device *dev)
{
	return is_valid_ether_addr(dev->dev_addr) ? 0 : -EINVAL;
}

bool net_ratelimit(void)
{
	static unsigned long second;
	static unsigned int lines;

	if (jiffies / HZ != second) {
		second = jiffies / HZ;
		lines = 0;
	}
	return ++lines <= 10;
}

u32 ethtool_op_get_link(struct net_device *dev)
{
	return dev->carrier;
}
void ethtool_sprintf(u8 **text, const char *format, ...)
{
	__builtin_va_list list;

	__builtin_va_start(list, format);
	vsnprintf((char *)*text, ETH_GSTRING_LEN, format, list);
	__builtin_va_end(list);
	*text += ETH_GSTRING_LEN;
}

void net_failover_destroy(struct failover *failover)
{
	if (failover)
		ll_refuse("net_failover_destroy");
}

int xdp_rxq_info_reg(struct xdp_rxq_info *info, struct net_device *dev, u32 queue, unsigned int napi)
{
	(void)queue, (void)napi;
	BUG_ON(info->registered);
	*info = (struct xdp_rxq_info){ .dev = dev, .registered = true };
	return 0;
}
int xdp_rxq_info_reg_mem_model(struct xdp_rxq_info *info, enum xdp_mem_type type, void *allocator)
{
	if (!info->registered || type != MEM_TYPE_PAGE_SHARED || allocator)
		return -EOPNOTSUPP;
	info->shared_pages = true;
	return 0;
}
void xdp_rxq_info_unreg(struct xdp_rxq_info *info)
{
	*info = (struct xdp_rxq_info){ 0 };
}

/* Drivers also describe ordinary receive buffers this way without a packet program. */
void xdp_init_buff(struct xdp_buff *xdp, u32 size, struct xdp_rxq_info *queue)
{
	BUG_ON(!queue->registered || !queue->shared_pages);
	*xdp = (struct xdp_buff){ .frame_sz = size, .rxq = queue };
}

void xdp_prepare_buff(struct xdp_buff *xdp, void *start, int headroom, int length, bool metadata)
{
	BUG_ON(headroom < 0 || length < 0 || (unsigned int)headroom + length > xdp->frame_sz);
	xdp->data_hard_start = start;
	xdp->data = (u8 *)start + headroom;
	xdp->data_end = (u8 *)xdp->data + length;
	xdp->data_meta = (u8 *)xdp->data + !metadata;
}
