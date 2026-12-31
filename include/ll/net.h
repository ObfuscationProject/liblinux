/* SPDX-License-Identifier: MIT */
/* Network devices, transmit queues, NAPI and the control operations of a driver. */
#ifndef LL_NET_H
#define LL_NET_H

#include "device.h"
#include "misc.h"
#include "pm.h"
#include "skb.h"

#define IP_MAX_MTU 0xffffu
#define NAPI_POLL_WEIGHT 64
#define NETDEV_RSS_KEY_LEN 52

#define NETIF_F_SG BIT_ULL(0)
#define NETIF_F_HW_CSUM BIT_ULL(1)
#define NETIF_F_IP_CSUM BIT_ULL(2)
#define NETIF_F_IPV6_CSUM BIT_ULL(3)
#define NETIF_F_HIGHDMA BIT_ULL(4)
#define NETIF_F_GSO_ROBUST BIT_ULL(5)
#define NETIF_F_TSO BIT_ULL(6)
#define NETIF_F_TSO6 BIT_ULL(7)
#define NETIF_F_TSO_ECN BIT_ULL(8)
#define NETIF_F_GSO_UDP_L4 BIT_ULL(9)
#define NETIF_F_GSO_UDP_TUNNEL BIT_ULL(10)
#define NETIF_F_GSO_UDP_TUNNEL_CSUM BIT_ULL(11)
#define NETIF_F_RXCSUM BIT_ULL(12)
#define NETIF_F_RXHASH BIT_ULL(13)
#define NETIF_F_GRO_HW BIT_ULL(14)
#define NETIF_F_HW_VLAN_CTAG_FILTER BIT_ULL(15)
#define NETIF_F_HW_VLAN_CTAG_RX BIT_ULL(16)
#define NETIF_F_HW_VLAN_CTAG_TX BIT_ULL(17)
#define NETIF_F_RXFCS BIT_ULL(18)
#define NETIF_F_RXALL BIT_ULL(19)
#define NETIF_F_LRO BIT_ULL(20)
#define NETIF_F_GSO BIT_ULL(21)
#define NETIF_F_GRO BIT_ULL(22)
#define NETIF_F_GSO_GRE BIT_ULL(23)
#define NETIF_F_GSO_GRE_CSUM BIT_ULL(24)
#define NETIF_F_GSO_IPXIP4 BIT_ULL(25)
#define NETIF_F_GSO_IPXIP6 BIT_ULL(26)
#define NETIF_F_GSO_PARTIAL BIT_ULL(27)
#define NETIF_F_HW_TC BIT_ULL(28)
#define NETIF_F_NTUPLE BIT_ULL(29)
#define NETIF_F_SCTP_CRC BIT_ULL(30)
#define NETIF_F_TSO_MANGLEID BIT_ULL(31)
#define NETIF_F_CSUM_MASK (NETIF_F_HW_CSUM | NETIF_F_IP_CSUM | NETIF_F_IPV6_CSUM)

#define IFF_UP BIT(0)
#define IFF_PROMISC BIT(8)
#define IFF_ALLMULTI BIT(9)
/* priv_flags */
#define IFF_UNICAST_FLT BIT(0)
#define IFF_LIVE_ADDR_CHANGE BIT(1)
#define IFF_TX_SKB_NO_LINEAR BIT(2)
#define IFF_SUPP_NOFCS BIT(3)
#define IFNAMSIZ 16

typedef enum {
	NETDEV_TX_OK = 0,
	NETDEV_TX_BUSY = 16,
} netdev_tx_t;

struct ndmsg;
struct nlattr;
struct ifla_vf_info {
	u32 vf, max_tx_rate, min_tx_rate, vlan, qos;
	u8 mac[32];
	bool spoofchk, trusted;
};
enum tc_setup_type {
	TC_QUERY_CAPS, TC_SETUP_BLOCK, TC_SETUP_CLSFLOWER, TC_SETUP_QDISC_CBS, TC_SETUP_QDISC_ETF, TC_SETUP_QDISC_TAPRIO,
};
struct net_device_ops;
struct ethtool_ops;
struct netdev_stat_ops;
struct xdp_metadata_ops;
struct netdev_bpf;
struct ifreq;
struct kernel_hwtstamp_config;
struct xdp_frame;
struct netlink_ext_ack;
struct bpf_prog;
struct xsk_buff_pool;
struct dim_irq_moder;

struct sockaddr {
	unsigned short sa_family;
	char sa_data[14];
};

struct rtnl_link_stats64 {
	u64 rx_packets, tx_packets, rx_bytes, tx_bytes, rx_errors, tx_errors, rx_dropped, tx_dropped;
	u64 multicast, collisions, rx_length_errors, rx_over_errors, rx_crc_errors, rx_frame_errors, rx_fifo_errors;
	u64 rx_missed_errors, tx_aborted_errors, tx_carrier_errors, tx_fifo_errors, tx_heartbeat_errors;
	u64 tx_window_errors;
};
struct net_device_stats {
	unsigned long rx_packets, tx_packets, rx_bytes, tx_bytes, rx_errors, tx_errors, rx_dropped, tx_dropped;
	unsigned long multicast, collisions, rx_length_errors, rx_over_errors, rx_crc_errors, rx_frame_errors;
	unsigned long rx_fifo_errors, rx_missed_errors, tx_aborted_errors, tx_carrier_errors, tx_fifo_errors;
	unsigned long tx_heartbeat_errors, tx_window_errors;
};
struct ll_net_counters {
	unsigned long rx_length_errors, rx_frame_errors, rx_dropped, tx_dropped, tx_fifo_errors;
};
#define DEV_STATS_INC(dev, field) ((void)++(dev)->counters.field)
#define DEV_STATS_READ(dev, field) READ_ONCE((dev)->counters.field)

struct netdev_queue {
	struct net_device *dev;
	unsigned long trans_start;
	bool stopped, locked;
	/* Bytes handed over and bytes reported complete. */
	u64 sent, done;
};
struct netdev_rx_queue {
	struct net_device *dev;
};

struct netdev_hw_addr {
	u8 addr[ETH_ALEN];
};
struct ll_addr_list {
	struct netdev_hw_addr entry[8];
	int count;
};

struct napi_struct {
	struct list_head entry;
	struct net_device *dev;
	int (*poll)(struct napi_struct *napi, int budget);
	int weight;
	unsigned int napi_id;
	/* It handles sent frames only. */
	bool sends;
	bool enabled, scheduled, missed, added;
};

struct net_device {
	char name[16];
	struct device dev;
	const struct net_device_ops *netdev_ops;
	const struct ethtool_ops *ethtool_ops;
	const struct netdev_stat_ops *stat_ops;
	const struct xdp_metadata_ops *xdp_metadata_ops;
	const struct attribute_group *sysfs_rx_queue_group;
	netdev_features_t features, hw_features, hw_enc_features, vlan_features;
	netdev_features_t gso_partial_features, mpls_features;
	u32 xdp_features;
	unsigned int flags, priv_flags, mtu, min_mtu, max_mtu;
	unsigned int num_tx_queues, real_num_tx_queues, num_rx_queues, real_num_rx_queues;
	u16 needed_headroom;
	u8 addr_len, dev_addr[ETH_ALEN], perm_addr[ETH_ALEN];
	int irq, watchdog_timeo;
	unsigned long mem_start, mem_end, state;
	struct net_device_stats stats;
	bool registered, dismantle, running, present, carrier, more;
	struct ll_net_counters counters;
	struct ll_addr_list unicast, multicast;
	struct netdev_queue *tx;
	struct netdev_rx_queue *rx;
	struct dim_irq_moder *irq_moder;
	void *driver_private;
};

struct net_device_ops {
	int (*ndo_fdb_add)(struct ndmsg *, struct nlattr **, struct net_device *, const unsigned char *,
			   u16, u16, bool *, struct netlink_ext_ack *);
	int (*ndo_get_vf_config)(struct net_device *, int, struct ifla_vf_info *);
	int (*ndo_set_vf_mac)(struct net_device *, int, u8 *);
	int (*ndo_set_vf_rate)(struct net_device *, int, int, int);
	int (*ndo_set_vf_spoofchk)(struct net_device *, int, bool);
	int (*ndo_set_vf_trust)(struct net_device *, int, bool);
	int (*ndo_set_vf_vlan)(struct net_device *, int, u16, u8, __be16);
	int (*ndo_setup_tc)(struct net_device *, enum tc_setup_type, void *);
	int (*ndo_open)(struct net_device *dev);
	int (*ndo_stop)(struct net_device *dev);
	netdev_tx_t (*ndo_start_xmit)(struct sk_buff *skb, struct net_device *dev);
	int (*ndo_validate_addr)(struct net_device *dev);
	int (*ndo_set_mac_address)(struct net_device *dev, void *address);
	void (*ndo_set_rx_mode)(struct net_device *dev);
	void (*ndo_get_stats64)(struct net_device *dev, struct rtnl_link_stats64 *stats);
	int (*ndo_vlan_rx_add_vid)(struct net_device *dev, __be16 protocol, u16 vid);
	int (*ndo_vlan_rx_kill_vid)(struct net_device *dev, __be16 protocol, u16 vid);
	int (*ndo_bpf)(struct net_device *dev, struct netdev_bpf *request);
	int (*ndo_xdp_xmit)(struct net_device *dev, int count, struct xdp_frame **frames, u32 flags);
	int (*ndo_xsk_wakeup)(struct net_device *dev, u32 queue, u32 flags);
	netdev_features_t (*ndo_features_check)(struct sk_buff *skb, struct net_device *dev, netdev_features_t features);
	int (*ndo_get_phys_port_name)(struct net_device *dev, char *name, size_t size);
	int (*ndo_change_mtu)(struct net_device *dev, int mtu);
	int (*ndo_eth_ioctl)(struct net_device *dev, struct ifreq *request, int command);
	int (*ndo_hwtstamp_get)(struct net_device *dev, struct kernel_hwtstamp_config *config);
	int (*ndo_hwtstamp_set)(struct net_device *dev, struct kernel_hwtstamp_config *config,
				struct netlink_ext_ack *ack);
	netdev_features_t (*ndo_fix_features)(struct net_device *dev, netdev_features_t features);
	int (*ndo_set_features)(struct net_device *dev, netdev_features_t features);
	void (*ndo_tx_timeout)(struct net_device *dev, unsigned int queue);
};

/* Settings of hardware time stamps. */
struct kernel_hwtstamp_config {
	int flags, tx_type, rx_filter;
};
netdev_features_t passthru_features_check(struct sk_buff *skb, struct net_device *dev, netdev_features_t features);
struct rtnl_link_stats64 *dev_get_stats(struct net_device *dev, struct rtnl_link_stats64 *stats);

#define alloc_etherdev(size) alloc_etherdev_mq(size, 1)
struct net_device *alloc_etherdev_mq(int private_size, unsigned int queues);
void free_netdev(struct net_device *dev);
int register_netdevice(struct net_device *dev);
int register_netdev(struct net_device *dev);
void unregister_netdev(struct net_device *dev);
#define SET_NETDEV_DEV(net, device) ((void)((net)->dev.parent = (device)))
static inline void *netdev_priv(const struct net_device *dev)
{
	return dev->driver_private;
}

extern struct mutex ll_rtnl;
#define rtnl_lock() mutex_lock(&ll_rtnl)
#define rtnl_unlock() mutex_unlock(&ll_rtnl)
#define rtnl_dereference(pointer) (pointer)

#define netdev_err(net, ...) ((void)(net), ll_log(__VA_ARGS__))
#define netdev_warn(net, ...) ((void)(net), ll_log(__VA_ARGS__))
#define netdev_notice(net, ...) ((void)(net), ll_log(__VA_ARGS__))
#define netdev_info(net, ...) ((void)(net), ll_log(__VA_ARGS__))
#define netdev_dbg(net, ...) do { (void)(net); pr_debug(__VA_ARGS__); } while (0)
#define netdev_warn_once(net, ...) do { static bool said_; if (!said_) { said_ = true; ll_log(__VA_ARGS__); } } while (0)
/* At most ten lines in a second. */
bool net_ratelimit(void);
#define net_warn_ratelimited(...) do { if (net_ratelimit()) ll_log(__VA_ARGS__); } while (0)

#define netif_running(net) ((net)->running)
#define netif_device_present(net) ((net)->present)
void netif_device_attach(struct net_device *dev);
void netif_device_detach(struct net_device *dev);
void netif_carrier_on(struct net_device *dev);
void netif_carrier_off(struct net_device *dev);
#define netif_carrier_ok(net) ((net)->carrier)
int netif_set_real_num_tx_queues(struct net_device *dev, unsigned int queues);
int netif_set_real_num_rx_queues(struct net_device *dev, unsigned int queues);
#define netdev_notify_peers(net) ll_refuse("netdev_notify_peers")

int ndo_dflt_fdb_add(struct ndmsg *, struct nlattr **, struct net_device *, const unsigned char *, u16, u16);
#define eth_platform_get_mac_address(dev, addr) ((void)(dev), (void)(addr), -ENODEV)
#define eth_zero_addr(addr) ((void)memset(addr, 0, ETH_ALEN))
#define eth_broadcast_addr(addr) ((void)memset(addr, 0xff, ETH_ALEN))
#define ether_addr_copy(dst, src) ((void)memcpy(dst, src, ETH_ALEN))
#define ether_addr_equal(a, b) (!memcmp(a, b, ETH_ALEN))
static inline bool is_zero_ether_addr(const u8 *addr)
{
	return ether_addr_equal(addr, (const u8[ETH_ALEN]){ 0 });
}
static inline bool is_broadcast_ether_addr(const u8 *addr)
{
	static const u8 broadcast[ETH_ALEN] = { 255, 255, 255, 255, 255, 255 };

	return ether_addr_equal(addr, broadcast);
}
static inline bool is_link_local_ether_addr(const u8 *addr)
{
	return !memcmp(addr, "\x01\x80\xc2\x00\x00", 5) && addr[5] < 16;
}
#define is_unicast_ether_addr(addr) (!is_multicast_ether_addr(addr))
#define eth_skb_pad(skb) skb_put_padto(skb, ETH_ZLEN)
unsigned int eth_get_headlen(const struct net_device *dev, const void *data, unsigned int length);
typedef int (*ll_addr_op)(struct net_device *, const unsigned char *);
int __dev_uc_sync(struct net_device *dev, ll_addr_op add, ll_addr_op remove);
void __dev_uc_unsync(struct net_device *dev, ll_addr_op remove);

void eth_hw_addr_set(struct net_device *dev, const u8 *address);
void eth_hw_addr_random(struct net_device *dev);
int eth_prepare_mac_addr_change(struct net_device *dev, void *address);
void eth_commit_mac_addr_change(struct net_device *dev, void *address);
int eth_validate_addr(struct net_device *dev);
static inline bool is_multicast_ether_addr(const u8 *address)
{
	return address[0] & 1;
}
static inline bool is_valid_ether_addr(const u8 *address)
{
	return is_unicast_ether_addr(address) && !is_zero_ether_addr(address);
}

#define netif_addr_lock_bh(net) local_bh_disable()
#define netif_addr_unlock_bh(net) local_bh_enable()
#define netdev_uc_count(net) ((net)->unicast.count)
#define netdev_mc_count(net) ((net)->multicast.count)
#define ll_for_each_address(item, list) for ((item) = (list).entry; (item) < (list).entry + (list).count; ++(item))
#define netdev_uc_empty(net) (netdev_uc_count(net) == 0)
#define netdev_mc_empty(net) (netdev_mc_count(net) == 0)
#define netdev_for_each_uc_addr(item, net) ll_for_each_address(item, (net)->unicast)
#define netdev_for_each_mc_addr(item, net) ll_for_each_address(item, (net)->multicast)

/* Transmit queues. */
static inline struct netdev_queue *netdev_get_tx_queue(const struct net_device *dev, unsigned int index)
{
	BUG_ON(index >= dev->num_tx_queues);
	return &dev->tx[index];
}
#define netif_tx_start_all_queues netif_tx_wake_all_queues
#define __netif_subqueue_stopped(net, index) netif_tx_queue_stopped(netdev_get_tx_queue(net, index))
#define netdev_tx_sent_queue(queue, bytes) ((void)__netdev_tx_sent_queue(queue, bytes, false))
#define netif_tx_queue_stopped(queue) ((queue)->stopped)
#define netif_xmit_stopped(queue) ((queue)->stopped)
#define netif_tx_stop_queue(queue) ((void)((queue)->stopped = true))
/* The queue takes packets again. The native side is told at the end of the pass. */
void netif_tx_wake_queue(struct netdev_queue *queue);
#define netif_start_subqueue(net, index) ((void)(netdev_get_tx_queue(net, index)->stopped = false))
#define netif_stop_subqueue(net, index) netif_tx_stop_queue(netdev_get_tx_queue(net, index))
#define netif_wake_subqueue(net, index) netif_tx_wake_queue(netdev_get_tx_queue(net, index))
void netif_tx_stop_all_queues(struct net_device *dev);
void netif_tx_wake_all_queues(struct net_device *dev);
/* The same for a device with one queue. */
#define netif_start_queue(net) netif_start_subqueue(net, 0)
#define netif_stop_queue(net) netif_stop_subqueue(net, 0)
#define netif_wake_queue(net) netif_wake_subqueue(net, 0)
#define netif_queue_stopped(net) netif_tx_queue_stopped(netdev_get_tx_queue(net, 0))
#define netdev_sent_queue(net, bytes) ((void)__netdev_tx_sent_queue(netdev_get_tx_queue(net, 0), bytes, false))
#define netdev_completed_queue(net, packets, bytes) \
	netdev_tx_completed_queue(netdev_get_tx_queue(net, 0), packets, bytes)
#define netdev_reset_queue(net) netdev_tx_reset_queue(netdev_get_tx_queue(net, 0))
#define dev_trans_start(net) (netdev_get_tx_queue(net, 0)->trans_start)
#define __netif_tx_lock(queue, cpu) ((void)(cpu), ll_spin_lock(&(queue)->locked))
#define __netif_tx_unlock(queue) ll_spin_unlock(&(queue)->locked)
static inline bool __netif_tx_trylock(struct netdev_queue *queue)
{
	if (queue->locked)
		return false;
	ll_spin_lock(&queue->locked);
	return true;
}
#define __netif_tx_lock_bh(queue) do { local_bh_disable(); ll_spin_lock(&(queue)->locked); } while (0)
#define __netif_tx_unlock_bh(queue) do { ll_spin_unlock(&(queue)->locked); local_bh_enable(); } while (0)
/* Only for the checkers of lock order. */
#define __netif_tx_acquire(queue) ((void)(queue))
#define __netif_tx_release(queue) ((void)(queue))
void netif_tx_lock_bh(struct net_device *dev);
void netif_tx_unlock_bh(struct net_device *dev);
#define txq_trans_cond_update(queue) WRITE_ONCE((queue)->trans_start, jiffies)
bool __netdev_tx_sent_queue(struct netdev_queue *queue, unsigned int bytes, bool more);
void netdev_tx_completed_queue(struct netdev_queue *queue, unsigned int packets, unsigned int bytes);
void netdev_tx_reset_queue(struct netdev_queue *queue);
bool netdev_xmit_more(void);
enum xps_map_type {
	XPS_CPUS,
	XPS_RXQS,
};
static inline int __netif_set_xps_queue(struct net_device *dev, const unsigned long *mask, u16 index,
					enum xps_map_type type)
{
	(void)dev, (void)mask, (void)index, (void)type;
	return 0;
}
#define netif_needs_gso(skb, features) ((void)(features), skb_is_gso(skb))
#define netif_is_rxfh_configured(net) ((void)(net), false)
#define get_netdev_rx_queue_index(queue) ((unsigned int)((queue) - (queue)->dev->rx))
struct rx_queue_attribute {
	struct attribute attr;
	ssize_t (*show)(struct netdev_rx_queue *queue, char *text);
};
#define __ATTR_RO(name) { .attr = { #name, 0444 }, .show = name##_show }

/* NAPI: a device's soft interrupt that polls up to its weight and is then run again. */
void ll_napi_add(struct net_device *dev, struct napi_struct *napi, int (*poll)(struct napi_struct *, int), int weight,
		 bool sends);
#define netif_napi_add_config(net, napi, poll, index) ((void)(index), ll_napi_add(net, napi, poll, NAPI_POLL_WEIGHT, false))
#define netif_napi_add(net, napi, poll) ll_napi_add(net, napi, poll, NAPI_POLL_WEIGHT, false)
#define netif_napi_del(napi) __netif_napi_del(napi)
#define netif_napi_set_irq(napi, irq) ((void)(napi), (void)(irq))
#define netif_napi_add_tx_weight(net, napi, poll, weight) ll_napi_add(net, napi, poll, weight, true)
void __netif_napi_del(struct napi_struct *napi);
void napi_enable(struct napi_struct *napi);
void napi_disable(struct napi_struct *napi);
bool napi_schedule_prep(struct napi_struct *napi);
#define napi_schedule(napi) ((void)(napi_schedule_prep(napi) && (__napi_schedule(napi), true)))
#define napi_schedule_irqoff(napi) napi_schedule(napi)
#define __napi_schedule_irqoff(napi) __napi_schedule(napi)
/* Waits, in process context, until a scheduled poll is over. */
void napi_synchronize(const struct napi_struct *napi);
void __napi_schedule(struct napi_struct *napi);
bool napi_complete_done(struct napi_struct *napi, int work);
bool napi_if_scheduled_mark_missed(struct napi_struct *napi);
#define dev_alloc_pages(order) alloc_pages(GFP_ATOMIC, order)
#define dev_page_is_reusable(page) (!page_is_pfmemalloc(page) && page_to_nid(page) == numa_mem_id())
#define net_prefetch prefetch
#define napi_build_skb build_skb
int netif_rx(struct sk_buff *skb);
struct sk_buff *napi_alloc_skb(struct napi_struct *napi, unsigned int size);
/* Hands a received frame to the native side and releases the buffer. */
void napi_gro_receive(struct napi_struct *napi, struct sk_buff *skb);
enum netdev_queue_type {
	NETDEV_QUEUE_TYPE_RX,
	NETDEV_QUEUE_TYPE_TX,
};
#define netif_queue_set_napi(net, index, type, napi) ((void)(net), (void)(index), (void)(type), (void)(napi))

struct failover;
struct failover *net_failover_create(struct net_device *dev);
/* A driver calls this in any case, with NULL when it made none. */
void net_failover_destroy(struct failover *failover);

struct netlink_ext_ack {
	const char *_msg;
};
#define NL_SET_ERR_MSG(ack, message) do { if (ack) (ack)->_msg = (message); } while (0)
#define NL_SET_ERR_MSG_MOD(ack, message) NL_SET_ERR_MSG(ack, message)

/* Which messages a driver prints. */
enum {
	NETIF_MSG_DRV = BIT(0),
	NETIF_MSG_PROBE = BIT(1),
	NETIF_MSG_LINK = BIT(2),
	NETIF_MSG_TX_DONE = BIT(10),
	NETIF_MSG_RX_STATUS = BIT(11),
	NETIF_MSG_PKTDATA = BIT(12),
	NETIF_MSG_HW = BIT(13),
};
#define netif_msg_tx_done(adapter) ((adapter)->msg_enable & NETIF_MSG_TX_DONE)
#define netif_msg_rx_status(adapter) ((adapter)->msg_enable & NETIF_MSG_RX_STATUS)
#define netif_msg_pktdata(adapter) ((adapter)->msg_enable & NETIF_MSG_PKTDATA)
#define netif_msg_hw(adapter) ((adapter)->msg_enable & NETIF_MSG_HW)
#define netif_msg_init(level, standard) ((level) < 0 ? (standard) : (int)((1u << (level)) - 1))
u32 ether_crc_le(int length, const u8 *data);

/* A function of an interface that the domain does not offer. It ends the domain. */
void ll_refuse(const char *name) __noreturn;

#endif
