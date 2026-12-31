/* SPDX-License-Identifier: MIT */
/* One Ethernet device between its driver and the frame rings of the exchange. */
#include "runtime.h"
#include <ll/ethtool.h>
#include <ll/xdp.h>

ll_net *ll_shared;
u64 ll_generation;
static struct net_device *device;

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
	BUG_ON(!ll_rtnl.taken);
	if (device || !is_valid_ether_addr(dev->dev_addr) || !dev->netdev_ops || !dev->netdev_ops->ndo_start_xmit)
		return -EINVAL;
	device = dev;
	dev->registered = true;
	return 0;
}

void unregister_netdev(struct net_device *dev)
{
	BUG_ON(device != dev);
	ll_net_close();
	device = NULL;
	dev->registered = false;
}

int ll_net_open(void)
{
	int result = 0;

	BUG_ON(!device || device->running);
	rtnl_lock();
	if (device->netdev_ops->ndo_validate_addr)
		result = device->netdev_ops->ndo_validate_addr(device);
	if (!result) {
		device->running = true;
		if (device->netdev_ops->ndo_open)
			result = device->netdev_ops->ndo_open(device);
	}
	if (!result) {
		device->flags |= IFF_UP;
		if (device->netdev_ops->ndo_set_rx_mode)
			device->netdev_ops->ndo_set_rx_mode(device);
		netif_tx_wake_all_queues(device);
	} else {
		device->running = false;
	}
	rtnl_unlock();
	return result;
}

void ll_net_close(void)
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
}

/*
 * The native side owns at most as many frames as there are transmit pages and waits for one
 * device completion per frame. A frame that the driver neither sends nor refuses would leave
 * that count wrong for ever, so it ends the domain.
 */
bool ll_net_send(void)
{
	ll_frame *frame;
	bool any = false;
	int found;

	if (!device || !device->running)
		return false;
	while ((found = ll_frame_peek(&ll_shared->tx, ll_generation, &frame)) > 0) {
		struct netdev_queue *queue = netdev_get_tx_queue(device, 0);
		const unsigned int before = ll_virtio_sending();
		struct sk_buff *skb;
		netdev_tx_t result;

		/* Without a link the driver stops the queue. It still takes a frame that was on its way. */
		if (queue->stopped && device->carrier)
			break;
		skb = alloc_skb(device->needed_headroom + 16u + frame->length, GFP_ATOMIC);
		if (!skb)
			break;
		skb_reserve(skb, (int)ALIGN(device->needed_headroom, 16u));
		skb_put_data(skb, frame->data, frame->length);
		skb->dev = device;
		skb->protocol = ((const struct ethhdr *)skb->data)->h_proto;
		skb_reset_mac_header(skb);
		skb_set_network_header(skb, ETH_HLEN);
		device->more = ll_shared->tx.tail - ll_shared->tx.head > 1;
		local_bh_disable();
		ll_lock(&queue->locked);
		result = device->netdev_ops->ndo_start_xmit(skb, device);
		ll_unlock(&queue->locked);
		local_bh_enable();
		if (result == NETDEV_TX_BUSY) {
			kfree_skb(skb);
			++ll_shared->link.stats.tx_busy;
			break;
		}
		if (ll_virtio_sending() != before + 1)
			ll_panic("the driver dropped a frame of the native side");
		ll_frame_release(&ll_shared->tx);
		any = true;
	}
	if (found < 0)
		ll_panic("corrupt transmit ring");
	return any;
}

void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb)
{
	static u8 frame[LL_FRAME_MAX];
	ll_net_stats *stats = &ll_shared->link.stats;
	int put = 0;

	(void)napi;
	__skb_push(skb, ETH_HLEN);
	if (skb->len <= sizeof(frame) && !skb_copy_bits(skb, 0, frame, (int)skb->len))
		put = ll_frame_put(&ll_shared->rx, ll_generation, frame, skb->len);
	if (put < 0)
		ll_panic("corrupt receive ring");
	if (put) {
		++stats->rx_packets;
		stats->rx_bytes += skb->len;
	} else {
		++stats->rx_dropped;
	}
	kfree_skb(skb);
}

void ll_net_publish(u64 config)
{
	ll_net_link *link = &ll_shared->link;

	link->generation = ll_generation;
	for (unsigned int i = 0; i < ETH_ALEN; ++i)
		link->mac[i] = (u8)(config >> (8 * i));
	/* As the supervisor read it just now. The driver hears of a change in the next slice. */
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
		ll_lock(&dev->tx[i].locked);
}
void netif_tx_unlock_bh(struct net_device *dev)
{
	for (unsigned int i = 0; i < dev->num_tx_queues; ++i)
		ll_unlock(&dev->tx[i].locked);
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
	return info->registered && type == MEM_TYPE_PAGE_SHARED && !allocator ? 0 : -EOPNOTSUPP;
}
void xdp_rxq_info_unreg(struct xdp_rxq_info *info)
{
	info->registered = false;
}
